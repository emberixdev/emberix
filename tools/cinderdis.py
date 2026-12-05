#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Disassemble a compiled Cinder app: cinderdis.py FILE.cin"""
import sys

OPS = ["NOP", "K", "LOAD", "STORE", "ADD", "SUB", "MUL", "DIV", "MOD", "NEG", "NOT", "LT", "LE",
       "EQ", "NE", "JMP", "JZ", "JNZ", "CALLK", "CALL", "RET", "GETK", "GET", "SETK", "SET",
       "NEWT", "LEN", "CONCAT", "HALT", "DUP", "POP"]
BUILTINS = ["say", "abs", "min", "max", "len", "str"]
SIZE = {op: 0 for op in OPS}
SIZE.update({"K": 2, "LOAD": 2, "STORE": 2, "JMP": 2, "JZ": 2, "JNZ": 2, "CALLK": 2, "CALL": 4,
             "GETK": 2, "SETK": 2, "NEWT": 1, "CONCAT": 1})


def main(argv):
    if len(argv) < 2:
        sys.exit(__doc__)
    b = open(argv[1], "rb").read()
    if b[:4] != b"CIN1":
        sys.exit("not a compiled Cinder program")
    if b[4] != 2:
        sys.exit("this program was built for Cinder format %d, the machine reads 2" % b[4])
    consts = int.from_bytes(b[5:7], "little")
    nlocals = int.from_bytes(b[7:9], "little")
    codelen = int.from_bytes(b[9:11], "little")
    at = 11
    pool = []
    for _ in range(consts):
        t = b[at]
        at += 1
        if t == 0:
            pool.append("nil")
        elif t == 1:
            pool.append(str(int.from_bytes(b[at:at + 8], "little", signed=True)))
            at += 8
        elif t == 2:
            pool.append("true" if b[at] else "false")
            at += 1
        else:
            n = int.from_bytes(b[at:at + 2], "little")
            at += 2
            pool.append(repr(b[at:at + n].decode("utf-8")))
            at += n
    code = b[at:at + codelen]
    print("%s: %d constants, %d locals, %d bytes of code" % (argv[1], consts, nlocals, codelen))
    for i, c in enumerate(pool):
        print("  K%-3d %s" % (i, c))
    ip = 0
    while ip < len(code):
        start = ip
        op = OPS[code[ip]] if code[ip] < len(OPS) else "?%d" % code[ip]
        ip += 1
        args = ""
        size = SIZE.get(op, 0)
        if size == 1:
            args = str(code[ip])
            ip += 1
        elif size == 2:
            v = int.from_bytes(code[ip:ip + 2], "little")
            if op in ("K", "GETK", "SETK"):
                args = "K%d %s" % (v, pool[v] if v < len(pool) else "?")
                ip += 2
            elif op == "CALLK":
                idx, argc = code[ip], code[ip + 1]
                args = "%s argc=%d" % (BUILTINS[idx] if idx < len(BUILTINS) else "?", argc)
                ip += 2
            elif op in ("JMP", "JZ", "JNZ"):
                args = "-> %d" % (ip + 2 + int.from_bytes(code[ip:ip + 2], "little", signed=True))
                ip += 2
            else:
                args = str(v)
                ip += 2
        elif size == 4:
            args = "-> %d argc=%d locals=%d" % (int.from_bytes(code[ip:ip + 2], "little"),
                                               code[ip + 2], code[ip + 3])
            ip += 4
        print("  %4d  %-7s %s" % (start, op, args))


if __name__ == "__main__":
    main(sys.argv)
