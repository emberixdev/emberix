#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Shape compiler: Lua-syntax Shape file -> FLXT binary route table.

Understands the declarative subset of Lua that Shapes use (see docs/SHAPE.md): a
`shape = {...}` table and a `rules = {...}` table (or `return {shape=..., rules=...}`),
string/number/boolean values, `--` comments. Anything else is rejected with a line number.
The real embedded Lua 5.4 Shape Manager arrives in Milestone 7; it must produce the same
bytes. Output is deterministic: same Shape + same variables = byte-identical table.

Usage: shapec.py SHAPE.lua OUT.flxt [--var user=Sam ...]
"""
import re
import struct
import sys

MAX_RULES = 1024
MAX_PATH = 512
MAX_DEPTH = 32
ROOTS = {"core": "Core", "apps": "Apps", "shapes": "Shapes", "home": "Home",
         "drives": "Drives", "settings": "Settings", "temp": "Temp"}
DENY, ROUTE, SYNTH = 0, 1, 2
ACTIONS = {"deny": DENY, "route": ROUTE, "synthesize": SYNTH}
RANK = {DENY: 0, SYNTH: 1, ROUTE: 2}     # lower wins a tie on the same pattern
K_EXACT, K_PREFIX = 1, 2


class ShapeError(Exception):
    pass


# ------------------------------------------------------------------ Lua subset parser
TOKEN = re.compile(r'''\s+|--[^\n]*|(?P<str>"(?:[^"\\\n]|\\.)*"|'(?:[^'\\\n]|\\.)*')|(?P<num>-?\d+)|(?P<id>[A-Za-z_][A-Za-z_0-9]*)|(?P<p>[{}=,;])''')
ESC = {"n": "\n", "t": "\t", "\\": "\\", '"': '"', "'": "'", "0": "\0"}


def tokenize(src):
    pos, line, out = 0, 1, []
    while pos < len(src):
        m = TOKEN.match(src, pos)
        if not m:
            raise ShapeError("line %d: unexpected character %r" % (line, src[pos]))
        text = m.group(0)
        if m.group("str") is not None:
            raw = text[1:-1]
            s, i = "", 0
            while i < len(raw):
                if raw[i] == "\\":
                    if i + 1 >= len(raw) or raw[i + 1] not in ESC:
                        raise ShapeError("line %d: unsupported escape in string" % line)
                    s += ESC[raw[i + 1]]
                    i += 2
                else:
                    s += raw[i]
                    i += 1
            out.append(("str", s, line))
        elif m.group("num") is not None:
            out.append(("num", int(text), line))
        elif m.group("id") is not None:
            out.append(("id", text, line))
        elif m.group("p") is not None:
            out.append(("p", text, line))
        line += text.count("\n")
        pos = m.end()
    out.append(("eof", None, line))
    return out


class Parser:
    def __init__(self, toks):
        self.t, self.i = toks, 0

    def peek(self):
        return self.t[self.i]

    def next(self):
        tok = self.t[self.i]
        self.i += 1
        return tok

    def expect(self, kind, val=None):
        tok = self.next()
        if tok[0] != kind or (val is not None and tok[1] != val):
            raise ShapeError("line %d: expected %s, found %r" % (tok[2], val or kind, tok[1]))
        return tok

    def value(self):
        k, v, ln = self.peek()
        if k in ("str", "num"):
            self.next()
            return v
        if k == "id" and v in ("true", "false"):
            self.next()
            return v == "true"
        if k == "p" and v == "{":
            return self.table()
        raise ShapeError("line %d: only strings, numbers, true/false and tables are allowed in a Shape (found %r)" % (ln, v))

    def table(self):
        self.expect("p", "{")
        named, items = {}, []
        while not (self.peek()[0] == "p" and self.peek()[1] == "}"):
            k, v, ln = self.peek()
            nxt = self.t[self.i + 1]
            if k == "id" and nxt[0] == "p" and nxt[1] == "=":
                self.next(); self.next()
                if v in named:
                    raise ShapeError("line %d: field '%s' given twice" % (ln, v))
                named[v] = self.value()
            else:
                items.append(self.value())
            if self.peek()[0] == "p" and self.peek()[1] in (",", ";"):
                self.next()
            elif not (self.peek()[0] == "p" and self.peek()[1] == "}"):
                raise ShapeError("line %d: expected ',' or '}'" % self.peek()[2])
        self.expect("p", "}")
        return {"named": named, "items": items}

    def chunk(self):
        out = {}
        if self.peek()[0] == "id" and self.peek()[1] == "return":
            self.next()
            t = self.table()
            return t["named"]
        while self.peek()[0] != "eof":
            _, name, ln = self.expect("id")
            if name not in ("shape", "rules"):
                raise ShapeError("line %d: only 'shape' and 'rules' may be defined (found '%s')" % (ln, name))
            self.expect("p", "=")
            out[name] = self.value()
        return out


# ------------------------------------------------------------------ paths (mirror kernel/route/path.c)
def normalize(path, backslash, what):
    if len(path.encode()) > MAX_PATH:
        raise ShapeError("%s: path is longer than %d bytes" % (what, MAX_PATH))
    for ch in path:
        if ord(ch) < 0x20 or ord(ch) == 0x7F:
            raise ShapeError("%s: control character in path" % what)
    if backslash:
        path = path.replace("\\", "/")
    parts = []
    for c in path.split("/"):
        if c in ("", "."):
            continue
        if c == "..":
            if not parts:
                raise ShapeError("%s: '..' climbs above the root" % what)
            parts.pop()
            continue
        parts.append(c)
    if len(parts) > MAX_DEPTH:
        raise ShapeError("%s: more than %d levels deep" % (what, MAX_DEPTH))
    return parts


def expand(s, variables, what):
    def sub(m):
        name = m.group(1)
        if name not in variables:
            raise ShapeError("%s: variable %%%s%% has no value (pass --var %s=...)" % (what, name, name))
        v = variables[name]
        if not v or any(c in v for c in "/\\*%") or v in (".", ".."):
            raise ShapeError("%s: value for %%%s%% must be a single plain name" % (what, name))
        return v
    out = re.sub(r"%([A-Za-z_][A-Za-z_0-9]*)%", sub, s)
    if "%" in out:
        raise ShapeError("%s: stray '%%' (variables look like %%user%%)" % what)
    return out


def split_wild(pat, what):
    """Return (pattern_without_star, is_prefix). A '*' may only be the final component."""
    m = re.match(r"^(.*?)(?:^|[\\/])\*$", pat) if pat != "*" else None
    if pat == "*":
        return "", True
    if m is not None:
        return m.group(1), True
    if "*" in pat or "?" in pat:
        raise ShapeError("%s: '*' is only allowed as the last component (like C:\\Users\\*)" % what)
    return pat, False


# ------------------------------------------------------------------ compile
def compile_shape(src, variables):
    doc = Parser(tokenize(src)).chunk()
    if "shape" not in doc or "rules" not in doc:
        raise ShapeError("a Shape needs both a 'shape' table and a 'rules' table")
    meta = doc["shape"]["named"]
    name = meta.get("name")
    if not isinstance(name, str) or not name or len(name.encode()) > 31 or any(ord(c) < 32 for c in name):
        raise ShapeError("shape.name must be a string of 1 to 31 bytes")
    if meta.get("version") != 1:
        raise ShapeError("shape.version must be 1 (the only version this compiler knows)")
    backslash = bool(meta.get("backslash", False))
    unknown = set(meta) - {"name", "version", "backslash"}
    if unknown:
        raise ShapeError("unknown shape field(s): " + ", ".join(sorted(unknown)))

    rules = doc["rules"]["items"]
    if len(rules) > MAX_RULES:
        raise ShapeError("%d rules is more than the limit of %d" % (len(rules), MAX_RULES))

    table = {}
    for n, rule in enumerate(rules, 1):
        what = "rule %d" % n
        if not isinstance(rule, dict) or rule["items"]:
            raise ShapeError("%s: must be a table like { match = ..., action = ... }" % what)
        f = rule["named"]
        bad = set(f) - {"match", "action", "to", "layered"}
        if bad:
            raise ShapeError("%s: unknown field(s): %s" % (what, ", ".join(sorted(bad))))
        if not isinstance(f.get("match"), str):
            raise ShapeError("%s: 'match' must be a string" % what)
        if f.get("action") not in ACTIONS:
            raise ShapeError("%s: 'action' must be \"deny\", \"route\" or \"synthesize\"" % what)
        action = ACTIONS[f["action"]]
        layered = f.get("layered", False)
        if not isinstance(layered, bool):
            raise ShapeError("%s: 'layered' must be true or false" % what)
        if layered and action != ROUTE:
            raise ShapeError("%s: 'layered' only makes sense on a route rule" % what)

        pat, is_prefix = split_wild(expand(f["match"], variables, what), what)
        parts = [p.lower() for p in normalize(pat, backslash, what)]
        prefix = "/".join(parts)
        if not prefix and not is_prefix:
            raise ShapeError("%s: an empty pattern must be the catch-all \"*\"" % what)

        to, star = "", False
        if action == ROUTE:
            if not isinstance(f.get("to"), str):
                raise ShapeError("%s: a route rule needs 'to'" % what)
            t = expand(f["to"], variables, what)
            t, star = split_wild(t, what)
            if not t.startswith("/"):
                raise ShapeError("%s: 'to' must start with / and name a real Emberix folder" % what)
            tp = normalize(t, False, what)
            if not tp or tp[0].lower() not in ROOTS:
                raise ShapeError("%s: 'to' must be under /Core, /Apps, /Shapes, /Home, /Drives, /Settings or /Temp" % what)
            tp[0] = ROOTS[tp[0].lower()]
            to = "/".join(tp)
            if star and not is_prefix:
                raise ShapeError("%s: a '*' in 'to' needs a '*' in 'match'" % what)
        elif action == DENY:
            if "to" in f:
                raise ShapeError("%s: a deny rule takes no 'to'" % what)
        else:
            to = f.get("to", "")
            if not isinstance(to, str) or len(to.encode()) > 32 or any(ord(c) <= 32 or c in "/\x7f" for c in to):
                raise ShapeError("%s: synthesize 'to' is a provider name of up to 32 plain characters" % what)

        key = (K_PREFIX if is_prefix else K_EXACT, prefix)
        cand = (action, to, star, layered, len(parts))
        old = table.get(key)
        if old is None or RANK[cand[0]] < RANK[old[0]]:
            table[key] = cand
        # equal rank: first rule wins (deterministic)

    # ---- layout
    rules_sorted = sorted(table.items(), key=lambda kv: (kv[0][1], kv[0][0]))
    count = len(rules_sorted)
    slots = 8
    while slots < 2 * count:
        slots *= 2
    pool, offs = bytearray(), {}

    def intern(s):
        if s == "":
            return 0, 0
        if s not in offs:
            offs[s] = len(pool)
            pool.extend(s.encode() + b"\0")
        return offs[s], len(s.encode())

    entries = [None] * slots
    for (kind, prefix), (action, to, star, layered, depth) in rules_sorted:
        poff, plen = intern(prefix)
        if plen == 0:
            poff = len(pool)           # an empty prefix still needs a valid NUL-terminated spot
            pool.extend(b"\0")
        toff, tlen = intern(to)
        h = 0x811C9DC5
        for ch in prefix.encode():
            h = ((h ^ ch) * 0x01000193) & 0xFFFFFFFF
        flags = (1 if layered else 0) | (2 if star else 0)
        i = h & (slots - 1)
        while entries[i] is not None:
            i = (i + 1) & (slots - 1)
        entries[i] = struct.pack("<IIHBBIHBB", h, poff, plen, kind, action, toff, tlen, flags, depth)
    empty = b"\0" * 20
    tab = b"".join(e if e is not None else empty for e in entries)

    table_off = 68
    strings_off = table_off + len(tab)
    total = strings_off + len(pool)
    nm = name.encode().ljust(32, b"\0")
    hdr = struct.pack("<4sHHIIIIIII32s", b"FLXT", 1, 0, total, 0, count, slots, table_off,
                      strings_off, len(pool), nm)
    blob = bytearray(hdr + tab + bytes(pool))
    h = 0x811C9DC5
    for ch in blob:
        h = ((h ^ ch) * 0x01000193) & 0xFFFFFFFF
    struct.pack_into("<I", blob, 12, h)
    return bytes(blob), name, count


def main(argv):
    args, variables, i = [], {}, 1
    while i < len(argv):
        if argv[i] == "--var":
            if i + 1 >= len(argv) or "=" not in argv[i + 1]:
                sys.exit("shapec: --var needs name=value")
            k, v = argv[i + 1].split("=", 1)
            variables[k] = v
            i += 2
        else:
            args.append(argv[i])
            i += 1
    if len(args) != 2:
        sys.exit(__doc__)
    try:
        blob, name, count = compile_shape(open(args[0], encoding="utf-8").read(), variables)
    except ShapeError as e:
        sys.exit("shapec: %s: %s" % (args[0], e))
    open(args[1], "wb").write(blob)
    print("shapec: %s -> %s: '%s', %d rules, %d bytes" % (args[0], args[1], name, count, len(blob)))


if __name__ == "__main__":
    main(sys.argv)
