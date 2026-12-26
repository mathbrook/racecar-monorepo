"""The 95th-percentile male driver: the FSAE 2D template (F.5.6.5) placed per F.5.6.6, and a
rough 3D body around it for packaging and mass.

Template (F.5.6.5): a 200 mm circle for the hips, a 200 mm circle for the shoulders with
centres 490 mm apart, a 300 mm circle for the head with helmet, its centre 280 mm from the
shoulder centre. It is two dimensional; the angles of the torso and neck lines are the
design's (the template is placed on the seat, the seat back and within 25 mm of the head
restraint).

The 3D body (capsules: thighs, shins, feet, torso, upper arms, head) is an ESTIMATE from
the template's proportions, used only for clash checks and a mass/CG figure; it is not a
rules object. Segment masses are a 78 kg driver in kit split by the usual anthropometric
fractions (head ~8%, trunk ~50%, arms ~10%, thighs ~20%, shanks+feet ~12%).
"""
from __future__ import annotations

import math
from dataclasses import dataclass, field

import numpy as np

HIP_D, SHOULDER_D, HEAD_D = 200.0, 200.0, 300.0      # F.5.6.5
TORSO_LINE, NECK_LINE = 490.0, 280.0                  # F.5.6.5
HIP_TO_PEDAL_MIN = 915.0                              # F.5.6.6


@dataclass
class Template:
    """Side view (x forward, z up), mm."""
    hip: tuple
    shoulder: tuple
    head: tuple
    torso_angle: float                  # deg from vertical, hip -> shoulder (T.2.1.d/e)

    @property
    def helmet_top(self) -> float:
        return self.head[1] + HEAD_D / 2

    @property
    def helmet_bottom(self) -> float:
        return self.head[1] - HEAD_D / 2

    @property
    def helmet_back_x(self) -> float:
        return self.head[0] - HEAD_D / 2

    @property
    def shoulder_top(self) -> tuple:
        return self.shoulder[0], self.shoulder[1] + SHOULDER_D / 2

    @property
    def reclined(self) -> bool:
        return self.torso_angle > 30.0


def template(hip: tuple, torso_angle: float, neck_angle: float) -> Template:
    a, n = math.radians(torso_angle), math.radians(neck_angle)
    sh = (hip[0] - TORSO_LINE * math.sin(a), hip[1] + TORSO_LINE * math.cos(a))
    hd = (sh[0] - NECK_LINE * math.sin(n), sh[1] + NECK_LINE * math.cos(n))
    return Template(tuple(hip), sh, hd, torso_angle)


@dataclass
class Capsule:
    name: str
    a: np.ndarray
    b: np.ndarray
    r: float
    mass: float


@dataclass
class Body:
    template: Template
    parts: list[Capsule] = field(default_factory=list)
    knee: tuple = (0, 0)
    ankle: tuple = (0, 0)

    @property
    def mass(self) -> float:
        return sum(c.mass for c in self.parts)

    @property
    def cg(self) -> np.ndarray:
        return sum(c.mass * (c.a + c.b) / 2 for c in self.parts) / self.mass


def body(t: Template, pedal_x: float, floor_z: float, sw: tuple, mass: float = 78.0,
         thigh: float = 470.0, shank: float = 480.0, leg_y: float = 100.0) -> Body:
    """Capsules around the template. The ankle sits 90 mm behind the pedal face, 110 mm above
    the floor; the knee is the two-link solution with the knee up."""
    hx, hz = t.hip
    ax, az = pedal_x - 90.0, floor_z + 110.0
    dx, dz = ax - hx, az - hz
    d = math.hypot(dx, dz)
    d = min(d, thigh + shank - 1)
    # angle at the hip between the hip->ankle line and the thigh (law of cosines)
    c = (thigh ** 2 + d ** 2 - shank ** 2) / (2 * thigh * d)
    base = math.atan2(dz, dx)
    th = base + math.acos(max(-1, min(1, c)))       # knee up
    knee = (hx + thigh * math.cos(th), hz + thigh * math.sin(th))
    sx, sz = t.shoulder
    m = mass
    P = lambda x, y, z: np.array([x, y, z], float)  # noqa: E731
    parts = [
        Capsule("torso", P(hx, 0, hz), P(sx, 0, sz), 110.0, 0.50 * m),
        Capsule("head", P(*_xz(t.head, 0)), P(*_xz(t.head, 0)), HEAD_D / 2, 0.08 * m),
    ]
    for s, side in ((1, "L"), (-1, "R")):
        parts += [
            Capsule(f"thigh_{side}", P(hx, s * leg_y, hz), P(knee[0], s * leg_y, knee[1]), 75.0, 0.10 * m),
            Capsule(f"shin_{side}", P(knee[0], s * leg_y, knee[1]), P(ax, s * leg_y * 0.8, az), 55.0, 0.045 * m),
            Capsule(f"foot_{side}", P(ax, s * leg_y * 0.8, az - 40), P(pedal_x + 50, s * leg_y * 0.8, az + 130),
                    45.0, 0.015 * m),
            Capsule(f"arm_{side}", P(sx, s * 200, sz), P(sw[0] - 40, s * 120, sw[1]), 45.0, 0.05 * m),
        ]
    return Body(t, parts, knee, (ax, az))


def _xz(p, y):
    return p[0], y, p[1]
