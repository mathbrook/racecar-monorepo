# KSU racecar

The software for Kennesaw State's Formula SAE electric car, in one repository: the CAN
protocol, the VCU's firmware, the car computer, the simulation and the analysis, plus the
VCU's board. A change to one part builds and tests everything downstream of it in the same
commit.

| Directory | What | Start with |
|---|---|---|
| `protocols/can/` | The CAN database: our messages and the vendors' devices as a YAML spec (`spec/`), one DBC per car | [README](protocols/can/README.md) |
| `firmware/vcu/` | The VCU (Teensy 4.1): state machine, pedals, traction control, the Pi supervisor, OTA updates over CAN; tested natively, as a Linux program (SIL) and in Renode | [README](firmware/vcu/README.md) |
| `firmware/common/` | Code the car's boards share (CAN, ADC) | |
| `software/daq/` | The car computer: the logger (MCAP + Foxglove), the controller, the plant and BMS sim | [README](software/daq/README.md) |
| `software/os/` | NixOS for the car computers (Pi 5, Jetson Orin NX / Xavier NX), and a QEMU one | [readme](software/os/readme.md) |
| `sim/` | **The big sim**: the VCU's firmware driving the virtual car, autodrive laps, CI's lap check | [README](sim/README.md) |
| `analysis/` | kmslap: vehicle models, lap time optimisation, accel, log analysis; exports the plant and plans the sim runs | [README](analysis/README.md) |
| `hardware/vcu/` | The VCU's Altium project (rev5), in Git LFS | |
| `hardware/vehicle-computer/` | The next car's computer board (STM32H7 MCU + CM5 + Orin NX + BSPD): design and KiCad 10 project | [DESIGN](hardware/vehicle-computer/DESIGN.md) |

What's open is in [BACKLOG.md](BACKLOG.md).

## Getting started

Everything builds with [Nix](https://nixos.org/download) (flakes on). Each project has its
own dev shell:

    nix develop ./firmware/vcu      # then: pio test -e native
    nix develop ./software/daq
    nix develop ./analysis          # then: pytest -q

    nix flake check                 # the Nix-built checks of every project
    nix run .#big-sim               # the whole car on a laptop (sim/README.md)

Large data (`analysis/cardata/`, the hardware files) is in Git LFS: `git lfs pull` for it.

## How it fits together

- **One source for the CAN protocol.** Every DBC and the firmware's C library are generated
  from `protocols/can` at build time; none is committed. The VCU's PlatformIO build runs it
  through Nix (`firmware/vcu/scripts/can_lib.py`).
- **The car computer runs the VCU's firmware in its tests.** software/daq's VM test drives
  the SIL VCU; the big sim and CI's lap check run it against the plant.
- **The plant is kmslap's.** software/daq's plant and lap plans are exported from
  `analysis/` (today committed by hand; see BACKLOG.md).
- **CI** (`.github/workflows/ci.yml`) works out which projects a change touches, including
  everything downstream, and runs only those. `ci-ok` sums it up.

## Conventions

- Commit what you build from, never what's generated from it.
- `firmware/vcu/keys/ota-dev.key` is a development key, committed on purpose. The car needs
  a real one (BACKLOG.md).
- History before the monorepo (2026-11-28) is kept: each project's old history is under its
  directory.
