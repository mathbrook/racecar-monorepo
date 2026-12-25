"""Cells for the accumulator toolkit, read from the datasheet TOMLs in datasheets/.

SI units throughout (m, kg, V, A, ohm, Ah, degC). Pouch sheets give
`dimensions_mm = [T, W, H]` (COSMX); cylindrical ones give `form = "cylindrical"`,
`diameter_mm`, `height_mm`. A sheet's `unverified` list names the fields that don't come
from the manufacturer's document.
"""
from __future__ import annotations

import tomllib
from dataclasses import dataclass, field

from kmslap import dirs

# cell name -> datasheet file (datasheets/)
CELLS = {
    "cosmx": "cosmx_95b0d0hd.toml",
    "p45b": "molicel_p45b.toml",
    "p50b": "molicel_p50b.toml",
    "50s": "samsung_50s.toml",
}


@dataclass(frozen=True)
class Cell:
    name: str
    model: str
    form: str                    # "pouch" | "cylindrical"
    size: tuple[float, ...]      # pouch (T, W, H); cylindrical (D, H); m
    mass: float                  # kg
    v_nom: float
    v_min: float
    v_max: float
    capacity_ah: float
    dcir: float                  # ohm, the high-rate DC figure used for pack resistance
    i_cont: float                # A, continuous discharge
    i_peak: float                # A, short-pulse discharge
    t_max_discharge: float       # degC, the datasheet's continuous discharge limit
    unverified: tuple[str, ...] = field(default=())

    @property
    def energy_wh(self) -> float:
        return self.v_nom * self.capacity_ah

    @property
    def footprint(self) -> tuple[float, float, float]:
        """Bounding box (x along the stack / row, y across, z up), m. Pouch cells stand on
        their long edge, faces stacked along x; cylinders stand upright."""
        if self.form == "pouch":
            t, w, h = self.size
            return t, w, h
        d, h = self.size
        return d, d, h


def from_toml(name: str, data: dict) -> Cell:
    dis = data["discharge"]
    res = data.get("resistance", {})
    temp = data.get("temperature_max_c", {})
    if data.get("form", "pouch") == "cylindrical":
        form, size = "cylindrical", (data["diameter_mm"] / 1e3, data["height_mm"] / 1e3)
    else:
        form, size = "pouch", tuple(d / 1e3 for d in data["dimensions_mm"])
    # COSMX gives low- and high-rate DCIR; racing currents are the high-rate case
    dcir = res.get("dcir", res.get("dcir_high_rate", res.get("dcir_low_rate")))
    return Cell(name=name, model=data["model"], form=form, size=size, mass=data["mass_kg"],
                v_nom=data["nominal_voltage"], v_min=data["voltage_min"], v_max=data["voltage_max"],
                capacity_ah=data["capacity_ah"], dcir=dcir, i_cont=dis["continuous_a"],
                i_peak=dis.get("peak_a", dis["continuous_a"]),
                t_max_discharge=temp.get("discharge_continuous", 60),
                unverified=tuple(data.get("unverified", ())))


def load(name: str) -> Cell:
    """A cell by its short name (CELLS) or a datasheet path."""
    if name in CELLS:
        path = dirs.DATASHEETS / CELLS[name]
    else:
        from pathlib import Path
        path = Path(name)
        name = path.stem
    return from_toml(name, tomllib.loads(path.read_text()))
