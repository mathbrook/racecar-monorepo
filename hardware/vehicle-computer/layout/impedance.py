#!/usr/bin/env python3
"""Trace widths for the vehicle computer's controlled-impedance classes.

A 2D quasi-static finite-difference field solver (Laplace on a uniform grid,
the method of atlc and of every "2D field solver" impedance tool): solve for
the potential with and without the dielectrics, take the per-length
capacitance from the field energy, Z0 = 1 / (c * sqrt(C * C_air)).
Differential pairs are solved in odd mode (+1 V / -1 V): Zdiff = 2 * Zodd.

Stack-up: JLCPCB JLC06161H-1080 (1.6 mm, 6 layers), numbers from
https://jlcpcb.com/impedance (fetched 2026-12-27). See LAYOUT.md.

Assumptions (state them with the result):
- rectangular trace cross-section (no etch trapezoid), finished copper
  thickness as JLCPCB lists it (outer 35 um, inner 15.2 um);
- outer layers under solder mask: 20 um over bare laminate, 15 um over
  copper, Er 3.8 (typical LPI; JLCPCB's calculator also models mask);
- Dk at the values JLCPCB lists (1080 3.91, 7628 4.4, core 4.6), no
  frequency dispersion, no loss: quasi-static is good to a few % below
  ~5 GHz for these heights;
- reference planes ideal and continuous.
Confirm the final widths with JLCPCB's own calculator when ordering
(impedance tolerance +-10 %).

Usage: python3 impedance.py [--quick]   (writes impedance.json next to it)
"""
import json
import sys
from pathlib import Path

import numpy as np
import scipy.sparse as sp
import scipy.sparse.linalg as spla

C0 = 299_792_458.0
EPS0 = 8.8541878128e-12

# JLC06161H-1080 (mm)
CU_OUT = 0.035
CU_IN = 0.0152
PP_1080 = (0.0764, 3.91)     # L1-L2, L5-L6
CORE = (0.55, 4.6)           # L2-L3, L4-L5
PP_7628 = (0.2028, 4.4)      # L3-L4
MASK_ER, MASK_ON_LAM, MASK_ON_CU = 3.8, 0.020, 0.015


def solve(eps, fixed_mask, fixed_val):
    """Laplace on cell-permittivity grid. eps: (ny, nx) per cell;
    nodes (ny+1, nx+1). Bottom row (y=0) and any fixed nodes Dirichlet;
    other borders Neumann. Returns (phi, energy_sum) with energy_sum =
    sum over edges of eps_edge * dphi^2 (multiply by eps0/2 for joules/m)."""
    ny, nx = eps.shape
    NY, NX = ny + 1, nx + 1
    # edge permittivities: horizontal edges between (j,i)-(j,i+1): mean of
    # cells above/below that edge; vertical edges between (j,i)-(j+1,i):
    # mean of cells left/right.
    pad = np.pad(eps, 1, mode="constant", constant_values=0.0)
    # horizontal edge (node row j, between i and i+1): cells (j-1,i) and (j,i)
    eh = 0.5 * (pad[0:NY, 1:NX] + pad[1:NY + 1, 1:NX])          # (NY, nx)
    # vertical edge (node col i, between j and j+1): cells (j,i-1) and (j,i)
    ev = 0.5 * (pad[1:NY, 0:NX] + pad[1:NY, 1:NX + 1])           # (ny, NX)
    # Neumann borders: half-cells outside are absent, so a border edge only
    # sees one cell; the 0.5 factor above with a zero outside cell is the
    # correct half-weight for a symmetric boundary.
    idx = np.arange(NY * NX).reshape(NY, NX)
    rows, cols, vals = [], [], []
    a = idx[:, :-1].ravel(); b = idx[:, 1:].ravel(); w = eh.ravel()
    rows += [a, b, a, b]; cols += [a, b, b, a]; vals += [w, w, -w, -w]
    a = idx[:-1, :].ravel(); b = idx[1:, :].ravel(); w = ev.ravel()
    rows += [a, b, a, b]; cols += [a, b, b, a]; vals += [w, w, -w, -w]
    K = sp.csr_matrix((np.concatenate(vals), (np.concatenate(rows), np.concatenate(cols))),
                      shape=(NY * NX, NY * NX))
    fixed = fixed_mask.copy()
    fixed[0, :] = True
    val = np.where(fixed_mask, fixed_val, 0.0)
    val[0, :] = 0.0
    f = fixed.ravel(); u = ~f
    rhs = -K[u][:, f] @ val.ravel()[f]
    phi = val.ravel().copy()
    phi[u] = spla.spsolve(K[u][:, u].tocsc(), rhs)
    phi = phi.reshape(NY, NX)
    e = (eh * np.diff(phi, axis=1) ** 2).sum() + (ev * np.diff(phi, axis=0) ** 2).sum()
    return phi, e


def build(kind, w, s, dx, diff):
    """Return (eps grid, air grid, fixed mask, fixed values, V2 factor).
    kind: 'L1' outer microstrip over L2, 'L3' stripline L2 / L4."""
    if kind == "L1":
        h, er = PP_1080
        t = CU_OUT
        top = h + t + 8 * h           # open top, Neumann far above
        layers = [(0.0, h, er)]
        mask = True
    else:
        t = CU_IN
        h_lo, er_lo = PP_7628           # trace bottom 0.2028 above L4
        h_hi, er_hi = CORE              # trace top touches the core, L2 0.55 above
        top = h_lo + t + h_hi
        # the prepreg flows round the trace (Er 4.4 up to trace top), core above
        layers = [(0.0, h_lo + t, er_lo), (h_lo + t, top, er_hi)]
        mask = False
    ybase = layers[0][1] if kind == "L1" else h_lo
    # the grid pitch divides the trace's height over its reference plane
    # exactly, so the dielectric height (what Z is most sensitive to) is not
    # quantised; widths and gaps snap to the nearest node (error < dx/2 a side)
    dx = ybase / max(1, round(ybase / dx))
    span = (2 * w + s if diff else w)
    width = span + 2 * (3 * top if kind == "L3" else max(8 * h, 0.6))
    nx = 2 * int(round(width / dx / 2)); ny = int(round(top / dx))
    width = nx * dx
    yc = (np.arange(ny) + 0.5) * dx
    xc = (np.arange(nx) + 0.5) * dx - width / 2
    eps = np.ones((ny, nx))
    for y0, y1, er_ in layers:
        eps[(yc >= y0) & (yc < y1), :] = er_
    if diff:
        traces = [(-s / 2 - w, -s / 2, +1.0), (s / 2, s / 2 + w, -1.0)]
    else:
        traces = [(-w / 2, w / 2, 1.0)]
    if mask:
        m = (yc >= ybase) & (yc < ybase + MASK_ON_LAM)
        eps[m, :] = MASK_ER
        for x0, x1, _ in traces:
            xm = (xc >= x0 - MASK_ON_CU) & (xc < x1 + MASK_ON_CU)
            ym = (yc >= ybase) & (yc < ybase + t + MASK_ON_CU)
            eps[np.ix_(ym, xm)] = MASK_ER
    air = np.ones_like(eps)
    xn = np.arange(nx + 1) * dx - width / 2
    yn = np.arange(ny + 1) * dx
    fm = np.zeros((ny + 1, nx + 1), bool); fv = np.zeros_like(fm, float)
    j0 = int(round(ybase / dx)); j1 = max(j0 + 1, int(round((ybase + t) / dx)))
    for x0, x1, v in traces:
        i0 = int(round((x0 + width / 2) / dx)); i1 = int(round((x1 + width / 2) / dx))
        fm[j0:j1 + 1, i0:i1 + 1] = True; fv[j0:j1 + 1, i0:i1 + 1] = v
    if kind == "L3":
        fm[-1, :] = True; fv[-1, :] = 0.0   # L2 plane
    return eps, air, fm, fv


def z(kind, w, s=0.0, diff=False, dx=None):
    if dx is None:
        # ~2.4 um on L1 (h/32), ~5 um on L3 (h/40); --check halves them
        dx = 0.0025 if kind == "L1" else 0.005
    eps, air, fm, fv = build(kind, w, s, dx, diff)
    _, e = solve(eps, fm, fv)
    _, e0 = solve(air, fm, fv)
    # energy sums are proportional to C (same factor both cases)
    zc = 1.0 / (C0 * EPS0 * np.sqrt(e * e0))
    if diff:
        # +-1 V: sum = 2 * Codd/eps0 ... Codd = e/2 per line; Zodd = 1/(c sqrt(Codd Codd0))
        zodd = 2.0 / (C0 * EPS0 * np.sqrt(e * e0))
        return 2 * zodd, e / e0
    return zc, e / e0


def width_for(kind, target, s=0.0, diff=False, dx=None):
    """Secant search on log(Z) vs log(w) (near-linear), to 0.001 mm."""
    w0, w1 = 0.10, 0.20
    z0 = z(kind, w0, s, diff, dx)[0]
    z1 = z(kind, w1, s, diff, dx)[0]
    for _ in range(8):
        if z1 == z0 or w1 == w0:
            break
        slope = (np.log(z1) - np.log(z0)) / (np.log(w1) - np.log(w0))
        w2 = float(np.exp(np.log(w1) + (np.log(target) - np.log(z1)) / slope))
        w2 = min(max(w2, 0.03), 1.0)
        w0, z0 = w1, z1
        w1, z1 = w2, z(kind, w2, s, diff, dx)[0]
        if abs(w1 - w0) < 0.002:
            break
    # The grid quantises the width, so finish on the 5 um drawing grid:
    # the candidate whose solved Z is nearest the target.
    best = None
    base = round(w1 / 0.005) * 0.005
    for w in (base - 0.005, base, base + 0.005):
        w = round(w, 3)
        zz, ee = z(kind, w, s, diff, dx)
        if best is None or abs(zz - target) < abs(best[1] - target):
            best = (w, zz, ee)
    return best


# (class, layer, target, diff, gap)
CASES = [
    ("PCIE_85", "L1", 85.0, True, 0.15),
    ("PCIE_85", "L3", 85.0, True, 0.15),
    ("USB_90", "L1", 90.0, True, 0.15),
    ("USB_90", "L3", 90.0, True, 0.15),
    ("DIFF_100", "L1", 100.0, True, 0.15),
    ("DIFF_100", "L3", 100.0, True, 0.20),
    ("SE_50", "L1", 50.0, False, 0.0),
    ("SE_50", "L3", 50.0, False, 0.0),
]


def selfcheck():
    """Against closed forms the solver should reproduce."""
    # Wide parallel plate check: L3 stripline geometry, very wide trace;
    # C per mm ~ eps*w/h both sides. Rough check only.
    w = 3.0
    eps, air, fm, fv = build("L3", w, 0, 0.01, False)
    _, e = solve(eps, fm, fv)
    pp = 4.4 * w / PP_7628[0] + 4.6 * w / CORE[0]
    print(f"self-check: wide L3 trace C/eps0 = {e:.2f} vs parallel-plate {pp:.2f} "
          f"(+fringe, expect a few % over)")
    for kind, dx in (("L1", 0.0025), ("L3", 0.005)):
        for w in (0.12, 0.15):
            za = z(kind, w, dx=dx)[0]
            zb = z(kind, w, dx=dx / 2)[0]
            print(f"grid: {kind} w {w} SE  dx {1e3 * dx:.2f} um {za:.2f}  "
                  f"dx {1e3 * dx / 2:.2f} um {zb:.2f} ohm ({100 * (za - zb) / zb:+.2f} %)",
                  flush=True)


def main():
    quick = "--quick" in sys.argv
    if "--check" in sys.argv:
        selfcheck()
        return
    out = []
    for cls, layer, target, diff, gap in CASES:
        dx = (CU_OUT / 3.5 if layer == "L1" else CU_IN / 2) if quick else None
        w, zz, ee = width_for(layer, target, gap, diff, dx=dx)
        out.append(dict(cls=cls, layer=layer, target_ohm=target, diff=diff,
                        width_mm=w, gap_mm=gap if diff else None,
                        z_ohm=round(float(zz), 1), er_eff=round(float(ee), 2)))
        print(f"{cls:9s} {layer}  target {target:5.1f}  w {w:.3f} mm"
              + (f"  gap {gap:.3f} mm" if diff else "              ")
              + f"  -> {zz:5.1f} ohm  Er_eff {ee:.2f}", flush=True)
    Path(__file__).with_name("impedance.json").write_text(json.dumps(out, indent=1) + "\n")


if __name__ == "__main__":
    main()
