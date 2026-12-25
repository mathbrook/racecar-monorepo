"""`kmslap accumulator ...`: layouts, rules checks, the near-600 V enumeration, CAD."""
from __future__ import annotations

import subprocess
from typing import Annotated, Optional

import typer

from kmslap import dirs

app = typer.Typer(no_args_is_help=True, help="Accumulator design: FSAE 2027 rules checker, layout generator, CAD.")

# kmslap.accumulator.cells.CELLS, here so completion doesn't import it (tests check they match)
CELL_NAMES = ("cosmx", "p45b", "p50b", "50s")
CellArg = Annotated[str, typer.Argument(help=f"{', '.join(CELL_NAMES)} or a datasheet .toml",
                                        autocompletion=lambda: list(CELL_NAMES))]
Modules = Annotated[Optional[int], typer.Option(help="Module count (default: the fewest within 120 V / 6 MJ / 12 kg)")]
Rows = Annotated[int, typer.Option(help="Module compartments across the pack, per layer")]
Layers = Annotated[int, typer.Option(help="1 or 2 stacked layers of Modules")]


def _layout(cell, series, parallel, modules, rows, layers, design=None):
    import tomllib
    from pathlib import Path

    from kmslap.accumulator import cells, layout, rules
    from kmslap.accumulator.design import apply_overrides
    lay = layout.generate(cells.load(cell), series, parallel, modules, rows, layers)
    if design:
        apply_overrides(lay.design, tomllib.loads(Path(design).read_text()))
        lay.results = rules.check(lay.design)
    return lay


@app.command()
def layout(cell: CellArg, series: int, parallel: int, modules: Modules = None, rows: Rows = 2, layers: Layers = 1,
           out: Annotated[Optional[str], typer.Option(help="also write <out>/*.json and .obj (box model)")] = None):
    """Lay out a pack: Modules, container, mass/CG/inertia, electrical figures, rules."""
    from kmslap.accumulator import export
    from kmslap.accumulator.layout import describe
    lay = _layout(cell, series, parallel, modules, rows, layers)
    print(describe(lay))
    if out is not None:
        d = dirs.out("accumulator", out or None)
        stem = f"accumulator_{lay.cell.name}_{series}s{parallel}p_{len(lay.modules)}m"
        print(export.write_json(lay, d / f"{stem}.json"))
        print(export.write_obj(lay, d / f"{stem}.obj"))


@app.command()
def check(cell: CellArg, series: int, parallel: int, modules: Modules = None, rows: Rows = 2, layers: Layers = 1,
          design: Annotated[Optional[str], typer.Option(help="design TOML: [container], [electrical], [modules] "
                                                              "fields that settle the 'review' items")] = None,
          manual: Annotated[bool, typer.Option(help="also list the manual (SES / inspection) rules")] = False):
    """Rules check of a layout (exit 1 if any rule fails)."""
    from kmslap.accumulator import rules
    lay = _layout(cell, series, parallel, modules, rows, layers, design)
    for r in lay.results:
        print(r)
    if manual:
        for number, text in rules.MANUAL:
            print(f"MANUAL  {number:12s} {text}")
    print(rules.summary(lay.results))
    raise typer.Exit(0 if lay.legal else 1)


@app.command("enumerate")
def enumerate_(cell: Annotated[Optional[list[str]], typer.Argument(help="cells (default: all)")] = None,
               window: Annotated[int, typer.Option(help="series counts below the 600 V maximum to try")] = 4,
               pmax: Annotated[Optional[int], typer.Option(help="largest parallel count")] = None,
               rows: Rows = 2, layers: Layers = 1,
               all_: Annotated[bool, typer.Option("--all", help="list illegal ones too")] = False):
    """Every (series, parallel, cell) near 600 V, each with the fewest legal Modules, and its key numbers."""
    from kmslap.accumulator import cells, layout, rules
    print(f"{'cell':6s} {'s x p':>8s} {'mod':>3s} {'Vmax':>6s} {'kWh':>5s} {'kg':>6s} {'Icont':>6s} {'Pcont':>6s} "
          f"{'Ppeak':>6s} {'mOhm':>5s} {'link A':>6s}  rules")
    for name in cell or list(cells.CELLS):
        c = cells.load(name)
        ps = range(1, (pmax or (3 if c.form == "pouch" else 12)) + 1)
        for lay in layout.enumerate_layouts(c, ps, window, rows, layers):
            if not (lay.legal or all_):
                continue
            e = lay.electrical
            fails = ", ".join(r.rule for r in lay.results if r.status == rules.FAIL)
            print(f"{name:6s} {lay.series:>4d}x{lay.parallel:<3d} {len(lay.modules):>3d} {e['v_max']:6.1f} "
                  f"{e['energy_kwh']:5.2f} {lay.mass:6.1f} {e['i_cont']:6.0f} {e['p_cont_kw']:6.0f} {e['p_peak_kw']:6.0f} "
                  f"{e['resistance'] * 1e3:5.0f} {e['link_min_a'] or '-':>6}  {('FAIL ' + fails) if fails else 'legal'}")


@app.command()
def cad(cell: CellArg, series: int, parallel: int, modules: Modules = None, rows: Rows = 2, layers: Layers = 1,
        out: Annotated[Optional[str], typer.Option(help="where to write (default: out/accumulator)")] = None,
        png: Annotated[bool, typer.Option(help="also render PNGs (matplotlib)")] = True):
    """STEP / STL / glTF assembly and PNG renders (build123d, fetched by cad.sh on first use)."""
    d = dirs.out("accumulator", out)
    cmd = [str(dirs.PACKAGE / "accumulator" / "cad.sh"), "-m", "kmslap.accumulator.cad", cell, str(series),
           str(parallel), "--rows", str(rows), "--layers", str(layers), "--out", str(d)]
    if modules:
        cmd += ["--modules", str(modules)]
    if not png:
        cmd.append("--no-png")
    raise typer.Exit(subprocess.call(cmd, cwd=dirs.REPO))
