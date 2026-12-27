"""What an accumulator design is, as the rules checker sees it.

A `Design` is the cell, the series/parallel count, its Modules (EV.1.2: the electrically
and mechanically assembled cells plus the structure that holds them), the Tractive
Battery Container and the electrical choices. `layout.generate` fills the geometry and
the derived numbers; anything the layout can't know (a fuse's interrupt rating, whether
the lid has positive locking) stays None, and the rule reports "review: not specified"
until a design TOML (`apply_overrides`) says what it is.

SI units: m, kg, V, A, ohm, s. Thicknesses in mm, as the rules state them.
"""
from __future__ import annotations

import dataclasses
from dataclasses import dataclass, field
from typing import Optional

from kmslap.accumulator.cells import Cell

# kg/m^3. "composite" is a generic CF/GF laminate; F.10 treats it as an Equivalent
# alternate material, so the checker reports it for review instead of passing it.
DENSITY = {"steel": 7850.0, "aluminum": 2700.0, "composite": 1600.0}
METALS = ("steel", "aluminum")


@dataclass
class Hole:
    diameter_mm: float
    shape: str = "round"            # "round" | "slot" | other
    airflow: bool = True


@dataclass
class Module:
    name: str
    series: int
    parallel: int
    mass: float                                 # kg, EV.1.2 Module: cells + holders + busbars + BMS board
    compartment_mass: float                     # kg, everything inside its internal walls (F.10.2.3.c)
    v_max: float                                # V, static max (series x cell v_max)
    energy_j: float                             # J, EV.5.1.1: max stack voltage x nominal capacity
    cells_temp_monitored: int = 0               # cells whose temperature the BMS measures
    voltage_taps: int = 0                       # BMS cell-voltage measurements
    face_open_fraction: dict = field(default_factory=dict)   # module face -> hole area fraction
    rated_g: Optional[tuple[float, float, float]] = None     # module structure crush capability (x, y, z)
    attachment_rated_g: Optional[tuple[float, float, float]] = None
    attachment_positive_locking: Optional[bool] = None
    layer: int = 0


@dataclass
class Container:
    floor_material: str = "aluminum"
    floor_mm: float = 3.2
    wall_material: str = "aluminum"            # external walls
    wall_mm: float = 2.3
    internal_wall_material: str = "aluminum"
    internal_wall_mm: float = 2.3
    lid_material: str = "aluminum"
    lid_mm: float = 2.3
    nonflammable: Optional[bool] = None         # F.1.18 for non-metals (UL94-V0 / FAR25)
    properties_at_60c: Optional[bool] = None    # F.10.1.4 for non-metals
    layers: int = 1
    layer_load_path: Optional[bool] = None      # F.10.2.4: each layer to the chassis, not through another
    internal_walls_to_lid: Optional[bool] = None
    walls_surround_each_module: Optional[bool] = None
    joint: Optional[str] = None                 # "weld" | "fastener" | "bond"
    weld_ratio: Optional[float] = None          # weld length / gap, interrupted welds
    weld_length_mm: Optional[float] = None
    joint_equivalent: Optional[bool] = None     # fastener/bond shown Equivalent to the weld
    lid_positive_locking: Optional[bool] = None
    holes: list = field(default_factory=list)   # Hole
    closed: Optional[bool] = None               # EV.4.3.1.c
    vent: Optional[bool] = None                 # EV.4.3.3 vent or pressure relief
    attachment_method: Optional[str] = None     # "corner" | "load"
    attachment_points: Optional[int] = None
    attachment_rating_n: Optional[float] = None  # each point
    pole_insulation_rating_v: Optional[float] = None  # EV.5.2.2.a, conductive containers
    module_insulation: Optional[bool] = None    # EV.5.2.3 between and on top of Modules

    @property
    def conductive(self) -> bool:
        return any(m in METALS for m in (self.floor_material, self.wall_material, self.lid_material))


@dataclass
class Electrical:
    power_limit_kw: Optional[float] = None      # what the VCU/inverter limit is set to
    fuse_rating_a: Optional[float] = None       # main fuse, continuous
    fuse_voltage_v: Optional[float] = None      # DC rating
    fuse_interrupt_a: Optional[float] = None
    fuse_count: Optional[int] = None
    protected_rating_a: Optional[float] = None  # lowest continuous rating the main fuse protects
    pack_conductor_ampacity_a: Optional[float] = None
    parallel_protection: Optional[str] = None   # "fuse" | "fusible_link" | "cell_internal" | "none"
    link_rating_a: Optional[float] = None       # each fusible link
    link_rating_documented: Optional[bool] = None
    bms_detects_open_link: Optional[bool] = None
    ir_count: Optional[int] = None
    ir_normally_open: Optional[bool] = None
    ir_both_poles: Optional[bool] = None
    ir_fuse_separated: Optional[bool] = None    # EV.5.4.4 barrier around IRs and fuses
    maintenance_plugs: Optional[int] = None
    plugs_break_both_poles: Optional[bool] = None
    msd: Optional[bool] = None
    msd_height_m: Optional[float] = None
    precharge: Optional[bool] = None
    precharge_pct: Optional[float] = None
    precharge_feedback: Optional[bool] = None
    precharge_relay_mechanical: Optional[bool] = None
    ptc_used: Optional[bool] = None
    discharge: Optional[bool] = None
    discharge_rated_s: Optional[float] = None
    discharge_fused: Optional[bool] = None
    voltage_indicator: Optional[bool] = None
    voltage_indicator_hardwired: Optional[bool] = None
    tsmp: Optional[bool] = None
    tsmp_resistor_ohm: Optional[float] = None
    ts_glv_barrier: Optional[bool] = None       # EV.7.5.5.a insulating barrier
    ts_glv_spacing_mm: Optional[float] = None   # EV.7.5.5.b
    pcb_voltage_v: Optional[float] = None       # TS-GLV voltage across the BMS board (default: pack max)
    pcb_clearance_mm: Optional[float] = None
    pcb_creepage_mm: Optional[float] = None
    pcb_conformal: Optional[bool] = None
    bms_v_max: Optional[float] = None           # cell overvoltage trip
    bms_v_min: Optional[float] = None
    bms_v_accuracy: Optional[float] = None
    bms_t_max: Optional[float] = None           # degC
    bms_t_accuracy: Optional[float] = None
    sense_ocp: Optional[bool] = None            # EV.8.4.3 at the cell tab
    sense_ocp_rating_v: Optional[float] = None
    temp_at_negative_terminal: Optional[bool] = None
    bms_isolated_at_module_boundaries: Optional[bool] = None


@dataclass
class Design:
    cell: Cell
    series: int
    parallel: int
    modules: list                               # Module
    container: Container = field(default_factory=Container)
    electrical: Electrical = field(default_factory=Electrical)
    pack_mass: Optional[float] = None           # kg, the Tractive Battery Pack
    peak_power_kw: Optional[float] = None       # what the cells could deliver

    @property
    def v_max(self) -> float:
        return self.series * self.cell.v_max

    @property
    def n_cells(self) -> int:
        return self.series * self.parallel

    @property
    def resistance(self) -> float:
        return self.series * self.cell.dcir / self.parallel


def apply_overrides(design: Design, data: dict) -> Design:
    """Set fields from a design TOML's [container] / [electrical] / [modules] tables
    ([modules] applies to every Module). Unknown keys are an error."""
    for section, obj in (("container", design.container), ("electrical", design.electrical)):
        for k, v in data.get(section, {}).items():
            if not hasattr(obj, k):
                raise KeyError(f"[{section}] has no field {k!r}")
            if k == "holes":
                v = [Hole(**h) for h in v]
            setattr(obj, k, v)
    for k, v in data.get("modules", {}).items():
        for m in design.modules:
            if not hasattr(m, k):
                raise KeyError(f"[modules] has no field {k!r}")
            setattr(m, k, tuple(v) if isinstance(v, list) else v)
    for k in ("pack_mass", "peak_power_kw"):
        if k in data:
            setattr(design, k, data[k])
    return design


def replace(obj, **kw):
    return dataclasses.replace(obj, **kw)
