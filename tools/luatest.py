#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Run the core Lua suite: compile every Cinder script, then run tests/lua/*.lua.

Needs a real Lua 5.4: the `lua5.4` or `lua` program if it is installed, otherwise the
`lupa` Python package (`pip install lupa`). Nothing here re-implements Lua: the point of
the suite is that the shared core files run on the same VM the system will embed.
"""
import glob
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LUA_PATH = ";".join([os.path.join(ROOT, "core/lua/?.lua"),
                     os.path.join(ROOT, "core/lua/?/init.lua"),
                     os.path.join(ROOT, "tests/lua/?.lua")])


def compile_cinder():
    outdir = os.path.join(ROOT, "build/cinder")
    os.makedirs(outdir, exist_ok=True)
    sources = sorted(glob.glob(os.path.join(ROOT, "core/lua/scripts/*.cinder")))
    games = sorted(glob.glob(os.path.join(ROOT, "core/lua/games/*.cinder")))
    if games:
        os.makedirs(os.path.join(outdir, "games"), exist_ok=True)
    for src in sources + games:
        sub = "games/" if os.path.dirname(src).endswith("games") else ""
        out = os.path.join(outdir, sub + os.path.basename(src)[:-len(".cinder")] + ".lua")
        r = subprocess.run([sys.executable, os.path.join(ROOT, "tools/cinderc.py"), src, "-o", out],
                           cwd=ROOT, capture_output=True, text=True)
        print(r.stdout.strip())
        if r.returncode:
            print(r.stderr.strip())
            return False
    return True


def run_with_binary(exe, files):
    env = dict(os.environ, LUA_PATH=LUA_PATH + ";;")
    for f in files:
        r = subprocess.run([exe, f], cwd=ROOT, env=env, capture_output=True, text=True)
        print(r.stdout.strip())
        if r.returncode:
            print(r.stderr.strip())
            return False
    return True


def run_with_lupa(files):
    from lupa.lua54 import LuaRuntime
    lua = LuaRuntime(unpack_returned_tuples=True)
    lua.execute('package.path = %r .. ";" .. package.path' % LUA_PATH)
    for f in files:
        try:
            lua.execute(open(f, encoding="utf-8").read())
        except Exception as e:                       # a Lua error or a syntax error
            print("  FAIL %s: %s" % (os.path.relpath(f, ROOT), e))
            return False
    return True


def find_lua():
    for exe in ("lua5.4", "lua"):
        for d in os.environ.get("PATH", "").split(os.pathsep):
            cand = os.path.join(d, exe)
            if os.path.isfile(cand) and os.access(cand, os.X_OK):
                return cand
    return None


def check_cinder_rules():
    """The language refuses what it says it refuses, with a reason that says why."""
    sys.path.insert(0, os.path.join(ROOT, "tools"))
    import cinderc
    import sparkgen
    _, calls, _ = sparkgen.load(os.path.join(ROOT, "core/lua/ember/spark.lua"))
    ids = {c["name"]: c["id"] for c in calls}
    bad = [
        ("local x = 1\n", "--!cinder 1"),
        ("--!cinder 1\nlocal t = os.time()\n", "'os' is not available"),
        ("--!cinder 1\nlocal t = print\n", "'print' is not available"),
        ("--!cinder 1\ncounter = 1\n", "undeclared global 'counter'"),
        ("--!cinder 1\nfunction f() end\n", "local function f"),
        ("--!cinder 1\nlocal a = spark.file.teleport(1)\n", "Spark has no call 'file.teleport'"),
        ("--!cinder 1\nlocal a = spark.file.open\n", "must be called"),
        ("--!cinder 1\nlocal a = spark.file(1)\n", "spark.group.call"),
        ("--!cinder 1\nlocal n = 1.5s\n", "whole number of units"),
        ("--!cinder 1\nlocal d = t\"2026-02-30\"\n", "not a date"),
        ("--!cinder 1\nlocal d = t\"next tuesday\"\n", "is not a date"),
    ]
    for src, want in bad:
        try:
            cinderc.compile_cinder(src, ids)
        except cinderc.CinderError as e:
            if want not in str(e):
                print("  FAIL cinder rule: '%s' -> '%s' (wanted '%s')" % (src.strip(), e, want))
                return False
        else:
            print("  FAIL cinder rule: '%s' compiled but should not" % src.strip())
            return False
    # And what it says it allows, it allows.
    ok = [
        "--!cinder 1\nlocal t = { a = 1, b = 2 }\nlocal a, b = 1, 2\nlocal function f(x) x = x + 1 return x end\n"
        "for i = 1, 3 do a = a + i end\nfor k, v in pairs(t) do b = b + v end\nlocal s = t\"2026-12-05\"\n",
        "--!cinder 1\nlocal n = 250ms + 1h\nlocal q = spark.time.mono()\n",
    ]
    for src in ok:
        try:
            cinderc.compile_cinder(src, ids)
        except cinderc.CinderError as e:
            print("  FAIL cinder rule: valid script rejected: %s" % e)
            return False
    print("  %-24s %4d rules ok" % ("cinder rules", len(bad) + len(ok)))
    return True


def main():
    if not compile_cinder():
        return 1
    if not check_cinder_rules():
        return 1
    files = sorted(glob.glob(os.path.join(ROOT, "tests/lua/test_*.lua")))
    print("Lua suite: %d files" % len(files))
    exe = find_lua()
    if exe:
        print("using %s" % exe)
        ok = run_with_binary(exe, files)
    else:
        try:
            import lupa                                     # noqa: F401
        except ImportError:
            print("no lua5.4 and no lupa: install one of them to run the Lua suite")
            return 2
        print("using lupa (Lua 5.4)")
        ok = run_with_lupa(files)
    print("all Lua tests passed" if ok else "Lua suite FAILED")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
