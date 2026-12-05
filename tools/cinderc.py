#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""cinderc: the Cinder compiler (Emberix's own scripting language, stage 1).

Cinder is Lua 5.4, edited for system scripts (docs/LANGUAGE.md):
  * strict: no implicit globals, no os/io/debug/load/require, `local function` only
  * Spark calls by name are resolved to numbers AT COMPILE TIME, so a script carries
    `__spark(15, ...)` and never looks a name up while it runs
  * one unit for time: `250ms`, `90d`, `1h` are integer nanoseconds
  * date literals: t"2026-12-05T00:00:00Z" becomes an exact Ember Time value

The output is ordinary Lua 5.4, so the runtime is the real Lua VM (no second engine) and
the script can be read by anyone. This compiler is a token-level rewriter: it never
guesses at meaning, it rewrites exact spans and refuses what it does not understand.

Usage: cinderc.py SRC.cinder -o OUT.lua [--spark core/lua/ember/spark.lua]
       cinderc.py --check SRC.cinder
"""
import os
import re
import sys
import datetime

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import sparkgen

HEADER_RE = re.compile(r"\A\ufeff?\s*--!cinder\s+1\b")
NAME_RE = re.compile(r"[A-Za-z_][A-Za-z_0-9]*")
NUM_RE = re.compile(r"0[xX][0-9a-fA-F]+|(?:\d+(?:\.\d*)?|\.\d+)(?:[eE][+-]?\d+)?")
OPS2 = ("==", "~=", "<=", ">=", "//", "..", "::", "<<", ">>")
UNITS = {"ns": 1, "us": 1000, "ms": 1000000, "s": 10 ** 9, "min": 60 * 10 ** 9,
         "h": 3600 * 10 ** 9, "d": 86400 * 10 ** 9, "w": 604800 * 10 ** 9}
BANNED = {
    "os": "the system is reached through Spark, not through a shell",
    "io": "files are reached through Spark file calls",
    "debug": "a system script may not reach into the interpreter",
    "dofile": "code is loaded by the system, never by a script",
    "load": "code is loaded by the system, never by a script",
    "loadfile": "code is loaded by the system, never by a script",
    "require": "Cinder scripts receive their modules (time, unix, path) from the runtime",
    "package": "there is no module search path inside a Cup",
    "collectgarbage": "memory is the kernel's business",
    "_G": "there is no global table to walk",
    "rawget": "the strict environment is not to be bypassed",
    "rawset": "the strict environment is not to be bypassed",
    "rawequal": "the strict environment is not to be bypassed",
    "rawlen": "the strict environment is not to be bypassed",
    "getfenv": "the strict environment is not to be bypassed",
    "setfenv": "the strict environment is not to be bypassed",
    "print": "use say(), which writes to the Cup's console",
}
ISO_RE = re.compile(r"^(\d{4})-(\d{2})-(\d{2})(?:[T ](\d{2}):(\d{2})(?::(\d{2})(?:\.(\d{1,9}))?)?"
                    r"(Z|[+-]\d{2}:\d{2})?)?$")


class CinderError(Exception):
    pass


class Tok:
    __slots__ = ("kind", "text", "start", "end", "line", "space")

    def __init__(self, kind, text, start, end, line, space):
        self.kind, self.text, self.start, self.end, self.line, self.space = kind, text, start, end, line, space

    def __repr__(self):
        return "Tok(%s,%r,L%d)" % (self.kind, self.text, self.line)


def long_bracket(src, i):
    """If src[i] opens a long bracket, return (level, body_start)."""
    if i >= len(src) or src[i] != "[":
        return None
    j = i + 1
    while j < len(src) and src[j] == "=":
        j += 1
    if j < len(src) and src[j] == "[":
        return j - i - 1, j + 1
    return None


def skip_long(src, i):
    """Skip a long bracket that starts at i. Returns (end_index, body_start, body_end)."""
    level, body = long_bracket(src, i)
    close = "]" + "=" * level + "]"
    k = src.find(close, body)
    if k < 0:
        raise CinderError("line %d: long bracket is never closed" % (src.count("\n", 0, i) + 1))
    return k + len(close), body, k


def tokenize(src):
    toks, i, line, space = [], 0, 1, True
    while i < len(src):
        c = src[i]
        if c in " \t\r\n":
            line += c == "\n"
            i += 1
            space = True
            continue
        if src.startswith("--", i):
            if long_bracket(src, i + 2):
                end, _body, _bend = skip_long(src, i + 2)
                line += src.count("\n", i, end)
                i = end
            else:
                nl = src.find("\n", i)
                i = len(src) if nl < 0 else nl
            space = True
            continue
        start = i
        if c in "\"'":
            i += 1
            while i < len(src) and src[i] != c:
                if src[i] == "\\":
                    i += 2
                elif src[i] == "\n":
                    raise CinderError("line %d: unterminated string" % line)
                else:
                    i += 1
            if i >= len(src):
                raise CinderError("line %d: unterminated string" % line)
            i += 1
            toks.append(Tok("str", src[start:i], start, i, line, space))
            space = False
            continue
        if c == "[" and long_bracket(src, i):
            end, _body, _bend = skip_long(src, i)
            line += src.count("\n", i, end)
            toks.append(Tok("str", src[start:end], start, end, line, space))
            i = end
            space = False
            continue
        if c.isdigit() or (c == "." and i + 1 < len(src) and src[i + 1].isdigit()):
            m = NUM_RE.match(src, i)
            if m:
                i = m.end()
                toks.append(Tok("num", m.group(0), start, i, line, space))
                space = False
                continue
        m = NAME_RE.match(src, i)
        if m:
            i = m.end()
            toks.append(Tok("name", m.group(0), start, i, line, space))
            space = False
            continue
        for op in ("...",) + OPS2:
            if src.startswith(op, i):
                i += len(op)
                toks.append(Tok("op", op, start, i, line, space))
                space = False
                break
        else:
            i += 1
            toks.append(Tok("op", c, start, i, line, space))
            space = False
    return toks


def int_literal(text):
    if text.lower().startswith("0x"):
        return int(text, 16)
    if not re.fullmatch(r"\d+", text):
        return None
    return int(text)


def check_banned(toks):
    for t in toks:
        if t.kind == "name" and t.text in BANNED:
            raise CinderError("line %d: '%s' is not available in Cinder: %s" % (t.line, t.text, BANNED[t.text]))


def check_declarations(toks):
    """Every name that is assigned must be declared: local, a parameter, or a loop variable."""
    declared = set()
    for i, t in enumerate(toks):
        if t.kind != "name":
            continue
        if t.text == "local":
            j = i + 1
            if j < len(toks) and toks[j].text == "function":
                if j + 1 < len(toks) and toks[j + 1].kind == "name":
                    declared.add(toks[j + 1].text)
                continue
            while j < len(toks) and toks[j].kind == "name":
                declared.add(toks[j].text)
                j += 1
                if j < len(toks) and toks[j].text == ",":
                    j += 1
                    continue
                break
            continue
        if t.text == "function":
            if not (i > 0 and toks[i - 1].text == "local"):
                if i + 1 < len(toks) and toks[i + 1].kind == "name":
                    raise CinderError("line %d: write 'local function %s' so the name stays inside the script"
                                      % (t.line, toks[i + 1].text))
            j = i + 1
            while j < len(toks) and toks[j].text != "(":
                j += 1
            while j < len(toks) and toks[j].text != ")":
                if toks[j].kind == "name":
                    declared.add(toks[j].text)
                j += 1
            continue
        if t.text == "for":
            j = i + 1
            while j < len(toks) and toks[j].text not in ("=", "in"):
                if toks[j].kind == "name":
                    declared.add(toks[j].text)
                j += 1
            continue

    depth = 0
    for i, t in enumerate(toks):
        if t.text == "{":
            depth += 1
        elif t.text == "}":
            depth = max(0, depth - 1)
        if t.kind != "name" or t.text in ("true", "false", "nil", "and", "or", "not"):
            continue
        if i > 0 and toks[i - 1].text in (".", ":"):
            continue
        if depth > 0 and i > 0 and toks[i - 1].text in ("{", ",", ";"):
            continue                                   # a table field, not an assignment
        j, names = i, [t.text]
        while j + 2 < len(toks) and toks[j + 1].text == "," and toks[j + 2].kind == "name":
            j += 2
            names.append(toks[j].text)
        if j + 1 < len(toks) and toks[j + 1].text == "=":
            for nm in names:
                if nm not in declared:
                    raise CinderError("line %d: assignment to undeclared global '%s'; declare it with local"
                                      % (t.line, nm))


def compile_cinder(src, spark_ids):
    if not HEADER_RE.match(src):
        raise CinderError("every Cinder script starts with the line: --!cinder 1")
    toks = tokenize(src)
    check_banned(toks)
    check_declarations(toks)

    edits, ncalls, ndates, ndurs = [], 0, 0, 0
    i = 0
    while i < len(toks):
        t = toks[i]
        if t.kind == "name" and t.text == "spark":
            if not (i + 4 < len(toks) and toks[i + 1].text == "." and toks[i + 2].kind == "name"
                    and toks[i + 3].text == "." and toks[i + 4].kind == "name"):
                raise CinderError("line %d: a Spark call is written spark.group.call(...)" % t.line)
            full = toks[i + 2].text + "." + toks[i + 4].text
            if full not in spark_ids:
                raise CinderError("line %d: Spark has no call '%s'" % (t.line, full))
            j = i + 5
            if j >= len(toks) or toks[j].text != "(":
                raise CinderError("line %d: spark.%s must be called, not used as a value" % (t.line, full))
            has_args = j + 1 < len(toks) and toks[j + 1].text != ")"
            edits.append((t.start, toks[j].end,
                          "__spark(%d" % spark_ids[full] + (", " if has_args else "")))
            ncalls += 1
            i += 5
            continue
        if t.kind == "num" and i + 1 < len(toks) and toks[i + 1].kind == "name" \
                and toks[i + 1].space is False and toks[i + 1].text in UNITS:
            n = int_literal(t.text)
            if n is None:
                raise CinderError("line %d: '%s%s' is not a whole number of units"
                                  % (t.line, t.text, toks[i + 1].text))
            edits.append((t.start, toks[i + 1].end, "(%d * %d)" % (n, UNITS[toks[i + 1].text])))
            ndurs += 1
            i += 2
            continue
        if t.kind == "name" and t.text == "t" and i + 1 < len(toks) and toks[i + 1].kind == "str" \
                and toks[i + 1].space is False:
            body = string_body(toks[i + 1].text).strip()
            m = ISO_RE.match(body)
            if not m:
                raise CinderError("line %d: '%s' is not a date; write t\"2026-12-05T13:45:00Z\"" % (t.line, body))
            y, mo, d, hh, mi, ss, frac, off = m.groups()
            y, mo, d = int(y), int(mo), int(d)
            hh, mi, ss = int(hh or 0), int(mi or 0), int(ss or 0)
            ns = int((frac or "0").ljust(9, "0"))
            if off in (None, "Z"):
                off_min = 0
            else:
                sign = -1 if off[0] == "-" else 1
                off_min = sign * (int(off[1:3]) * 60 + int(off[4:6]))
            if not (1 <= mo <= 12 and 1 <= d <= 31 and hh <= 23 and mi <= 59 and ss <= 59):
                raise CinderError("line %d: '%s' is not a possible date" % (t.line, body))
            try:
                datetime.date(y, mo, d)               # the calendar has the last word
            except ValueError:
                raise CinderError("line %d: '%s' is not a date on the calendar" % (t.line, body))
            edits.append((t.start, toks[i + 1].end,
                          "__date(%d, %d, %d, %d, %d, %d, %d, %d)" % (y, mo, d, hh, mi, ss, ns, off_min)))
            ndates += 1
            i += 2
            continue
        i += 1

    out, last = [], 0
    for start, end, text in sorted(edits):
        out.append(src[last:start])
        out.append(text)
        last = end
    out.append(src[last:])
    banner = ("-- SPDX-License-Identifier: Apache-2.0\n"
              "-- generated by tools/cinderc.py: do not edit, edit the .cinder file\n"
              "-- Cinder 1: %d Spark calls resolved to numbers, %d time literals, %d unit literals\n"
              % (ncalls, ndates, ndurs))
    return banner + "".join(out), ncalls, ndates, ndurs


def string_body(raw):
    if raw[0] in "\"'":
        return raw[1:-1]
    i = raw.index("[", 1)
    level = raw.count("=", 1, i + 1)
    return raw[i + 1:i + 1 + level] and raw[i + 1:-2 - level] or raw[i + 1:-2 - level]


def main(argv):
    args, out, spark_path, check = [], None, "core/lua/ember/spark.lua", False
    i = 1
    while i < len(argv):
        a = argv[i]
        if a == "-o" and i + 1 < len(argv):
            out = argv[i + 1]
            i += 2
        elif a == "--spark" and i + 1 < len(argv):
            spark_path = argv[i + 1]
            i += 2
        elif a == "--check":
            check = True
            i += 1
        else:
            args.append(a)
            i += 1
    if len(args) != 1:
        sys.exit(__doc__)
    _, calls, _ = sparkgen.load(spark_path)
    spark_ids = {c["name"]: c["id"] for c in calls}
    try:
        text, ncalls, ndates, ndurs = compile_cinder(open(args[0], encoding="utf-8").read(), spark_ids)
    except CinderError as e:
        sys.exit("cinderc: %s: %s" % (args[0], e))
    if check:
        print("cinderc: %s is valid Cinder (%d Spark calls, %d time literals, %d unit literals)"
              % (args[0], ncalls, ndates, ndurs))
        return 0
    if not out:
        sys.exit("cinderc: give -o OUT.lua (or --check)")
    with open(out, "w", encoding="utf-8") as f:
        f.write(text)
    print("cinderc: %s -> %s: %d Spark calls, %d time literals, %d unit literals"
          % (args[0], out, ncalls, ndates, ndurs))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
