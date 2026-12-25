"""`kmslap chassis ...`: the packaged spaceframe, its rules check, stiffness and CAD."""
from __future__ import annotations

import subprocess
from typing import Annotated, Optional

import typer

from kmslap import dirs

app = typer.Typer(no_args_is_help=True, help="Chassis: FSAE 2027 structural/cockpit rules, parametric spaceframe, "
                                             "packaging, stiffness, CAD.")

Hardpoints = Annotated[Optional[str], typer.Option(help="hardpoints TOML, schema kmslap.suspension.hardpoints/1 (default: kmslap/suspension/hardpoints.toml)")]
Motor = Annotated[str, typer.Option(help="hub motor: dti or amk")]


def _design(hardpoints, motor):
    from kmslap.chassis import packaging
    return packaging.design(hardpoints=hardpoints, motor=motor)


@app.command()
def describe(hardpoints: Hardpoints = None, motor: Motor = "dti",
             out: Annotated[Optional[str], typer.Option(help="also write <out>/chassis_spaceframe.json")] = None):
    """Key dimensions, mass/CG/inertia, clashes, DV sensor views, hardpoint attachments."""
    from kmslap.chassis import export, packaging
    d = _design(hardpoints, motor)
    print(packaging.report(d))
    if out is not None:
        print(export.write_json(d, dirs.out("chassis", out or None) / "chassis_spaceframe.json"))


@app.command()
def check(hardpoints: Hardpoints = None, motor: Motor = "dti",
          manual: Annotated[bool, typer.Option(help="also list the manual (SES / inspection) rules")] = False):
    """Rules check (exit 1 if any rule fails)."""
    from kmslap.chassis import rules
    res = rules.check(_design(hardpoints, motor))
    for r in res:
        print(r)
    if manual:
        for number, text in rules.MANUAL:
            print(f"MANUAL  {number:12s} {text}")
    print(rules.summary(res))
    raise typer.Exit(0 if rules.legal(res) else 1)


@app.command()
def stiffness(hardpoints: Hardpoints = None, torque: Annotated[float, typer.Option(help="N m")] = 1000.0):
    """Torsional stiffness between the axles (3D beam FE), N m/deg."""
    from kmslap.chassis import stiffness as st
    r = st.torsion(_design(hardpoints, "dti").frame, torque)
    print(f"{r['stiffness_nm_per_deg']:.0f} N m/deg ({r['twist_deg']:.3f} deg at {r['torque_nm']:.0f} N m; "
          f"rear held at {', '.join(r['rear_nodes']['L'])} (+R); load at {', '.join(r['front_nodes']['L'])} (+R))")


@app.command()
def packs(hardpoints: Hardpoints = None):
    """Where the accumulator goes: behind the seat / behind the main hoop / beside the driver,
    each refitted with the COSMX and the P50B pack and built into the car (markdown table)."""
    from kmslap.chassis import packs as pks
    print(pks.table(pks.options(hardpoints)))


@app.command()
def compare(motor: Motor = "dti"):
    """The bottom-up car against kmslap's ng_4wd_dti (car/nextgen.py) and what nextgen.py would change."""
    from kmslap.chassis import compare as cmp
    c = cmp.comparison(_design(None, motor), motor)
    print(cmp.report(c))
    print()
    print(cmp.nextgen_changes(c))


@app.command()
def cad(hardpoints: Hardpoints = None, motor: Motor = "dti",
        out: Annotated[Optional[str], typer.Option(help="where to write (default: out/chassis)")] = None,
        png: Annotated[bool, typer.Option(help="also render PNGs")] = True):
    """STEP / STL / glTF and PNGs (build123d through kmslap/accumulator/cad.sh)."""
    d = dirs.out("chassis", out)
    cmd = [str(dirs.PACKAGE / "accumulator" / "cad.sh"), "-m", "kmslap.chassis.cad", "--out", str(d), "--motor", motor]
    if hardpoints:
        cmd += ["--hardpoints", hardpoints]
    if not png:
        cmd.append("--no-png")
    raise typer.Exit(subprocess.call(cmd, cwd=dirs.REPO))
