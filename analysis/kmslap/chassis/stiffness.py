"""Torsional stiffness of the frame with a small 3D beam FE solver (numpy/scipy; CalculiX
isn't needed for a frame of ~100 Euler-Bernoulli beams, and this one runs in the tests).

Every member is a 2-node, 12-DOF beam (axial, two bendings, St Venant torsion), rigidly
joined at the nodes (welded spaceframe). The torsion case is the usual one: the rear
suspension pickups held (translations), equal and opposite vertical forces at the left and
right front pickups making a torque about x; the stiffness is the torque over the
relative twist of the front pickups, N m/deg. The pickups are the hardpoints the frame
attached (Frame.attachments) or, without hardpoints, the fs/fh and rs/rb rail nodes.
"""
from __future__ import annotations

import math

import numpy as np
from scipy.sparse import lil_matrix
from scipy.sparse.linalg import spsolve

from kmslap.chassis.frame import E_STEEL, G_STEEL, Frame

E = {"steel": E_STEEL, "aluminum": 69e3}
G = {"steel": G_STEEL, "aluminum": 26e3}


def beam_k(L, A, Iy, Iz, J, e, g) -> np.ndarray:
    """Local 12x12 stiffness, DOF order (u, v, w, rx, ry, rz) at node a then b."""
    k = np.zeros((12, 12))
    ea, gj = e * A / L, g * J / L
    k[0, 0] = k[6, 6] = ea
    k[0, 6] = k[6, 0] = -ea
    k[3, 3] = k[9, 9] = gj
    k[3, 9] = k[9, 3] = -gj
    for (v, r, I, s) in ((1, 5, Iz, 1), (2, 4, Iy, -1)):
        c1, c2, c3, c4 = 12 * e * I / L ** 3, 6 * e * I / L ** 2, 4 * e * I / L, 2 * e * I / L
        idx = [v, r, v + 6, r + 6]
        m = np.array([[c1, s * c2, -c1, s * c2],
                      [s * c2, c3, -s * c2, c4],
                      [-c1, -s * c2, c1, -s * c2],
                      [s * c2, c4, -s * c2, c3]])
        for i in range(4):
            for j in range(4):
                k[idx[i], idx[j]] = m[i, j]
    return k


def _rotation(a, b) -> np.ndarray:
    ex = (b - a) / np.linalg.norm(b - a)
    ref = np.array([0, 0, 1.0]) if abs(ex[2]) < 0.95 else np.array([0, 1.0, 0])
    ey = np.cross(ref, ex)
    ey /= np.linalg.norm(ey)
    ez = np.cross(ex, ey)
    R = np.vstack([ex, ey, ez])
    T = np.zeros((12, 12))
    for i in range(4):
        T[3 * i:3 * i + 3, 3 * i:3 * i + 3] = R
    return T


def assemble(f: Frame):
    names = list(f.nodes)
    idx = {n: i for i, n in enumerate(names)}
    K = lil_matrix((6 * len(names), 6 * len(names)))
    for m in f.members:
        a, b = f.p(m.a), f.p(m.b)
        L = float(np.linalg.norm(b - a))
        t = m.tube
        kl = beam_k(L, t.area, t.inertia, t.inertia, t.torsion, E[t.material], G[t.material])
        T = _rotation(a, b)
        kg = T.T @ kl @ T
        dofs = [6 * idx[m.a] + i for i in range(6)] + [6 * idx[m.b] + i for i in range(6)]
        for i, di in enumerate(dofs):
            for j, dj in enumerate(dofs):
                K[di, dj] += kg[i, j]
    return K.tocsr(), idx


def solve(f: Frame, loads: dict, fixed: list[str], clamp: bool = False) -> dict:
    """Displacements {node: (u, v, w, rx, ry, rz)} for nodal loads {node: (Fx..Mz)} (N, N mm)
    with the `fixed` nodes' translations held (and rotations, `clamp`)."""
    K, idx = assemble(f)
    n = K.shape[0]
    F = np.zeros(n)
    for node, v in loads.items():
        F[6 * idx[node]:6 * idx[node] + len(v)] += v
    held = sorted({6 * idx[nd] + i for nd in fixed for i in range(6 if clamp else 3)})
    free = np.setdiff1d(np.arange(n), held)
    used = np.unique(K.nonzero()[0])
    free = np.intersect1d(free, used)
    U = np.zeros(n)
    U[free] = spsolve(K[free][:, free].tocsc(), F[free])
    return {nd: U[6 * i:6 * i + 6] for nd, i in idx.items()}


def pickups(f: Frame, axle: str) -> dict[str, list[str]]:
    """Frame nodes carrying one axle's suspension, per side."""
    out = {}
    for side in "LR":
        nodes = [node for k, (node, _, _) in f.attachments.items()
                 if node and k.startswith(axle) and k.endswith(f"_{side}")
                 and any(w in k for w in ("lca_", "uca_"))]
        if not nodes:
            st = ("fs", "fh") if axle == "front" else ("rs", "rb")
            nodes = [f"{s}_{h}_{side}" for s in st for h in ("bot", "top" if s in ("fs", "rs", "rb") else "sis")]
        out[side] = sorted(set(nodes))
    return out


def torsion(f: Frame, torque_nm: float = 1000.0) -> dict:
    """Torsional stiffness between the axles, N m/deg."""
    rear = pickups(f, "rear")
    front = pickups(f, "front")
    loads = {}
    yl = np.mean([f.p(n)[1] for n in front["L"]])
    yr = np.mean([f.p(n)[1] for n in front["R"]])
    fz = torque_nm * 1e3 / (yl - yr)            # N, a couple: +fz left, -fz right
    for side, sgn in (("L", 1), ("R", -1)):
        for n in front[side]:
            loads[n] = np.array([0, 0, sgn * fz / len(front[side])])
    U = solve(f, loads, rear["L"] + rear["R"])
    wl = np.mean([U[n][2] for n in front["L"]])
    wr = np.mean([U[n][2] for n in front["R"]])
    twist = math.degrees(math.atan2(wl - wr, yl - yr))
    torque = sum(v[2] * f.p(n)[1] for n, v in loads.items()) / 1e3
    return {"stiffness_nm_per_deg": torque / twist, "twist_deg": twist, "torque_nm": torque,
            "front_nodes": front, "rear_nodes": rear, "max_disp_mm": max(np.linalg.norm(u[:3]) for u in U.values())}
