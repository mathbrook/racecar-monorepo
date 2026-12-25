"""Chassis design toolkit (tq #494): the FSAE 2027 structural, cockpit and driver rules as
checks (rules.py, digest in RULES.md), a parametric steel spaceframe with rules roles on
every tube (frame.py), the 95th-percentile driver template (driver.py), the car packaged
around it with clashes, DV sensor views and mass properties (packaging.py), a 3D beam FE
torsional stiffness (stiffness.py), the suspension hardpoints shared with #495
(read from #495's kmslap.suspension.hardpoints/1 file by hardpoints.py), JSON export, and CAD with build123d (cad.py, run
through kmslap/accumulator/cad.sh).
"""
