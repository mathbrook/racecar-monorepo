"""Check the MCU pin map against ST's open pin database.
current.csv: pins from the Altium netlist (U1). changes.csv: planned moves with the AF signal each
needs. Writes final.csv; fails on a missing AF, a doubled net or an unknown pin.
STM32H723ZGTx.xml: https://raw.githubusercontent.com/STMicroelectronics/STM32_open_pin_data/master/mcu/STM32H723ZGTx.xml"""
import csv, re, collections, sys, os, urllib.request, xml.etree.ElementTree as ET
X = "STM32H723ZGTx.xml"
if not os.path.exists(X):
    urllib.request.urlretrieve("https://raw.githubusercontent.com/STMicroelectronics/STM32_open_pin_data/master/mcu/" + X, X)
sig = {p.get("Name"): {s.get("Name") for s in p if s.tag.endswith("Signal")} for p in ET.parse(X).getroot().iter() if p.tag.endswith("Pin")}
cur = {r["pin"]: r["net"] for r in csv.DictReader(open("current.csv"))}
final = dict(cur); err = []
for r in csv.DictReader(open("changes.csv")):
    if r["pin"] not in sig: err.append(("no pin", r["pin"]))
    elif r["signal"] and r["signal"] not in sig[r["pin"]]: err.append(("missing AF", r["pin"], r["signal"]))
    final[r["pin"]] = r["net"]
dup = [n for n, c in collections.Counter(final.values()).items() if c > 1]
open("final.csv", "w").write("pin,net\n" + "\n".join(f"{k},{v}" for k, v in sorted(final.items())))
print("errors", err, "duplicates", dup); print("removed from the MCU:", sorted(set(cur.values()) - set(final.values())))
sys.exit(1 if err or dup else 0)
