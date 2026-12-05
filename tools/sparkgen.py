#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Generate the kernel's Spark tables from core/lua/ember/spark.lua.

Spark is defined once, in Lua, where people can read it. This tool reads the two
declarative literals in that file (`M.calls` and `M.errors`) and writes:

    build/gen/spark_ids.h    enum spark_call_id, enum spark_error_code, counts
    build/gen/spark_table.c  the C tables the kernel compiles in

Both outputs are byte-deterministic: same spark.lua, same bytes. `--check` validates
spark.lua alone (contiguous ids, unique names, groups, limits) without writing anything,
and is what the Makefile runs before every build.

Usage: sparkgen.py SPARK.lua OUTDIR | sparkgen.py --check SPARK.lua
"""
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from shapec import Parser, tokenize, ShapeError  # the same declarative reader Shapes use

CAPS = ("none", "cup", "mem", "file", "setting", "message", "time", "device")
MAX_ARGS, MAX_RETS = 6, 3


def literal_after(src, marker):
    """Return the source text of the table literal that follows `marker`."""
    i = src.index(marker) + len(marker)
    while i < len(src) and src[i] in " \t\r\n":
        i += 1
    if i >= len(src) or src[i] != "{":
        raise ShapeError("%s must be followed by a table literal" % marker.strip())
    start, depth, j = i, 0, i
    while j < len(src):
        c = src[j]
        if c == "-" and src.startswith("--", j):
            nl = src.find("\n", j)
            j = len(src) if nl < 0 else nl + 1
            continue
        if c in "\"'":
            q, j = c, j + 1
            while j < len(src) and src[j] != q:
                j += 2 if src[j] == "\\" else 1
            j += 1
            continue
        if c == "{":
            depth += 1
        elif c == "}":
            depth -= 1
            if depth == 0:
                return src[start:j + 1]
        j += 1
    raise ShapeError("%s: table literal is not closed" % marker.strip())


def rows(src, marker):
    """Parse one `{ { id = .., name = .. }, ... }` list into a list of field dicts."""
    table = Parser(tokenize(literal_after(src, marker))).value()
    if table["named"]:
        raise ShapeError("%s: expected a plain list, found named fields" % marker.strip())
    out = []
    for n, item in enumerate(table["items"], 1):
        if not isinstance(item, dict) or item["items"]:
            raise ShapeError("%s entry %d must be a table of named fields" % (marker.strip(), n))
        out.append(item["named"])
    return out


def load(path):
    src = open(path, encoding="utf-8").read()
    calls = rows(src, "M.calls =")
    errors = rows(src, "M.errors =")
    groups_m = re.search(r"M\.groups = \{(.*?)\}", src, re.S)
    if not groups_m:
        raise ShapeError("M.groups is missing")
    groups = [g.strip().strip('"\'') for g in groups_m.group(1).split(",") if g.strip()]

    if len(calls) > 255:
        raise ShapeError("%d Spark calls is more than the 255 an id byte can hold" % len(calls))
    names, ids = set(), set()
    last_group = -1
    for n, c in enumerate(calls, 1):
        extra = set(c) - {"id", "name", "args", "rets", "cost", "cap"}
        if extra:
            raise ShapeError("call %d: unknown field(s): %s" % (n, ", ".join(sorted(extra))))
        if c.get("id") != n:
            raise ShapeError("call %d: id must be %d (ids are contiguous, in group order)" % (n, n))
        name = c.get("name")
        if not isinstance(name, str) or not re.fullmatch(r"[a-z]+\.[a-z_]+", name):
            raise ShapeError("call %d: name must look like group.action, lower case" % n)
        if name in names:
            raise ShapeError("call %d: '%s' is declared twice" % (n, name))
        names.add(name)
        group = name.split(".")[0]
        if group not in groups:
            raise ShapeError("call %d: group '%s' is not in M.groups" % (n, group))
        gi = groups.index(group)
        if gi < last_group:
            raise ShapeError("call %d: '%s' is out of group order" % (n, name))
        last_group = gi
        if not isinstance(c.get("args"), int) or not 0 <= c["args"] <= MAX_ARGS:
            raise ShapeError("call %d: args must be 0..%d" % (n, MAX_ARGS))
        if not isinstance(c.get("rets"), int) or not 0 <= c["rets"] <= MAX_RETS:
            raise ShapeError("call %d: rets must be 0..%d" % (n, MAX_RETS))
        if c.get("cost") not in (0, 1, 2):
            raise ShapeError("call %d: cost must be 0 (constant), 1 (path) or 2 (block)" % n)
        if c.get("cap") not in CAPS:
            raise ShapeError("call %d: cap must be one of %s" % (n, ", ".join(CAPS)))

    for n, e in enumerate(errors):
        if set(e) != {"id", "name", "text"}:
            raise ShapeError("error %d: needs exactly id, name and text" % n)
        if e["id"] != n:
            raise ShapeError("error %d: id must be %d (errors are contiguous from 0)" % (n, n))
        if not re.fullmatch(r"[A-Z][A-Z0-9_]*", e["name"]):
            raise ShapeError("error %d: name must be UPPER_CASE" % n)
        if not isinstance(e["text"], str) or not e["text"]:
            raise ShapeError("error %d: text is required" % n)
    return groups, calls, errors


def cname(name):
    return name.replace(".", "_").upper()


def emit_ids(groups, calls, errors):
    out = ["/* SPDX-License-Identifier: Apache-2.0 */",
           "/* generated by tools/sparkgen.py from core/lua/ember/spark.lua: do not edit */",
           "#ifndef EMBERIX_SPARK_IDS_H", "#define EMBERIX_SPARK_IDS_H", "",
           "#define SPARK_CALL_COUNT  %d" % len(calls),
           "#define SPARK_ERROR_COUNT %d" % len(errors),
           "#define SPARK_GROUP_COUNT %d" % len(groups), "",
           "enum spark_call_id {"]
    for c in calls:
        out.append("\tSPARK_%s = %d," % (cname(c["name"]), c["id"]))
    out += ["};", "", "enum spark_error_code {"]
    for e in errors:
        out.append("\tSPARK_E_%s = %d," % (e["name"], e["id"]))
    out += ["};", "", "#endif", ""]
    return "\n".join(out)


def emit_table(groups, calls, errors):
    out = ["/* SPDX-License-Identifier: Apache-2.0 */",
           "/* generated by tools/sparkgen.py from core/lua/ember/spark.lua: do not edit */",
           "#include <emberix/spark.h>", "", "const char *const spark_group_names[SPARK_GROUP_COUNT] = {"]
    for g in groups:
        out.append('\t"%s",' % g)
    out += ["};", "", "const struct spark_call spark_calls[SPARK_CALL_COUNT] = {"]
    for c in calls:
        out.append('\t{ "%s", %d, %d, %d, SPARK_CAP_%s },' % (c["name"], c["args"], c["rets"], c["cost"],
                                                              c["cap"].upper()))
    out += ["};", "", "const struct spark_error spark_errors[SPARK_ERROR_COUNT] = {"]
    for e in errors:
        out.append('\t{ "%s", "%s" },' % (e["name"], e["text"]))
    out += ["};", ""]
    return "\n".join(out)


def main(argv):
    if len(argv) == 3 and argv[1] == "--check":
        groups, calls, errors = load(argv[2])
        print("sparkgen: %s is consistent: %d calls in %d groups, %d errors"
              % (argv[2], len(calls), len(groups), len(errors)))
        return 0
    if len(argv) != 3:
        sys.exit(__doc__)
    try:
        groups, calls, errors = load(argv[1])
    except ShapeError as e:
        sys.exit("sparkgen: %s: %s" % (argv[1], e))
    outdir = argv[2]
    os.makedirs(outdir, exist_ok=True)
    with open(os.path.join(outdir, "spark_ids.h"), "w") as f:
        f.write(emit_ids(groups, calls, errors))
    with open(os.path.join(outdir, "spark_table.c"), "w") as f:
        f.write(emit_table(groups, calls, errors))
    print("sparkgen: %d Spark calls, %d errors -> %s/spark_ids.h, %s/spark_table.c"
          % (len(calls), len(errors), outdir, outdir))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
