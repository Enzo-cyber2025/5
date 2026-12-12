#!/usr/bin/env python3
"""Turn the report-*.json files of a test run into a Markdown summary."""
import glob
import json
import os
import sys

d = sys.argv[1]
reports = [json.load(open(p)) for p in sorted(glob.glob(os.path.join(d, "report-*.json")))]
print("# Static recompiler: original vs recompiled, byte for byte\n")
if not reports:
    print("No report was produced.")
    sys.exit(0)
print("| recompiled for | programs | identical output | bytes compared | x86 instructions translated | originals run by |")
print("|---|---|---|---|---|---|")
for r in reports:
    print("| %s (%s) | %d | %d | %d | %d | %s |" % (r["tag"], r["machine"], r["programs"], r["identical"], r["output_bytes_compared"],
                                             r["instructions_translated"], ", ".join(r["references"])))
for r in reports:
    bad = [x for x in r["results"] if not x["ok"]]
    if bad:
        print("\n## Differences on %s\n" % r["tag"])
        for x in bad:
            why = x.get("error") or json.dumps({k: v for k, v in x.get("compare", {}).items() if not v["identical"]})[:500] or x.get("stderr", "")
            print("- `%s/%s`: %s" % (x["variant"], x["test"], why.replace("\n", " ")[:600]))
variants = sorted({x["variant"] for r in reports for x in r["results"]})
tests = sorted({x["test"] for r in reports for x in r["results"]})
print("\n## Matrix\n")
print("| program | " + " | ".join("%s / %s" % (v, r["tag"]) for r in reports for v in variants) + " |")
print("|---|" + "---|" * (len(variants) * len(reports)))
for t in tests:
    row = []
    for r in reports:
        idx = {(x["variant"], x["test"]): x for x in r["results"]}
        for v in variants:
            x = idx.get((v, t))
            row.append("-" if x is None else ("identical" if x["ok"] else "DIFFERENT"))
    print("| %s | %s |" % (t, " | ".join(row)))
