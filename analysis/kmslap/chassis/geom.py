"""Small geometry helpers for the chassis checks: 2D polygon / thick-segment overlap,
3D segment-to-box distance, convex hulls. Plain numpy (and scipy's ConvexHull).
"""
from __future__ import annotations

import numpy as np


def seg_point_dist(a, b, p) -> float:
    a, b, p = (np.asarray(v, float) for v in (a, b, p))
    ab = b - a
    t = 0.0 if not ab.any() else float(np.clip(np.dot(p - a, ab) / np.dot(ab, ab), 0, 1))
    return float(np.linalg.norm(a + t * ab - p))


def _cross2(u, v):
    return u[0] * v[1] - u[1] * v[0]


def segs_intersect_2d(a, b, c, d) -> bool:
    a, b, c, d = (np.asarray(v, float) for v in (a, b, c, d))
    d1, d2 = _cross2(b - a, c - a), _cross2(b - a, d - a)
    d3, d4 = _cross2(d - c, a - c), _cross2(d - c, b - c)
    return (d1 * d2 < 0) and (d3 * d4 < 0)


def seg_seg_dist_2d(a, b, c, d) -> float:
    if segs_intersect_2d(a, b, c, d):
        return 0.0
    return min(seg_point_dist(a, b, c), seg_point_dist(a, b, d), seg_point_dist(c, d, a), seg_point_dist(c, d, b))


def point_in_polygon(p, poly) -> bool:
    x, y = p
    inside = False
    n = len(poly)
    for i in range(n):
        x1, y1 = poly[i]
        x2, y2 = poly[(i + 1) % n]
        if (y1 > y) != (y2 > y) and x < x1 + (y - y1) * (x2 - x1) / (y2 - y1):
            inside = not inside
    return inside


def polygon_seg_dist(poly, a, b) -> float:
    """Distance from a solid polygon to a segment (0 if they touch or overlap)."""
    if point_in_polygon(a, poly) or point_in_polygon(b, poly):
        return 0.0
    n = len(poly)
    return min(seg_seg_dist_2d(poly[i], poly[(i + 1) % n], a, b) for i in range(n))


def seg_box_dist(a, b, lo, hi) -> float:
    """Distance from a 3D segment to an axis-aligned box [lo, hi] (convex along the
    segment, so a ternary search is exact to tolerance)."""
    a, b, lo, hi = (np.asarray(v, float) for v in (a, b, lo, hi))

    def f(t):
        p = a + t * (b - a)
        return float(np.linalg.norm(np.maximum(0, np.maximum(lo - p, p - hi))))
    l, r = 0.0, 1.0
    for _ in range(60):
        m1, m2 = l + (r - l) / 3, r - (r - l) / 3
        if f(m1) <= f(m2):
            r = m2
        else:
            l = m1
    return f((l + r) / 2)


def seg_seg_dist_3d(p1, q1, p2, q2) -> float:
    """Closest distance between two 3D segments."""
    p1, q1, p2, q2 = (np.asarray(v, float) for v in (p1, q1, p2, q2))
    d1, d2, r = q1 - p1, q2 - p2, p1 - p2
    a, e, f = d1 @ d1, d2 @ d2, d2 @ r
    if a < 1e-12 and e < 1e-12:
        return float(np.linalg.norm(r))
    if a < 1e-12:
        s, t = 0.0, np.clip(f / e, 0, 1)
    else:
        c = d1 @ r
        if e < 1e-12:
            t, s = 0.0, np.clip(-c / a, 0, 1)
        else:
            b = d1 @ d2
            den = a * e - b * b
            s = np.clip((b * f - c * e) / den, 0, 1) if den > 1e-12 else 0.0
            t = (b * s + f) / e
            if t < 0:
                t, s = 0.0, np.clip(-c / a, 0, 1)
            elif t > 1:
                t, s = 1.0, np.clip((b - c) / a, 0, 1)
    return float(np.linalg.norm(p1 + d1 * s - (p2 + d2 * t)))


def box_box_gap(lo1, hi1, lo2, hi2) -> float:
    """Separation of two boxes (negative: the overlap depth along the least axis)."""
    lo1, hi1, lo2, hi2 = (np.asarray(v, float) for v in (lo1, hi1, lo2, hi2))
    sep = np.maximum(lo2 - hi1, lo1 - hi2)
    if (sep > 0).any():
        return float(np.linalg.norm(np.maximum(sep, 0)))
    return float(sep.max())


def hull_contains(points, query, tol: float = 1e-6) -> np.ndarray:
    """Which query points lie in the convex hull of `points` (3D)."""
    from scipy.spatial import ConvexHull
    h = ConvexHull(np.asarray(points, float))
    q = np.atleast_2d(np.asarray(query, float))
    return np.all(q @ h.equations[:, :3].T + h.equations[:, 3] <= tol, axis=1)


def angle_deg(u, v) -> float:
    u, v = np.asarray(u, float), np.asarray(v, float)
    c = np.dot(u, v) / (np.linalg.norm(u) * np.linalg.norm(v))
    return float(np.degrees(np.arccos(np.clip(c, -1, 1))))


def line_point_dist_2d(p1, p2, c) -> float:
    """Signed distance of c from the line p1->p2 (positive on the left)."""
    p1, p2, c = (np.asarray(v, float) for v in (p1, p2, c))
    d = p2 - p1
    return float(_cross2(d, c - p1) / np.linalg.norm(d))


def _pt_seg_dist_v(p, a, b):
    """Distances from points p (n, 2) to segments a-b (n, 2), row by row."""
    ab = b - a
    den = np.einsum("ij,ij->i", ab, ab)
    t = np.where(den > 0, np.einsum("ij,ij->i", p - a, ab) / np.where(den > 0, den, 1), 0)
    t = np.clip(t, 0, 1)
    return np.linalg.norm(a + t[:, None] * ab - p, axis=1)


def convex_poly_sweep_dist(poly, a, b, offsets) -> np.ndarray:
    """Distance from a convex polygon translated by each of `offsets` (n, 2) to the fixed
    segment a-b; 0 where they overlap. Vectorised over the offsets."""
    P = np.asarray(poly, float)
    off = np.asarray(offsets, float)
    n = len(off)
    a = np.broadcast_to(np.asarray(a, float), (n, 2))
    b = np.broadcast_to(np.asarray(b, float), (n, 2))
    k = len(P)
    sgn = np.sign(_cross2(P[1] - P[0], P[2] - P[1]))
    best = np.full(n, np.inf)
    inside_a = np.ones(n, bool)
    inside_b = np.ones(n, bool)
    hit = np.zeros(n, bool)
    sd = b - a
    for i in range(k):
        e0, e1 = P[i] + off, P[(i + 1) % k] + off
        ed = e1 - e0
        ca = sgn * (ed[:, 0] * (a[:, 1] - e0[:, 1]) - ed[:, 1] * (a[:, 0] - e0[:, 0]))
        cb = sgn * (ed[:, 0] * (b[:, 1] - e0[:, 1]) - ed[:, 1] * (b[:, 0] - e0[:, 0]))
        inside_a &= ca >= 0
        inside_b &= cb >= 0
        d3 = sd[:, 0] * (e0[:, 1] - a[:, 1]) - sd[:, 1] * (e0[:, 0] - a[:, 0])
        d4 = sd[:, 0] * (e1[:, 1] - a[:, 1]) - sd[:, 1] * (e1[:, 0] - a[:, 0])
        hit |= (ca * cb < 0) & (d3 * d4 < 0)
        best = np.minimum.reduce([best, _pt_seg_dist_v(a, e0, e1), _pt_seg_dist_v(b, e0, e1),
                                  _pt_seg_dist_v(e0, a, b), _pt_seg_dist_v(e1, a, b)])
    return np.where(inside_a | inside_b | hit, 0.0, best)
