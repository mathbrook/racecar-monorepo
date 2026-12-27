"""Accumulator layout generator: cell + (series, parallel, Modules) -> Modules, their boxes,
the container, an itemized mass with CG and inertia, the pack's electrical figures, and
the rules check (rules.check) of the result.

Frame: x along the container's length (the car's longitudinal axis when the pack sits
lengthwise), y across, z up; origin at the container's outer min corner, so the whole
envelope is in [0, L] x [0, W] x [0, H]. SI units (m, kg, V, A, ohm, J).

Modules (EV.1.2) are near-equal series splits of the pack, each in its own compartment
of internal walls (F.10.2.3). Compartments sit in a `rows` x `cols` grid per layer, one or
two layers; the IR / fuse / precharge / MSD bay is a separate compartment at the x = 0
end (EV.5.4.4). Structure masses are estimates from the geometry (ALLOW below); the
cells' masses are the datasheets'.
"""
from __future__ import annotations

import math
from dataclasses import dataclass, field

from kmslap.accumulator import rules
from kmslap.accumulator.cells import Cell
from kmslap.accumulator.design import DENSITY, Container, Design, Electrical, Module

# Allowances and densities. All ESTIMATES unless noted; change them per design.
ALLOW = dict(
    gap_pouch=1.0e-3,          # between pouch faces (compression pad / cooling)
    gap_cyl=1.5e-3,            # between 21700s (holder ribs)
    pouch_end_plate=6e-3,      # aluminum end plates at each end of a pouch stack
    pouch_side=5e-3,           # frame each side (y)
    pouch_frame_kg=0.012,      # per-cell plastic frame / compression pad
    cyl_holder=5e-3,           # holder plate thickness, top and bottom
    holder_density=1200.0,     # PC/ABS-ish (V-0 grade)
    top_space=20e-3,           # busbars, sense wires, BMS board above the cells
    bottom_pad=3e-3,           # insulation / thermal pad under the cells
    clearance=2e-3,            # module to compartment wall, each side
    liner=0.5e-3,              # aramid (Nomex-type) liner on each compartment, EV.5.2.3
    liner_density=900.0,
    busbar_j=5e6,              # A/m^2 (5 A/mm^2) copper current density at the design current
    busbar_t=1.5e-3,           # busbar plate thickness
    copper=8960.0,
    bms_board_kg=0.12,         # per Module
    bms_board_t=1.6e-3,
    inter_module_bus=0.15,     # m of busbar/cable per Module-to-Module link
    ir_bay_len=0.15,           # IR / fuse / precharge / MSD bay length (x)
    ir_bay_kg=1.6,             # 2 IRs, fuse, precharge/discharge, MSD, connectors
    fastener_frac=0.06,        # fasteners as a fraction of the structure mass
    tab=(0.04, 0.04, 0.006),   # mounting tab (x, y, z), aluminum
)


@dataclass
class Box:
    """An axis-aligned box: min corner and size, m."""
    name: str
    origin: tuple
    size: tuple
    kind: str = ""                       # cell | holder | busbar | wall | floor | lid | bms | ir | tab | module

    @property
    def center(self):
        return tuple(o + s / 2 for o, s in zip(self.origin, self.size))


@dataclass
class Item:
    name: str
    mass: float
    box: Box


@dataclass
class ModuleGeom:
    name: str
    series: int
    parallel: int
    origin: tuple                        # module outer min corner (inside its compartment)
    size: tuple                          # module outer size (cells + holders + top space)
    compartment: Box                     # inner volume inside its walls
    cell_origins: list                   # cell bounding-box min corners
    groups: list                         # per series group: list of cell indices
    mass: float = 0.0


@dataclass
class Layout:
    cell: Cell
    series: int
    parallel: int
    design: Design
    modules: list                        # ModuleGeom
    items: list                          # Item
    envelope: tuple                      # (L, W, H)
    boxes: list                          # walls, floor, lid, tabs, IR bay ... for export
    cg: tuple = (0, 0, 0)
    inertia: tuple = (0, 0, 0)           # Ixx, Iyy, Izz about the CG, kg m^2
    electrical: dict = field(default_factory=dict)
    results: list = field(default_factory=list)

    @property
    def mass(self) -> float:
        return sum(i.mass for i in self.items)

    def mass_by_kind(self) -> dict:
        out = {}
        for i in self.items:
            k = i.name.split(":")[0]
            out[k] = out.get(k, 0.0) + i.mass
        return out

    @property
    def legal(self) -> bool:
        return rules.legal(self.results)


def split(series: int, n: int) -> list[int]:
    """Near-equal series counts for n Modules (the first ones get the remainder)."""
    q, r = divmod(series, n)
    return [q + (1 if i < r else 0) for i in range(n)]


def design_current(cell: Cell, series: int, parallel: int, power_kw: float = rules.POWER_MAX_KW) -> float:
    """The current the pack is built for: the cells' continuous rating, or what 80 kW draws at
    nominal voltage, whichever is lower. Sizes the busbars and the main fuse."""
    return min(parallel * cell.i_cont, power_kw * 1e3 / (series * cell.v_nom))


# ---- a Module: cells, holders, busbars, BMS board -----------------------------------

def _module_cells(cell: Cell, s: int, p: int, lanes: int | None):
    """Cell positions (relative to the cell block's min corner), the series groups and the
    block size. Pouch: one stack along x. Cylindrical: series groups of p cells in rows
    along y, groups stepping along x, folded into `lanes` side by side."""
    cx, cy, cz = cell.footprint
    origins, groups = [], []
    if cell.form == "pouch":
        pitch = cx + ALLOW["gap_pouch"]
        for g in range(s):
            groups.append(list(range(len(origins), len(origins) + p)))
            for k in range(p):
                origins.append(((g * p + k) * pitch, 0.0, 0.0))
        return origins, groups, (s * p * pitch - ALLOW["gap_pouch"], cy, cz), 1
    pitch = cx + ALLOW["gap_cyl"]
    if lanes is None:   # the most square footprint
        lanes = min(range(1, s + 1), key=lambda n: abs(math.log((math.ceil(s / n) * pitch) / (n * p * pitch))))
    per_lane = math.ceil(s / lanes)
    for g in range(s):
        lane, k = divmod(g, per_lane)
        x = (k if lane % 2 == 0 else per_lane - 1 - k) * pitch       # serpentine
        groups.append(list(range(len(origins), len(origins) + p)))
        for j in range(p):
            origins.append((x, (lane * p + j) * pitch, 0.0))
    return origins, groups, (per_lane * pitch - ALLOW["gap_cyl"], lanes * p * pitch - ALLOW["gap_cyl"], cz), lanes


def _module_items(cell: Cell, name: str, s: int, p: int, origin, block, origins, i_design):
    """The Module's parts (EV.1.2: cells and the structure that holds them) as mass items."""
    a = ALLOW
    ox, oy, oz = origin
    items = []
    if cell.form == "pouch":
        cx0, cy0, cz0 = ox + a["pouch_end_plate"], oy + a["pouch_side"], oz + a["bottom_pad"]
    else:
        # busbars under the cells too (series links alternate top and bottom)
        cx0, cy0, cz0 = ox, oy, oz + a["bottom_pad"] + a["busbar_t"]
    fx, fy, fz = cell.footprint
    for k, (x, y, z) in enumerate(origins):
        b = Box(f"{name}/cell{k}", (cx0 + x, cy0 + y, cz0 + z), (fx, fy, fz), "cell")
        items.append(Item(f"cells:{name}/{k}", cell.mass, b))
    bx, by, bz = block
    if cell.form == "pouch":
        size_x = bx + 2 * a["pouch_end_plate"]
        size_y = by + 2 * a["pouch_side"]
        for end, x in (("a", ox), ("b", ox + a["pouch_end_plate"] + bx)):
            b = Box(f"{name}/endplate_{end}", (x, oy, cz0), (a["pouch_end_plate"], size_y, bz * 0.8), "holder")
            items.append(Item(f"holders:{name}/endplate_{end}", _vol(b) * DENSITY["aluminum"] * 0.5, b))  # pocketed
        frames = len(origins) * a["pouch_frame_kg"]
        items.append(Item(f"holders:{name}/frames", frames, Box(f"{name}/frames", (cx0, cy0, cz0), block, "holder")))
        top_z = cz0 + bz
    else:
        size_x, size_y = bx, by
        hole_frac = len(origins) * math.pi * (fx / 2) ** 2 / (bx * by)
        # holder plates over the cells' ends (the cells pass through their holes)
        for end, z in (("bottom", cz0), ("top", cz0 + bz - a["cyl_holder"])):
            b = Box(f"{name}/holder_{end}", (ox, oy, z), (bx, by, a["cyl_holder"]), "holder")
            items.append(Item(f"holders:{name}/{end}", _vol(b) * a["holder_density"] * (1 - hole_frac), b))
        top_z = cz0 + bz
    # busbars: one plate per series link (and the two Module terminals) over the cells it
    # joins, sized for the design current
    area = i_design / a["busbar_j"]
    t = a["busbar_t"]
    for g in range(s + 1):
        joined = [k for gg in (g - 1, g) if 0 <= gg < s for k in range(gg * p, (gg + 1) * p)]
        xs = [cx0 + origins[k][0] for k in joined]
        ys = [cy0 + origins[k][1] for k in joined]
        if cell.form == "pouch":    # across the tabs on top
            x0, x1 = min(xs), max(xs) + fx
            b = Box(f"{name}/busbar{g}", (x0, cy0 + fy * 0.15, top_z), (x1 - x0, fy * 0.7, t), "busbar")
            length = x1 - x0 + 0.02
        else:                       # over the cell ends, alternating top and bottom
            x0, x1, y0, y1 = min(xs), max(xs) + fx, min(ys), max(ys) + fy
            z = top_z if g % 2 == 0 else cz0 - t
            b = Box(f"{name}/busbar{g}", (x0 + 0.002, y0 + 0.002, z), (x1 - x0 - 0.004, y1 - y0 - 0.004, t), "busbar")
            length = max(x1 - x0, y1 - y0)
        items.append(Item(f"busbars:{name}/{g}", area * length * a["copper"], b))
    bms = Box(f"{name}/bms", (ox + size_x * 0.1, oy + size_y * 0.25, top_z + 8e-3),
              (size_x * 0.8, size_y * 0.5, a["bms_board_t"]), "bms")
    items.append(Item(f"bms:{name}", a["bms_board_kg"], bms))
    size = (size_x, size_y, top_z - oz + a["top_space"] * 0.5)
    return items, size


def _vol(b: Box) -> float:
    return b.size[0] * b.size[1] * b.size[2]


def _plate(name, origin, size, material, kind) -> Item:
    b = Box(name, origin, size, kind)
    return Item(f"{kind}s:{name}" if kind != "floor" else f"floor:{name}", _vol(b) * DENSITY[material], b)


# ---- the whole pack ---------------------------------------------------------------

def module_footprint(cell: Cell, s: int, p: int, lanes=None):
    """(x, y, z) outer size of a Module of s x p cells, for packing compartments."""
    origins, _, block, lanes = _module_cells(cell, s, p, lanes)
    _, size = _module_items(cell, "m", s, p, (0, 0, 0), block, origins, 1.0)
    return size


def min_modules(cell: Cell, series: int, parallel: int) -> int:
    """The fewest Modules that meet EV.5.1.1 (120 V, 6 MJ, 12 kg) and F.10.2.3 (12 kg)."""
    i_d = design_current(cell, series, parallel)
    for n in range(max(1, math.ceil(series * cell.v_max / rules.MODULE_V_MAX)), series + 1):
        s = max(split(series, n))
        e = s * cell.v_max * parallel * cell.capacity_ah * 3600
        if s * cell.v_max > rules.MODULE_V_MAX or e > rules.MODULE_E_MAX:
            continue
        origins, _, block, _ = _module_cells(cell, s, parallel, None)
        items, _ = _module_items(cell, "m", s, parallel, (0, 0, 0), block, origins, i_d)
        liner = 0.3  # kg, a generous bound for the compartment liner
        if sum(i.mass for i in items) + liner <= rules.COMPARTMENT_MASS_MAX:
            return n
    return series


def generate(cell: Cell, series: int, parallel: int, modules: int | None = None, rows: int = 2, layers: int = 1,
             container: Container | None = None, lanes: int | None = None, temp_fraction: float = 0.25,
             power_limit_kw: float = rules.POWER_MAX_KW) -> Layout:
    """Lay out a pack and check it. `modules` None = the fewest that meet the Module limits.
    `rows`: compartments across y per layer; `layers`: 1 or 2 (stacked compartments)."""
    a = ALLOW
    c = container or Container(layers=layers)
    c.layers = layers
    n = modules or min_modules(cell, series, parallel)
    sizes = split(series, n)
    i_d = design_current(cell, series, parallel, power_limit_kw)
    per_layer = math.ceil(n / layers)
    rows = max(1, min(rows, per_layer))
    cols = math.ceil(per_layer / rows)
    t_in, t_out = c.internal_wall_mm / 1e3, c.wall_mm / 1e3
    t_floor, t_lid = c.floor_mm / 1e3, c.lid_mm / 1e3

    # compartment inner size: the biggest Module plus clearance and liner
    if lanes is None:   # one cell arrangement for every Module: the biggest one's
        lanes = _module_cells(cell, max(sizes), parallel, None)[3]
    fp = [module_footprint(cell, s, parallel, lanes) for s in set(sizes)]
    mx, my, mz = (max(f[i] for f in fp) for i in range(3))
    pad = 2 * (a["clearance"] + a["liner"])
    ix, iy, iz = mx + pad, my + pad, mz + pad

    L = 2 * t_out + a["ir_bay_len"] + cols * (ix + t_in)
    W = 2 * t_out + rows * iy + (rows - 1) * t_in
    H = t_floor + layers * iz + (layers - 1) * t_floor + t_lid

    items, geoms, dmods = [], [], []
    # modules
    for k, s in enumerate(sizes):
        layer, idx = divmod(k, per_layer)
        col, row = divmod(idx, rows)
        cx = t_out + a["ir_bay_len"] + t_in + col * (ix + t_in)
        cy = t_out + row * (iy + t_in)
        cz = t_floor + layer * (iz + t_floor)
        comp = Box(f"M{k + 1}/compartment", (cx, cy, cz), (ix, iy, iz), "module")
        origins, groups, block, _ = _module_cells(cell, s, parallel, lanes)
        mo = (cx + a["clearance"] + a["liner"], cy + a["clearance"] + a["liner"], cz + a["liner"])
        mitems, msize = _module_items(cell, f"M{k + 1}", s, parallel, mo, block, origins, i_d)
        # liner on the compartment's six faces
        liner_area = 2 * (ix * iy + ix * iz + iy * iz)
        liner = Item(f"liners:M{k + 1}", liner_area * a["liner"] * a["liner_density"], comp)
        mmass = sum(i.mass for i in mitems)
        items += mitems + [liner]
        geoms.append(ModuleGeom(f"M{k + 1}", s, parallel, mo, msize, comp, origins, groups, mmass))
        n_cells = s * parallel
        dmods.append(Module(f"M{k + 1}", s, parallel, mass=mmass, compartment_mass=mmass + liner.mass,
                            v_max=s * cell.v_max, energy_j=s * cell.v_max * parallel * cell.capacity_ah * 3600,
                            cells_temp_monitored=math.ceil(temp_fraction * n_cells), voltage_taps=s, layer=layer))

    # container: floor, intermediate floors, lid, external walls, internal walls, IR bay wall
    items.append(_plate("floor", (0, 0, 0), (L, W, t_floor), c.floor_material, "floor"))
    for layer in range(1, layers):
        z = t_floor + layer * iz + (layer - 1) * t_floor
        items.append(_plate(f"layer{layer}_floor", (t_out, t_out, z), (L - 2 * t_out, W - 2 * t_out, t_floor),
                            c.floor_material, "floor"))
    items.append(_plate("lid", (0, 0, H - t_lid), (L, W, t_lid), c.lid_material, "lid"))
    hz = H - t_floor - t_lid
    for nm, o, sz in (("wall_x0", (0, 0, t_floor), (t_out, W, hz)), ("wall_x1", (L - t_out, 0, t_floor), (t_out, W, hz)),
                      ("wall_y0", (t_out, 0, t_floor), (L - 2 * t_out, t_out, hz)),
                      ("wall_y1", (t_out, W - t_out, t_floor), (L - 2 * t_out, t_out, hz))):
        items.append(_plate(nm, o, sz, c.wall_material, "wall"))
    x0 = t_out + a["ir_bay_len"]
    items.append(_plate("ir_bay_wall", (x0, t_out, t_floor), (t_in, W - 2 * t_out, hz), c.internal_wall_material, "wall"))
    for col in range(1, cols):
        x = x0 + t_in + col * (ix + t_in) - t_in
        items.append(_plate(f"iwall_x{col}", (x, t_out, t_floor), (t_in, W - 2 * t_out, hz), c.internal_wall_material, "wall"))
    for row in range(1, rows):
        y = t_out + row * (iy + t_in) - t_in
        items.append(_plate(f"iwall_y{row}", (x0 + t_in, y, t_floor), (L - x0 - t_in - t_out, t_in, hz),
                            c.internal_wall_material, "wall"))
    ir = Box("ir_bay", (t_out, t_out, t_floor), (a["ir_bay_len"], W - 2 * t_out, min(hz, 0.12)), "ir")
    items.append(Item("ir_bay:contents", a["ir_bay_kg"], ir))
    # inter-module and pack busbars
    area = i_d / a["busbar_j"]
    bus = area * a["inter_module_bus"] * a["copper"]
    bw = max(area / a["busbar_t"], 0.015)
    for k, g in enumerate(geoms):     # one link per Module, out through its +x wall (the last one to the IR bay)
        (ox, oy, oz), (sx, sy, sz) = g.compartment.origin, g.compartment.size
        b = Box(f"link_{g.name}", (ox + sx - 0.02, oy + sy / 2 - bw / 2, oz + sz - 0.012), (0.04 + t_in, bw, a["busbar_t"]),
                "busbar")
        items.append(Item(f"busbars:link_{g.name}", bus, b))
    # mounting tabs: eight, at the corners, top and bottom (F.10.5.6)
    tx, ty, tz = a["tab"]
    for i, (x, y) in enumerate(((-tx, 0), (L, 0), (-tx, W - ty), (L, W - ty))):
        for j, z in enumerate((0, H - tz)):
            b = Box(f"tab{i}{j}", (x, y, z), (tx, ty, tz), "tab")
            items.append(Item(f"tabs:{i}{j}", _vol(b) * DENSITY["aluminum"], b))
    structure = sum(i.mass for i in items if i.name.split(":")[0] in ("floor", "lids", "walls", "tabs"))
    items.append(Item("fasteners", a["fastener_frac"] * structure, Box("fasteners", (0, 0, 0), (L, W, H), "")))

    # mass properties
    m = sum(i.mass for i in items)
    cg = tuple(sum(i.mass * i.box.center[k] for i in items) / m for k in range(3))
    inertia = []
    for k in range(3):
        u, v = [j for j in range(3) if j != k]
        inertia.append(sum(i.mass * ((i.box.size[u] ** 2 + i.box.size[v] ** 2) / 12
                                     + (i.box.center[u] - cg[u]) ** 2 + (i.box.center[v] - cg[v]) ** 2) for i in items))

    # electrical
    r = series * cell.dcir / parallel
    v_nom = series * cell.v_nom
    i_c, i_p = parallel * cell.i_cont, parallel * cell.i_peak

    def power(i):
        return (v_nom * i - i * i * r) / 1e3
    elec = dict(v_max=series * cell.v_max, v_nom=v_nom, v_min=series * cell.v_min,
                capacity_ah=parallel * cell.capacity_ah,
                energy_kwh=series * parallel * cell.energy_wh / 1e3,
                resistance=r, i_cont=i_c, i_peak=i_p, p_cont_kw=power(i_c), p_peak_kw=power(i_p),
                i_short=series * cell.v_max / r, i_design=i_d, i_80kw=rules.POWER_MAX_KW * 1e3 / v_nom)

    e = Electrical(power_limit_kw=power_limit_kw, fuse_rating_a=math.floor(i_d), fuse_count=1,
                   protected_rating_a=i_c, pack_conductor_ampacity_a=i_d, ir_count=2,
                   ir_fuse_separated=True,
                   parallel_protection=None if parallel == 1 else "fusible_link",
                   # EV.7.6.5: the series fuse <= 1/3 of the links' sum, so each link is rated
                   # at least 3 x fuse / p (reported as a requirement on the link design)
                   link_rating_a=None if parallel == 1 else math.ceil(3 * math.floor(i_d) / parallel))
    elec["link_min_a"] = e.link_rating_a
    c.walls_surround_each_module = True
    c.internal_walls_to_lid = True
    if layers > 1:
        c.layer_load_path = True      # each layer floor carried by the external walls (assumed, review in SES)
    if c.attachment_method is None:
        c.attachment_method, c.attachment_points = "corner", 8
    design = Design(cell, series, parallel, dmods, c, e, pack_mass=m, peak_power_kw=power(i_p))
    lay = Layout(cell, series, parallel, design, geoms, items, (L, W, H), [i.box for i in items],
                 cg, tuple(inertia), elec)
    lay.results = rules.check(design)
    return lay


def enumerate_layouts(cell: Cell, parallels=None, window: int = 4, rows: int = 2, layers: int = 1) -> list[Layout]:
    """Every (series, parallel) within `window` series cells of the 600 V limit, each with the
    fewest legal Modules; legal or not (filter on .legal)."""
    s_max = math.floor(rules.PACK_V_MAX / cell.v_max)
    if parallels is None:
        parallels = range(1, 4) if cell.form == "pouch" else range(1, 13)
    out = []
    for p in parallels:
        for s in range(s_max + 1, s_max - window - 1, -1):   # one over the limit, to show it fail
            out.append(generate(cell, s, p, rows=rows, layers=layers))
    return out


def describe(lay: Layout) -> str:
    """A text report: Modules, envelope, mass breakdown, CG/inertia, electrical, rules."""
    e, (L, W, H) = lay.electrical, lay.envelope
    sizes = sorted({m.series for m in lay.modules})
    lines = [
        f"{lay.cell.model} ({lay.cell.name}) {lay.series}s{lay.parallel}p, {len(lay.modules)} Modules of "
        f"{'/'.join(map(str, sizes))}s{lay.parallel}p",
        f"  pack: {e['v_max']:.1f} V max, {e['v_nom']:.1f} V nom, {e['v_min']:.1f} V min, {e['capacity_ah']:.1f} Ah, "
        f"{e['energy_kwh']:.2f} kWh, {e['resistance'] * 1e3:.0f} mOhm (cell DCIR)",
        f"  current: {e['i_cont']:.0f} A cont, {e['i_peak']:.0f} A peak; power at nominal: {e['p_cont_kw']:.0f} kW cont, "
        f"{e['p_peak_kw']:.0f} kW peak; 80 kW draws {e['i_80kw']:.0f} A; short circuit {e['i_short'] / 1e3:.1f} kA",
        f"  main fuse {lay.design.electrical.fuse_rating_a:.0f} A"
        + (f"; per-cell fusible links >= {e['link_min_a']} A each (EV.7.6.5)" if e.get("link_min_a") else ""),
        f"  envelope: {L * 1e3:.0f} x {W * 1e3:.0f} x {H * 1e3:.0f} mm (x y z)",
        f"  Module: {max(m.mass for m in lay.modules):.2f} kg max, "
        f"{max(m.v_max for m in lay.design.modules):.1f} V, {max(m.energy_j for m in lay.design.modules) / 1e6:.2f} MJ",
        "  mass: " + ", ".join(f"{k} {v:.2f}" for k, v in sorted(lay.mass_by_kind().items(), key=lambda kv: -kv[1]))
        + f" = {lay.mass:.2f} kg",
        f"  CG: ({lay.cg[0] * 1e3:.0f}, {lay.cg[1] * 1e3:.0f}, {lay.cg[2] * 1e3:.0f}) mm; inertia about CG "
        f"(xx, yy, zz): ({lay.inertia[0]:.2f}, {lay.inertia[1]:.2f}, {lay.inertia[2]:.2f}) kg m^2",
        f"  rules: {rules.summary(lay.results)}",
    ]
    lines += [f"    {r}" for r in lay.results]
    return "\n".join(lines)
