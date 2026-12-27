"""Check a KiCad ERC JSON report for this project.

KiCad sets rule severities per project, not per sheet, so `label_dangling` stays a warning
while most sheets are still interface-only. This script holds the sheets that have parts
to the stricter rule: no errors anywhere, and no dangling label or unconnected pin on a
sheet listed in DRAWN.

    cd hardware/vehicle-computer
    nix shell nixpkgs#kicad -c kicad-cli sch erc --severity-all --format json -o /tmp/erc.json vehicle-computer.kicad_sch
    nix shell nixpkgs#python3 -c python3 tools/erc_check.py /tmp/erc.json
"""
import collections
import glob
import json
import os
import re
import sys

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DRAWN = {"mcu_domain.kicad_sch", "bspd.kicad_sch"}
STRICT = {"label_dangling", "pin_not_connected", "unconnected_wire_endpoint"}

where = {}
for fn in glob.glob(os.path.join(HERE, "*.kicad_sch")):
    for u in re.findall(r'\(uuid "([0-9a-f-]+)"\)', open(fn).read()):
        where.setdefault(u, os.path.basename(fn))

report = json.load(open(sys.argv[1]))
counts = collections.Counter()
bad = []
for sheet in report["sheets"]:
    for v in sheet["violations"]:
        files = {where.get(i.get("uuid"), "?") for i in v["items"]}
        counts[(v["severity"], v["type"])] += 1
        if v["severity"] == "error" or (v["type"] in STRICT and files & DRAWN):
            bad.append("%s %s in %s: %s" % (v["severity"], v["type"], ",".join(sorted(files)),
                                            "; ".join(i["description"] for i in v["items"])))
for (sev, typ), n in sorted(counts.items()):
    print("%5d %-8s %s" % (n, sev, typ))
for b in bad:
    print("FAIL", b)
print("OK" if not bad else "%d failures" % len(bad))
sys.exit(1 if bad else 0)
