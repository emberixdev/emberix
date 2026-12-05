#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Compile a Cinder app (.cin) to the bytecode the kernel's Cinder machine runs.

The kernel has no parser: this tool is where text becomes instructions, and it runs at build time
or by hand. The output is a small binary a person can read with tools/cinderdis.py:

    "CIN1", version, const count, local count, code length, the constants, the code

The language is the subset docs/CINDER.md lists. It is Lua-shaped on purpose - the same keywords,
the same operators, the same table constructors - so a script that runs on the host Lua suite
reads like the script that runs in the kernel.

Usage: cinderbc.py IN.cin OUT.cin
"""
import sys

OPS = ["NOP", "K", "LOAD", "STORE", "ADD", "SUB", "MUL", "DIV", "MOD", "NEG", "NOT", "LT", "LE",
       "EQ", "NE", "JMP", "JZ", "JNZ", "CALLK", "CALL", "RET", "GETK", "GET", "SETK", "SET",
       "NEWT", "LEN", "CONCAT", "HALT", "DUP", "POP"]
OP = {name: i for i, name in enumerate(OPS)}

BUILTINS = ["say", "abs", "min", "max", "len", "str", "export", "arg", "ret",
            # the Ember API (kernel/gui/ember.c): drawing, input, time, state
            "rgb", "clear", "rect", "frame", "line", "text", "key", "clickx", "clicky",
            "time", "get", "set", "width", "height"]
CI_VERSION = 2      # bumped when CALL gained the callee's local count

KEYWORDS = {"and", "break", "do", "else", "elseif", "end", "false", "for", "function", "if", "in",
            "local", "nil", "not", "or", "return", "then", "true", "while"}

TWO_CHAR = ["==", "~=", "<=", ">=", ".."]


class CinderError(Exception):
    def __init__(self, line, message):
        super().__init__("line %d: %s" % (line, message))


def tokenize(src):
    toks, i, line = [], 0, 1
    n = len(src)
    while i < n:
        c = src[i]
        if c == "\n":
            line += 1
            i += 1
            continue
        if c in " \t\r":
            i += 1
            continue
        if src.startswith("--", i):
            if src.startswith("--[[", i):
                end = src.find("]]", i + 4)
                if end < 0:
                    raise CinderError(line, "a long comment is not closed")
                line += src.count("\n", i, end)
                i = end + 2
                continue
            nl = src.find("\n", i)
            i = n if nl < 0 else nl
            continue
        if c.isdigit():
            j = i
            if src.startswith("0x", i) or src.startswith("0X", i):
                j = i + 2
                while j < n and src[j] in "0123456789abcdefABCDEF":
                    j += 1
                toks.append(("num", int(src[i:j], 16), line))
            else:
                while j < n and src[j].isdigit():
                    j += 1
                toks.append(("num", int(src[i:j], 10), line))
            i = j
            continue
        if c in "\"'":
            q, j, out = c, i + 1, []
            while j < n and src[j] != q:
                if src[j] == "\\":
                    j += 1
                    if j >= n:
                        raise CinderError(line, "a string is not closed")
                    esc = src[j]
                    out.append({"n": "\n", "t": "\t", "\\": "\\", '"': '"', "'": "'"}.get(esc, esc))
                    j += 1
                    continue
                if src[j] == "\n":
                    raise CinderError(line, "a string is not closed")
                out.append(src[j])
                j += 1
            if j >= n:
                raise CinderError(line, "a string is not closed")
            toks.append(("str", "".join(out), line))
            i = j + 1
            continue
        if c.isalpha() or c == "_":
            j = i
            while j < n and (src[j].isalnum() or src[j] == "_"):
                j += 1
            word = src[i:j]
            toks.append(("kw" if word in KEYWORDS else "name", word, line))
            i = j
            continue
        two = src[i:i + 2]
        if two in TWO_CHAR:
            toks.append(("op", two, line))
            i += 2
            continue
        if c in "+-*/%<>=()[]{},.;":
            toks.append(("op", c, line))
            i += 1
            continue
        raise CinderError(line, "a character the language does not have: %r" % c)
    toks.append(("eof", "", line))
    return toks


class Parser:
    def __init__(self, toks):
        self.toks = toks
        self.i = 0
        self.funcs = []

    def peek(self, k=0):
        return self.toks[min(self.i + k, len(self.toks) - 1)]

    def next(self):
        t = self.toks[self.i]
        self.i += 1
        return t

    def at(self, kind, value=None):
        t = self.peek()
        return t[0] == kind and (value is None or t[1] == value)

    def take(self, kind, value=None, what=None):
        t = self.peek()
        if t[0] != kind or (value is not None and t[1] != value):
            raise CinderError(t[2], "expected %s, found %r" % (what or value or kind, t[1]))
        self.i += 1
        return t

    def block(self, stops):
        out = []
        while True:
            t = self.peek()
            if t[0] == "eof" or (t[0] == "kw" and t[1] in stops):
                return out
            if t[0] == "op" and t[1] == ";":
                self.next()
                continue
            out.append(self.statement())

    def statement(self):
        t = self.peek()
        line = t[2]
        if t[0] == "kw":
            if t[1] == "local":
                self.next()
                name = self.take("name", what="a name after 'local'")[1]
                self.take("op", "=", what="'=' in a local declaration")
                return ("local", name, self.expr(), line)
            if t[1] == "if":
                self.next()
                arms, other = [], None
                cond = self.expr()
                self.take("kw", "then")
                arms.append((cond, self.block({"elseif", "else", "end"})))
                while self.at("kw", "elseif"):
                    self.next()
                    cond = self.expr()
                    self.take("kw", "then")
                    arms.append((cond, self.block({"elseif", "else", "end"})))
                if self.at("kw", "else"):
                    self.next()
                    other = self.block({"end"})
                self.take("kw", "end")
                return ("if", arms, other, line)
            if t[1] == "while":
                self.next()
                cond = self.expr()
                self.take("kw", "do")
                body = self.block({"end"})
                self.take("kw", "end")
                return ("while", cond, body, line)
            if t[1] == "for":
                self.next()
                name = self.take("name", what="a loop variable")[1]
                self.take("op", "=", what="'=' in a for loop")
                start = self.expr()
                self.take("op", ",", what="',' in a for loop")
                stop = self.expr()
                step = None
                if self.at("op", ","):
                    self.next()
                    step = self.expr()
                self.take("kw", "do")
                body = self.block({"end"})
                self.take("kw", "end")
                return ("fornum", name, start, stop, step, body, line)
            if t[1] == "function":
                self.next()
                name = self.take("name", what="a function name")[1]
                params = self.params()
                body = self.block({"end"})
                self.take("kw", "end")
                self.funcs.append((name, params, body))
                return ("nop", line)
            if t[1] == "return":
                self.next()
                if self.at("kw", "end") or self.at("kw", "else") or self.at("kw", "elseif") or \
                        self.at("eof"):
                    return ("return", None, line)
                return ("return", self.expr(), line)
        target = self.expr()
        if self.at("op", "="):
            self.next()
            value = self.expr()
            if target[0] == "name":
                return ("assign", target[1], value, line)
            if target[0] == "index":
                return ("setindex", target[1], target[2], value, line)
            if target[0] == "field":
                return ("setfield", target[1], target[2], value, line)
            raise CinderError(line, "this is not something that can be assigned to")
        if target[0] != "call":
            raise CinderError(line, "a statement must be a call or an assignment")
        return ("call", target, line)

    def params(self):
        self.take("op", "(", what="'(' before a parameter list")
        names = []
        if not self.at("op", ")"):
            while True:
                names.append(self.take("name", what="a parameter name")[1])
                if self.at("op", ","):
                    self.next()
                    continue
                break
        self.take("op", ")", what="')' after a parameter list")
        return names

    def expr(self):
        return self.or_expr()

    def or_expr(self):
        left = self.and_expr()
        while self.at("kw", "or"):
            self.next()
            left = ("or", left, self.and_expr())
        return left

    def and_expr(self):
        left = self.cmp_expr()
        while self.at("kw", "and"):
            self.next()
            left = ("and", left, self.cmp_expr())
        return left

    def cmp_expr(self):
        left = self.add_expr()
        while self.peek()[0] == "op" and self.peek()[1] in ("<", "<=", ">", ">=", "==", "~="):
            op = self.next()[1]
            left = ("bin", op, left, self.add_expr())
        return left

    def add_expr(self):
        left = self.mul_expr()
        while self.peek()[0] == "op" and self.peek()[1] in ("+", "-", ".."):
            op = self.next()[1]
            left = ("bin", op, left, self.mul_expr())
        return left

    def mul_expr(self):
        left = self.unary()
        while self.peek()[0] == "op" and self.peek()[1] in ("*", "/", "%"):
            op = self.next()[1]
            left = ("bin", op, left, self.unary())
        return left

    def unary(self):
        if self.at("op", "-"):
            self.next()
            return ("un", "-", self.unary())
        if self.at("kw", "not"):
            self.next()
            return ("un", "not", self.unary())
        return self.suffix()

    def suffix(self):
        v = self.primary()
        while True:
            if self.at("op", "."):
                self.next()
                name = self.take("name", what="a field name")[1]
                v = ("field", v, name)
            elif self.at("op", "["):
                self.next()
                key = self.expr()
                self.take("op", "]", what="']' after an index")
                v = ("index", v, key)
            else:
                return v

    def primary(self):
        t = self.peek()
        if t[0] == "num":
            self.next()
            return ("num", t[1])
        if t[0] == "str":
            self.next()
            return ("str", t[1])
        if t[0] == "kw" and t[1] in ("true", "false", "nil"):
            self.next()
            return ("const", {"true": True, "false": False, "nil": None}[t[1]])
        if t[0] == "op" and t[1] == "(":
            self.next()
            v = self.expr()
            self.take("op", ")", what="')'")
            return v
        if t[0] == "op" and t[1] == "{":
            self.next()
            items = []
            while not self.at("op", "}"):
                items.append(self.expr())
                if self.at("op", ","):
                    self.next()
                    continue
                break
            self.take("op", "}", what="'}' after a table")
            return ("table", items)
        if t[0] == "name":
            self.next()
            if self.at("op", "("):
                self.next()
                args = []
                if not self.at("op", ")"):
                    while True:
                        args.append(self.expr())
                        if self.at("op", ","):
                            self.next()
                            continue
                        break
                self.take("op", ")", what="')' after arguments")
                return ("call", t[1], args, t[2])
            return ("name", t[1], t[2])
        raise CinderError(t[2], "expected a value, found %r" % (t[1],))


class Emitter:
    def __init__(self):
        self.code = bytearray()
        self.consts = []
        self.slots = {}
        self.slot_count = 0
        self.labels = {}
        self.fixups = []
        self.func_locals = {}
        self.funcs = {}
        self.label_no = 0

    def new_label(self):
        self.label_no += 1
        return self.label_no

    def here(self):
        return len(self.code)

    def bind(self, label):
        self.labels[label] = self.here()

    def op(self, name, *operands):
        self.code.append(OP[name])
        for value in operands:
            self.code += value

    def u8(self, v):
        return bytes([v & 0xFF])

    def u16(self, v):
        return bytes([v & 0xFF, (v >> 8) & 0xFF])

    def s16(self, v):
        v &= 0xFFFF
        return bytes([v & 0xFF, (v >> 8) & 0xFF])

    def const(self, kind, value):
        for i, (k, v) in enumerate(self.consts):
            if k == kind and v == value and type(v) is type(value):
                return i
        if len(self.consts) >= 256:
            raise CinderError(0, "more than 256 constants")
        self.consts.append((kind, value))
        return len(self.consts) - 1

    def jump(self, name, label):
        self.op(name, b"\x00\x00")
        self.fixups.append((len(self.code) - 2, label))

    def slot(self, name):
        if name in self.slots:
            return self.slots[name]
        if self.slot_count >= 60:
            raise CinderError(0, "more than 60 locals in one function")
        self.slots[name] = self.slot_count
        self.slot_count += 1
        return self.slots[name]

    def expr(self, node):
        kind = node[0]
        if kind == "num":
            self.op("K", self.u16(self.const("num", node[1])))
        elif kind == "str":
            self.op("K", self.u16(self.const("str", node[1])))
        elif kind == "const":
            self.op("K", self.u16(self.const("const", node[1])))
        elif kind == "name":
            if node[1] not in self.slots:
                raise CinderError(node[2], "unknown name %r: declare it with 'local'" % node[1])
            self.op("LOAD", self.u16(self.slots[node[1]]))
        elif kind == "un":
            self.expr(node[2])
            self.op("NEG" if node[1] == "-" else "NOT")
        elif kind == "bin":
            op = node[1]
            if op == "..":
                self.expr(node[2])
                self.expr(node[3])
                self.op("CONCAT", self.u8(2))
            elif op in (">", ">="):
                self.expr(node[3])
                self.expr(node[2])
                self.op("LT" if op == ">" else "LE")
            else:
                self.expr(node[2])
                self.expr(node[3])
                self.op({"+": "ADD", "-": "SUB", "*": "MUL", "/": "DIV", "%": "MOD", "<": "LT",
                         "<=": "LE", "==": "EQ", "~=": "NE"}[op])
        elif kind == "and":
            self.expr(node[1])
            self.op("DUP")
            end = self.new_label()
            self.jump("JZ", end)
            self.op("POP")
            self.expr(node[2])
            self.bind(end)
        elif kind == "or":
            self.expr(node[1])
            self.op("DUP")
            end = self.new_label()
            self.jump("JNZ", end)
            self.op("POP")
            self.expr(node[2])
            self.bind(end)
        elif kind == "call":
            self.call(node)
        elif kind == "table":
            for item in node[1]:
                self.expr(item)
            self.op("NEWT", self.u8(len(node[1])))
        elif kind == "index":
            self.expr(node[1])
            self.expr(node[2])
            self.op("GET")
        elif kind == "field":
            self.expr(node[1])
            self.op("GETK", self.u16(self.const("str", node[2])))
        else:
            raise CinderError(0, "the compiler does not know %r" % (kind,))

    def call(self, node):
        name, args = node[1], node[2]
        if name in BUILTINS:
            for a in args:
                self.expr(a)
            self.op("CALLK", self.u8(BUILTINS.index(name)), self.u8(len(args)))
            return
        if name not in self.funcs:
            raise CinderError(node[3], "no function named %r" % name)
        for a in args:
            self.expr(a)
        self.op("CALL", b"\x00\x00", self.u8(len(args)), b"\x00")
        self.fixups.append((len(self.code) - 4, ("func", name)))
        self.fixups.append((len(self.code) - 1, ("fnlocals", name)))

    def block(self, stmts):
        for s in stmts:
            self.statement(s)

    def statement(self, s):
        kind = s[0]
        if kind == "local":
            self.expr(s[2])
            self.op("STORE", self.u16(self.slot(s[1])))
        elif kind == "assign":
            self.expr(s[2])
            self.op("STORE", self.u16(self.slot(s[1])))
        elif kind == "call":
            self.expr(s[1])
            self.op("POP")
        elif kind == "setindex":
            self.expr(s[1])
            self.expr(s[2])
            self.expr(s[3])
            self.op("SET")
        elif kind == "setfield":
            self.expr(s[1])
            self.expr(s[3])
            self.op("SETK", self.u16(self.const("str", s[2])))
        elif kind == "nop":
            pass
        elif kind == "if":
            end = self.new_label()
            for cond, body in s[1]:
                nxt = self.new_label()
                self.expr(cond)
                self.jump("JZ", nxt)
                self.block(body)
                self.jump("JMP", end)
                self.bind(nxt)
            if s[2] is not None:
                self.block(s[2])
            self.bind(end)
        elif kind == "while":
            top = self.new_label()
            end = self.new_label()
            self.bind(top)
            self.expr(s[1])
            self.jump("JZ", end)
            self.block(s[2])
            self.jump("JMP", top)
            self.bind(end)
        elif kind == "fornum":
            name, start, stop, step, body = s[1], s[2], s[3], s[4], s[5]
            # The direction decides whether the loop exits on < or on <=, so it is settled here,
            # from a literal step. A step that is computed would make the test depend on a value
            # only the running program knows, and a loop that silently runs the wrong way is the
            # worst bug a compiler can hand you: refuse it instead.
            step_lit = None
            if step is not None:
                if step[0] == "num":
                    step_lit = step[1]
                elif step[0] == "un" and step[1] == "-" and step[2][0] == "num":
                    step_lit = -step[2][1]
                else:
                    raise CinderError(s[-1],
                                      "a for loop's step has to be a number written in the loop")
                if step_lit == 0:
                    raise CinderError(s[-1], "a for loop's step cannot be zero")
            downward = step_lit is not None and step_lit < 0
            self.expr(start)
            self.op("STORE", self.u16(self.slot(name)))
            bound = self.slot("$end_%s_%d" % (name, self.label_no))
            self.expr(stop)
            self.op("STORE", self.u16(bound))
            step_slot = None
            if step is not None:
                step_slot = self.slot("$step_%s_%d" % (name, self.label_no))
                self.expr(step)
                self.op("STORE", self.u16(step_slot))
            top = self.new_label()
            end = self.new_label()
            self.bind(top)
            self.op("LOAD", self.u16(self.slots[name]))
            self.op("LOAD", self.u16(bound))
            if downward:
                self.op("LT")              # true once the counter is below the bound
                self.jump("JNZ", end)      # ... and that is when the loop is over
            else:
                self.op("LE")              # false once the counter is above it
                self.jump("JZ", end)
            self.block(body)
            self.op("LOAD", self.u16(self.slots[name]))
            if step_slot is None:
                self.op("K", self.u16(self.const("num", 1)))
            else:
                self.op("LOAD", self.u16(step_slot))
            self.op("ADD")
            self.op("STORE", self.u16(self.slots[name]))
            self.jump("JMP", top)
            self.bind(end)
        elif kind == "return":
            if s[1] is None:
                self.op("K", self.u16(self.const("const", None)))
            else:
                self.expr(s[1])
            self.op("RET")
        else:
            raise CinderError(s[-1], "the compiler does not know %r" % (kind,))

    def patch(self):
        for pos, label in self.fixups:
            if isinstance(label, tuple) and label[0] == "fnlocals":
                if label[1] not in self.func_locals:
                    raise CinderError(0, "no function named %r" % label[1])
                self.code[pos] = self.func_locals[label[1]] & 0xFF
                continue
            if isinstance(label, tuple):
                if label[1] not in self.funcs:
                    raise CinderError(0, "no function named %r" % label[1])
                target = self.funcs[label[1]]
            else:
                if label not in self.labels:
                    raise CinderError(0, "an internal label was never placed")
                target = self.labels[label]
            opcode = self.code[pos - 1]
            if opcode in (OP["JMP"], OP["JZ"], OP["JNZ"]):
                delta = target - (pos + 2)
                if delta < -32768 or delta > 32767:
                    raise CinderError(0, "a jump is too far")
                self.code[pos:pos + 2] = self.s16(delta)
            else:
                self.code[pos:pos + 2] = self.u16(target)


def encode(consts, nlocals, code):
    if len(code) > 0xFFFF:
        raise CinderError(0, "the program is longer than 65535 bytes of code")
    out = bytearray(b"CIN1")
    out.append(CI_VERSION)
    out += bytes([len(consts) & 0xFF, (len(consts) >> 8) & 0xFF])
    out += bytes([nlocals & 0xFF, (nlocals >> 8) & 0xFF])
    out += bytes([len(code) & 0xFF, (len(code) >> 8) & 0xFF])
    for kind, value in consts:
        if kind == "num":
            out.append(1)
            out += (value & 0xFFFFFFFFFFFFFFFF).to_bytes(8, "little")
        elif kind == "const":
            if value is None:
                out.append(0)     # nil: a type byte and nothing else, so the pool keeps its size
                continue
            out.append(2)
            out.append(1 if value else 0)
        else:
            data = value.encode("utf-8")
            out.append(3)
            out += bytes([len(data) & 0xFF, (len(data) >> 8) & 0xFF])
            out += data
    out += code
    return bytes(out)


def compile_source(src):
    toks = tokenize(src)
    p = Parser(toks)
    main = p.block(set())
    em = Emitter()
    for name, _, _ in p.funcs:
        em.funcs[name] = 0
    em.block(main)
    em.op("HALT")
    main_locals = em.slot_count
    for name, params, body in p.funcs:
        em.funcs[name] = em.here()
        saved_slots, saved_count = em.slots, em.slot_count
        em.slots, em.slot_count = {}, 0
        for prm in params:
            em.slot(prm)
        em.block(body)
        em.op("K", em.u16(em.const("const", None)))
        em.op("RET")
        em.func_locals[name] = em.slot_count
        em.slots, em.slot_count = saved_slots, saved_count
    em.patch()
    return encode(em.consts, main_locals, bytes(em.code))


def main(argv):
    if len(argv) < 3:
        sys.exit(__doc__)
    src = open(argv[1], encoding="utf-8").read()
    try:
        blob = compile_source(src)
    except CinderError as e:
        sys.exit("cinderbc: %s: %s" % (argv[1], e))
    with open(argv[2], "wb") as f:
        f.write(blob)
    print("cinderbc: %s -> %s, %d bytes" % (argv[1], argv[2], len(blob)))


if __name__ == "__main__":
    main(sys.argv)
