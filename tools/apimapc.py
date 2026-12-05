#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""API-map compiler: Lua map file -> FLXM binary table.

A map file says where one foreign API's calls go. Each entry is one of the manifesto's
three answers:

    { name = "CreateFileW",  action = "route",      spark = "file.open" }
    { name = "GetTickCount64", action = "synthesize", provider = "cup-clock" }
    { name = "OpenProcess",  action = "deny",       reason = "cups cannot open each other" }

Compiling resolves each `spark` name to its number against core/lua/ember/spark.lua, so
the kernel never sees a string it has to interpret on the hot path. Output, "FLXM":

    header (64 B) | open-addressing table of 20-byte entries | NUL-terminated string pool

Deterministic: same map + same Spark table = byte-identical output.

Usage: apimapc.py MAP.lua OUT.flxm [--spark core/lua/ember/spark.lua]
"""
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from shapec import Parser, tokenize, ShapeError
import sparkgen

ACTIONS = {"deny": 0, "route": 1, "synthesize": 2}
MAX_CALLS = 512
MAX_DETAIL = 96
HDR_SIZE, ENT_SIZE = 64, 20
FLXM_VERSION = 1


def fold(s):
    return "".join(chr(ord(c) + 32) if "A" <= c <= "Z" else c for c in s)


def parse(src, spark_ids):
    p = Parser(tokenize(src))
    doc = {}
    while p.peek()[0] != "eof":
        _, name, ln = p.expect("id")
        if name != "map":
            raise ShapeError("line %d: a map file defines only 'map' (found '%s')" % (ln, name))
        if "map" in doc:
            raise ShapeError("line %d: 'map' is defined twice" % ln)
        p.expect("p", "=")
        doc["map"] = p.value()
    if "map" not in doc:
        raise ShapeError("a map file must define a 'map' table")
    m = doc["map"]
    if m["items"]:
        raise ShapeError("map must be a table of named fields")
    f = m["named"]
    bad = set(f) - {"name", "version", "api", "calls"}
    if bad:
        raise ShapeError("map: unknown field(s): %s" % ", ".join(sorted(bad)))
    if f.get("version") != 1:
        raise ShapeError("map.version must be 1")
    for k, lim in (("name", 23), ("api", 15)):
        v = f.get(k)
        if not isinstance(v, str) or not 0 < len(v.encode()) <= lim or any(c in v for c in "/\\%") \
                or any(ord(c) < 0x21 for c in v):
            raise ShapeError("map.%s must be a plain name of 1 to %d bytes" % (k, lim))
    calls = f.get("calls")
    if not isinstance(calls, dict) or not calls["items"]:
        raise ShapeError("map.calls must be a list of at least one call")
    if len(calls["items"]) > MAX_CALLS:
        raise ShapeError("map.calls: %d calls is more than the limit of %d" % (len(calls["items"]), MAX_CALLS))

    out, seen = [], set()
    for n, item in enumerate(calls["items"], 1):
        if not isinstance(item, dict) or item["items"]:
            raise ShapeError("call %d must be a table of named fields" % n)
        e = item["named"]
        name = e.get("name")
        if not isinstance(name, str) or not 0 < len(name.encode()) <= 95 or any(ord(c) < 0x21 for c in name):
            raise ShapeError("call %d: 'name' must be a plain string of 1 to 95 bytes" % n)
        what = "call %s" % name
        action = ACTIONS.get(e.get("action"))
        if action is None:
            raise ShapeError("%s: 'action' must be \"deny\", \"route\" or \"synthesize\"" % what)
        if action == 1:
            sp = e.get("spark")
            if not isinstance(sp, str):
                raise ShapeError("%s: a route needs spark = \"group.call\"" % what)
            if sp not in spark_ids:
                raise ShapeError("%s: '%s' is not a Spark call (see core/lua/ember/spark.lua)" % (what, sp))
            detail, sid = sp, spark_ids[sp]
            bad = set(e) - {"name", "action", "spark"}
        elif action == 2:
            prov = e.get("provider")
            if not isinstance(prov, str) or not 0 < len(prov.encode()) <= 31 or any(ord(c) < 0x21 for c in prov):
                raise ShapeError("%s: a synthesize needs provider = \"name\" (1 to 31 plain bytes)" % what)
            detail, sid = prov, 0
            bad = set(e) - {"name", "action", "provider"}
        else:
            if "spark" in e or "provider" in e:
                raise ShapeError("%s: a deny takes no spark or provider" % what)
            detail = e.get("reason", "denied by the Shape")
            if not isinstance(detail, str) or not 0 < len(detail.encode()) <= MAX_DETAIL or any(ord(c) < 0x20 for c in detail):
                raise ShapeError("%s: the deny reason must be 1 to %d bytes of plain text" % (what, MAX_DETAIL))
            sid = 0
            bad = set(e) - {"name", "action", "reason"}
        if bad:
            raise ShapeError("%s: unknown field(s): %s" % (what, ", ".join(sorted(bad))))
        key = fold(name)
        if key in seen:
            raise ShapeError("%s is declared twice (names are case-insensitive)" % what)
        seen.add(key)
        out.append((name, key, action, sid, detail))
    out.sort(key=lambda r: r[1])
    return f["name"], f["api"], out


def compile_map(src, spark_ids):
    name, api, rows = parse(src, spark_ids)
    slots = 8
    while slots < 2 * len(rows):
        slots *= 2
    pool, offs = bytearray(), {}

    def intern(s):
        if not s:
            return 0, 0
        if s not in offs:
            offs[s] = len(pool)
            pool.extend(s.encode() + b"\0")
        return offs[s], len(s.encode())

    api_off, api_len = intern(api)
    entries = [None] * slots
    for orig, key, action, sid, detail in rows:
        noff, nlen = intern(orig)
        toff, tlen = intern(detail)
        h = 0x811C9DC5
        for ch in key.encode():
            h = ((h ^ ch) * 0x01000193) & 0xFFFFFFFF
        i = h & (slots - 1)
        while entries[i] is not None:
            i = (i + 1) & (slots - 1)
        entries[i] = struct.pack("<IIHBB IHB B", h, noff, nlen, action, sid, toff, tlen, 0, 0)
    empty = b"\0" * ENT_SIZE
    tab = b"".join(e if e is not None else empty for e in entries)

    table_off = HDR_SIZE
    strings_off = table_off + len(tab)
    total = strings_off + len(pool)
    hdr = struct.pack("<4sHHIIIIIIII24s", b"FLXM", FLXM_VERSION, 0, total, 0, len(rows), slots,
                      table_off, strings_off, len(pool), api_off, name.encode().ljust(24, b"\0"))
    assert len(hdr) == HDR_SIZE, len(hdr)
    blob = bytearray(hdr + tab + bytes(pool))
    h = 0x811C9DC5
    for ch in blob:
        h = ((h ^ ch) * 0x01000193) & 0xFFFFFFFF
    struct.pack_into("<I", blob, 12, h)
    return bytes(blob), name, len(rows), api_len


def main(argv):
    args, spark_path = [], "core/lua/ember/spark.lua"
    i = 1
    while i < len(argv):
        if argv[i] == "--spark" and i + 1 < len(argv):
            spark_path = argv[i + 1]
            i += 2
        else:
            args.append(argv[i])
            i += 1
    if len(args) != 2:
        sys.exit(__doc__)
    _, calls, _ = sparkgen.load(spark_path)
    spark_ids = {c["name"]: c["id"] for c in calls}
    try:
        blob, name, count, _ = compile_map(open(args[0], encoding="utf-8").read(), spark_ids)
    except ShapeError as e:
        sys.exit("apimapc: %s: %s" % (args[0], e))
    open(args[1], "wb").write(blob)
    print("apimapc: %s -> %s: '%s', %d calls, %d bytes" % (args[0], args[1], name, count, len(blob)))


if __name__ == "__main__":
    main(sys.argv)
