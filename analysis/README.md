# kmslap

**kmslap** (Kennesaw Motorsports lap sim): performance simulation for the KSU FSAE
electric cars. A CasADi vehicle model of the car (1D for accel, four-wheel for
everything else) with its motor, pack (charge, heat) and tires; the events (accel,
skidpad, endurance on the real Michigan line); simulated drivers, DRS and regen; a C++
launch / traction controller (`controller/`) meant to run unchanged on the VCU, in the
loop; strategy tuning; and tooling to run it all on more than one machine. The older
log analysis notebooks and scripts are in `legacy/`.

| Package | What |
|---|---|
| `kmslap/car/` | `Car` parameters, tires (`PacejkaTire`, combined slip), motor map and pack (`powertrain.py`), and the original motor dq / battery / Pacejka fit models they're built on |
| `kmslap/models/` | CasADi models: `accel1d.py` (accel event plant), `twotrack.py` (four-wheel car), `envelope.py` (grip envelope by optimization), `mintime.py` / `mintime_dt.py` (minimum-time racing lines) |
| `kmslap/events/` | `accel.py` (`simulate`, `quasi_static`), `launch.py` (launch strategies), `endurance.py`, `track.py` (tracks: lines, widths, cones, penalties), `laptime.py` (racing line, driven and scored) |
| `kmslap/driving/` | `paths.py` (lines, skidpad), `follower.py` (drivers), `policies.py` (DRS, regen), `drive.py` (the loop) |
| `kmslap/vcu/` | the C++ controller in the loop (`firmware.py`), Python TC, system ID, Monte Carlo over uncertain coefficients |
| `kmslap/strategy.py` | endurance strategy tuning (pace, coasting, DRS, regen) |
| `kmslap/validation/`, `reporting/` | KS5e / OptimumLap comparisons; the CI report, PR diff, Rerun 3D view |
| `kmslap/ops/` | remote runner, cluster across machines, benchmarks |
| `kmslap/hil/` | battery in the loop: pack backends, the rig protocol and its emulator, live Foxglove |
| `kmslap/accumulator/` | FSAE 2027 accumulator rules checker, pack layout generator, CAD export |
| `kmslap/chassis/` | FSAE 2027 chassis rules checker, parametric steel spaceframe, packaging, stiffness, CAD |
| `kmslap/cli.py` | the `kmslap` command |

- [Setup](#setup)
  - [NixOS (or any machine with Nix)](#nixos-or-any-machine-with-nix)
  - [Without Nix (Linux, macOS, Windows/WSL)](#without-nix-linux-macos-windowswsl)
- [Quick start](#quick-start)
- [Accel event](#accel-event)
- [Driving the car (double-track model)](#driving-the-car-double-track-model)
- [Endurance and DRS](#endurance-and-drs)
- [Racing lines and lap time](#racing-lines-and-lap-time)
- [VCU controller (sim + car)](#vcu-controller-sim--car)
- [Running jobs on another machine](#running-jobs-on-another-machine)
- [Validation against car data](#validation-against-car-data)
- [Car data to collect](#car-data-to-collect)
- [Visualization](#visualization)
- [Accumulator design](#accumulator-design)
- [Chassis design](#chassis-design)
- [Repo layout](#repo-layout)

## Setup

Python dependencies live in `pyproject.toml`, locked in `uv.lock`. Both setups below
install exactly those versions: with Nix, [uv2nix](https://github.com/pyproject-nix/uv2nix)
builds the environment from `uv.lock`; without Nix, [uv](https://docs.astral.sh/uv/) does.

### NixOS (or any machine with Nix)

Everything (Python, the locked packages, compilers, the Rerun viewer) comes from
`flake.nix`. No pip, no venv to manage.

1. Flakes need to be enabled. On NixOS, in your system config:
   ```nix
   nix.settings.experimental-features = [ "nix-command" "flakes" ];
   ```
   On other Linux/macOS, install Nix (https://nixos.org/download) and add
   `experimental-features = nix-command flakes` to `~/.config/nix/nix.conf`.
2. Clone and enter the dev shell:
   ```sh
   git clone https://github.com/mathbrook/racecar-monorepo
   cd racecar-monorepo/analysis
   nix develop            # first run downloads ~1-2 GB, then it's instant
   ```
   With [direnv](https://direnv.net), run `direnv allow` once and the shell loads
   whenever you `cd` in.
3. Check it works: `pytest -q` (about 10 s).

The shell also sets `PYTHONPATH` to the repo root and configures the `nbstripout`
git filter (below). `uv run ...` works inside it too and uses the Nix-built
environment (it never syncs or downloads). For the Teensy cross-compiler, use the
separate `nix develop .#firmware` shell (~1 GB, so it's not in the default one).

**Adding or upgrading a Python package:** `uv add <pkg>` (or `uv lock --upgrade-package
<pkg>`) inside the shell updates `pyproject.toml` and `uv.lock`; then re-enter the shell
(`exit` + `nix develop`, or `direnv reload`) and Nix rebuilds the environment from the
new lock. If a new package ships a wheel that links a system library it doesn't bundle,
Nix's build says which one; add it in `wheelLibs` in `flake.nix` (like `rerun-sdk` and
libudev). `rerun-sdk` is pinned to the Rerun viewer version nixpkgs ships, since the two
must match; bump them together.

### Without Nix (Linux, macOS, Windows/WSL)

1. Install [uv](https://docs.astral.sh/uv/getting-started/installation/), git, make and a
   C++17 compiler (uv fetches a suitable Python itself if you don't have one):
   - Debian/Ubuntu: `sudo apt install git build-essential` and
     `curl -LsSf https://astral.sh/uv/install.sh | sh`
   - macOS: `xcode-select --install` and `brew install uv`
   - Windows: use WSL (Ubuntu) and follow the Ubuntu line. The controller builds a
     shared library with make/g++, which native Windows doesn't have.
2. Clone and sync (creates `.venv` from `uv.lock`, a few seconds):
   ```sh
   git clone https://github.com/mathbrook/racecar-monorepo
   cd racecar-monorepo/analysis
   uv sync
   ```
3. Set up the notebook output filter (commits are refused without it, see below):
   ```sh
   git config filter.nbstripout.clean "uv run --quiet nbstripout"
   git config filter.nbstripout.smudge cat
   git config filter.nbstripout.required true
   git config diff.ipynb.textconv "uv run --quiet nbstripout -t"
   ```
4. Check it works: `uv run pytest -q`.

Prefix commands with `uv run` (as in the quick start below), or `source .venv/bin/activate`
once per terminal and drop the prefix. Run them from the repo root: modules are imported
from there. Add packages with `uv add <pkg>`.

For the Teensy cross-compile, install the ARM toolchain
(`sudo apt install gcc-arm-none-eabi`, or Arm's GNU toolchain on macOS).

### Notebook outputs

Notebook outputs are stripped on commit by `nbstripout` (`.gitattributes`), so diffs
stay readable. Your local copies keep their outputs. The filter is marked required:
if `nbstripout` isn't set up, `git add` of a notebook fails rather than committing
megabytes of plots.

## Quick start

Everything runs through one command, `kmslap`, with tab completion for commands, options,
choices (motors, packs) and Tailscale hosts. It's on PATH in the Nix dev shell (an
editable install of this repo, so code edits apply immediately). Without Nix, `uv sync`
installs it into `.venv/bin`: activate the venv to use it as `kmslap`, or prefix with
`uv run`. Turn completion on once:

```sh
nix profile install .#completions   # Nix: zsh and bash, no rc file edits (works with a
                                    # read-only home-manager .zshrc); new shells pick it up
kmslap --install-completion         # without Nix: appends to your shell's rc file
kmslap --help                       # commands: accel report report-diff junit-summary viz drive
                                    # endurance laptime race mcap hil birdseye strategy bench dyno aero
                                    # pack-temps remote cluster
```

The completion only asks `kmslap` when you press TAB, so it's inert outside this repo's
shell; `nix profile remove completions` takes it out. `python -m kmslap ...` is the same
command.

```sh
# accel times for a few final drives: ideal TC vs no TC vs TC
kmslap accel 2.4 3.0 4.0

# same, saving speed / accel / torque / slip traces
kmslap accel 3.0 --plot run.png

# 3D drag race replay of no TC vs the VCU controllers (opens the Rerun viewer)
kmslap viz
kmslap viz --drivetrains        # the drivetrain variants (hub motors, AWD / 4WD) instead

# the main notebook: traces, KS5e / OptimumLap validation, launch strategies,
# the C++ controller in the loop, Monte Carlo, the log -> fit -> retune loop
jupyter lab accel_sim.ipynb

# tests (sim physics, controller, logging/replay, system ID)
pytest -q
```

From Python:

```python
from kmslap import Car, MotorMap, SlipTC, simulate, quasi_static
from kmslap.vcu.firmware import FirmwareController

car = Car()                                # defaults: 228HV, COSMX 144s1p, LC0 tire, FD 4.18
ideal = quasi_static(car)                  # perfect-traction bound
run = simulate(car, controller=FirmwareController(mode="mu_adaptive"))
print(run.accel_time, ideal.accel_time)    # timed 75 m run, seconds
run.df                                     # every sim step: speed, slip, torque, loads, ...
run.controller_log                         # what the controller saw and commanded
```

## Accel event

`kmslap/events/accel.py` is the acceleration event sim; `accel_sim.ipynb` is the plotting
front-end (`legacy/accel_weight_transfer.ipynb` is the old version, kept for reference).
Defaults are the current car: EMRAX 228HV, COSMX 144s1p pack, final drive 4.18 (the
VCU's `GEAR_RATIO`, not measured; kmslap used 3.0 before June 2025), TTC LC0 Pacejka tire.

- `car/params.py`: car parameters (mass, CG, aero, inertias, ...). Values marked ESTIMATE need measuring.
- `car/powertrain.py`: tabulated EMRAX torque(rpm, bus V) from `car/motor.py`, accumulator as Voc + R.
- `car/tire.py`: `PacejkaTire` (TTC fits in `car/pacejka/`, default LC0) or `CurveTire` (`car/pacejka/mu-vs-slip.csv` shape, scaled).
- `vcu/control.py`: slip-target PI traction control (Python, ideal sensors).
- `events/launch.py`: launch torque strategies (driver ramp, grip-limited launch map, numerical optimizer).
- `models/accel1d.py`: the plant (chassis, rear wheel spin, tire relaxation, load transfer lag, inverter
  lag, motor map, pack) as one [CasADi](https://web.casadi.org) model. `simulate` runs it as
  generated C (compiled on first use into `build/casadi/`, ~1 s); `rollout()` unrolls it for
  exact derivatives, e.g. `accel_time_sensitivity()` gives d(accel time)/d(every coefficient)
  in one pass. Grip and every `Car` field are parameters, so one compiled model serves all
  Monte Carlo plants.
- `events/accel.py`: `simulate` (the loop around the model: driver request, TC or the VCU controller,
  logging) and `quasi_static` (ideal-TC bound, the joe-accel model).
- `validation/compare.py`: reference data (OptimumLap run, KS5e launch logs) and matching sim setups;
  the validation plots are in `accel_sim.ipynb`.

## Driving the car (double-track model)

`kmslap/models/twotrack.py` is the whole car in four wheels, written in CasADi and compiled the
same way as the accel model: chassis (x, y, yaw), four wheel spins with the rears through
a Drexler-style limited-slip diff (preload + locking torque proportional to input
torque), combined-slip Pacejka tires with relaxation lengths, longitudinal and lateral
load transfer (lagged), aero, brakes, the motor map, and the pack with its state of
charge and temperature (I²R heating, passive cooling to ambient). New `Car` and `Pack`
fields for it are marked ESTIMATE.

`kmslap/driving/drive.py` runs it from a driver's pedal, brake and steering wheel, optionally through
the VCU controller (fed per-wheel sensor edges):

```python
from kmslap.driving.drive import drive
from kmslap.driving.follower import PathFollower
from kmslap.driving.paths import skidpad
res = drive(PathFollower(skidpad(), speed=10.0))
res.df[["t", "X", "Y", "speed", "ay", "beta", "soc", "pack_temp"]]
```

`kmslap/driving/follower.py` has `ScriptedDriver` (inputs as functions of time) and `PathFollower` (pure
path tracking steering, acceleration-limited speed control, lifts when the rear slides);
`paths.py` the lines (`skidpad()`, `Path.from_segments`) and a speed profile from acceleration limits.
Target speeds come from the car itself: `kmslap/models/envelope.py` solves its grip envelope
(g-g-v diagram) with Ipopt on the same tire, load transfer, aero, diff and motor model:
at each speed and direction in the g-g plane, the steady state that maximizes
acceleration, required to be stable (no drifts the driver would have to catch).
`envelope.speed_profile(path, env)` turns it into a speed target along a path (90% of the
envelope by default: what the driver holds in steady cornering in the time-domain model).
The envelope takes ~2 minutes and is cached in `build/envelope/`.
`kmslap drive` plots a skidpad and a short course. With straight
steering it reproduces the accel model's times; the tests check steady cornering, left/right
symmetry, pack charge and heat bookkeeping and the diff.

## Endurance and DRS

`kmslap/events/endurance.py` runs the FSAE endurance event on the double-track car: the official
Michigan 2026 EV line (`tracks/`, from the fsae-ev-endurance-map repo; `kmslap/events/track.py`
loads and smooths it, ~1.22 km), 18 laps in two stints with the 3 minute driver change
(the pack cools toward ambient meanwhile), driven at a fraction of the grip envelope.
The pack discharges and heats (I²R, passive cooling only) and its BMS undervoltage limit
cuts power as it empties, so a car that uses too much energy slows and stops short.

```sh
kmslap endurance                 # out/endurance/endurance.png
# wing closed, wing set open by hand, DRS, wing closed + lift-and-coast
```

The summary has driving time, lap times, energy (net, and put back by regen), drag
energy, final SOC, pack temperature and heat, and whether it finished. `PathFollower(coast_time=...)` is
lift-and-coast (lift when a braking zone is coming). `Car()` is the current car with
its wing closed; `Car().open_aero()` is the wing set open by hand (the accel tooling
uses that). DRS switches between the two while driving: a model input (wing position
blending drag, downforce and aero balance) driven by a `DrsPolicy` (open when fast,
nearly straight, on the gas, not braking; actuator travel time). The closed-wing aero is
measured (`kmslap aero`); the open-wing values are estimates (see below).

**Regen** is off unless `drive()` / `endurance()` get a `RegenPolicy`; off, the model is
exactly the motoring-only one. On, negative motor torque generates through the rear
wheels (diff coast side, chain, the EMRAX efficiency map, inverter, cell coulombic
efficiency), limited by the policy's torque setting, the motor map, a 5 km/h minimum
speed (fading in to 8 km/h), and the pack's continuous charge current and cell max
voltage from the COSMX datasheet. Two strategies, combinable: `lift_torque` puts regen
at the bottom of the pedal map (one-pedal style: continuous, so the driver's speed
control can't chatter between drive and regen), and `brake_fraction` blends regen on
top of the friction brakes (from the front/rear pressure sensors), capped by
`max_rear_brake_share` since regen is rear-only. Brake bias is a static `Car` setting.
The C++ controller only handles drive torque so far: regen commands go straight to the
inverter.

**The driverless endurance plan** (#575, big-sim's `--mission endurance`): `kmslap export-endurance -d
VEHICLE [--soc-end 0.15] [--regen/--no-regen] [--predict]` writes `plans/ac18_endurance_VEHICLE.{csv,json}`:
trackdrive's line (the smoothed ac18 centreline) with its speeds the fastest within the pack's usable
energy over the 19 laps, `models/mintime.solve_on_line` (mintime's per-lap energy budget on a fixed
line: in v^2 the lap time is convex and the battery energy, max(F, 0) / eta less regen, linear, so
Ipopt solves it in seconds). Under a budget the optimizer lifts and coasts into the braking zones
first, which costs little time: on ng_4wd_dti 0.30 kWh a lap in the OCP's model for 0.8 s over the
unbudgeted 75.4 s. The usable energy is the BMS sim's pack (`pack_energy`: the cells' OCV curve x 144
x 13 Ah, from full to `soc_end`, less the cells' loss); two laps driven in kmslap scale the OCP's
energy model to the double-track car before the final solve. The plan carries trackdrive's speeds
(`v_max`, the ceiling), the energy along the lap (`e_cum`) and `plan.pacer`, what the stack's pacer
(`software/autonomy` `pacer.hpp`) trims the pace to. `--predict` drives it 19 laps, open loop.

On the hub motor cars `RegenPolicy(blend="first")` is the driverless car's braking (#557,
big-sim's stack and VCU, `firmware/vcu/docs/regen.md` "Driverless"): the brake asked for
(brake x `max_brake_torque`) goes to all four hub motors first, each axle its hydraulic
bias's share; `policies.hub_regen` bounds it as the VCU does (each motor's torque curve at
its speed, the 5-8 km/h fade, the BMS's continuous charge limit at the VCU's 0.90
efficiency estimate, the fade to 595 V, the rear no more than the bias's share); and
`hydraulic_after` gives the hydraulics the rest, less what the motors delivered. The hub
motors' and inverters' losses generating are the model's own map (DTI's F-MOT iron and
copper losses, `HubMotor.efficiency`, both ways). On rwd_emrax (#580) the EMRAX regenerates at
the rear alone: `rear_axle_share` of the brake ((s - (1 - b)) / b, so the rear's share of all
the braking, its hydraulics and the regen, is s = `rear_share_max`: the ideal rear share at the
deceleration, (1 - w_f) - (h / L) a / g, less 0.05; none past 0.59 g), bounded by
`policies.rear_regen` as the VCU bounds it (against the hydraulics now and the measured
deceleration, forward only, the Cascadia's 60 A), the hydraulics the
rest (`hydraulic_after_rear`); its generating losses are the EMRAX datasheet's efficiency map and
the 0.97 inverter estimate. `kmslap endurance-trackdrive -d CAR` uses it by
default (`--no-regen`: #538's hydraulics only) and prints each lap's regen.

**Strategy tuning:** `kmslap strategy [--regen]` (into `out/strategy/`) searches pace
(fraction of the grip envelope), lift-and-coast, DRS policy parameters and (with
`--regen`) regen strategies for the fastest event that still finishes with a 10% SOC
reserve. Candidates are scored on 2 laps projected to the event (energy from the cells
through the pack's voltage curve; checked against full events to ~0.3% SOC), in
parallel, and the winners confirmed with full 18-lap events.

## Racing lines and lap time

Tracks (`kmslap/events/track.py`) are a centerline with the free width to each side:

- `michigan2026`: the traced 2026 EV endurance line, a line only, so its width is a
  guess (4.5 m, `--width` to change it).
- `ac18`: a real coned course at the same site, the Assetto Corsa `fsae_michigan18`
  track's cones (`tracks/michigan_ac18_cones.geojson`, from the fsae-ev-endurance-map
  repo). It's mostly ~4.8 m gates every ~25 m plus two ~3.5-4 m wide hairpins; a
  hand-ordered route through them gives the driving order, and the edges join the
  cones. Not the 2026 layout.

Three lines, each a step up:

| Line | How | What it leaves out |
|---|---|---|
| minimum curvature | `racing_line(track)`: geometry only, bounded least squares | the car: entry / exit speed trade-offs |
| minimum time, quasi-steady | `models/mintime.py`: line and speed together inside the car's g-g-v envelope (Christ et al. / TUM, curvilinear OCP, Ipopt) | yaw: plans direction changes the car can't make |
| minimum time, double track | `models/mintime_dt.py`: the envelope's own four-wheel car (tires, load transfer, aero, LSD, motor, 80 kW) at every point, with yaw rate and body slip as states | the time-domain model's lags (tire relaxation, roll, wheel spin) |

The double-track plan also gives the steer, body slip and yaw rate along the line;
`PathFollower.for_plan(plan)` drives with them as feedforward. The driver otherwise
steers out the body slip the line is driven with and runs wide.

```sh
kmslap laptime ac18 --grip 0.85 --margin 0.35   # solve (~5-7 min, cached), drive, score, save the lap
kmslap laptime michigan2026 --width 7           # the 2026 line at another guessed width
kmslap laptime michigan2026 --drivetrain 4wd_dti --torque-mode qp   # a drivetrain variant's lap
kmslap race ac18                                # every saved lap racing: out/race/ac18.mp4 (or --out race.gif)
kmslap race ac18 --rerun                        # the same in 3D in Rerun, with plots on the timeline
# the solves are heavy: run them on the desktop and bring the laps back
kmslap remote run --fetch out/laps --fetch build/mintime -- kmslap laptime ac18 --margin 0.35
```

Flying laps at 85% grip, driven in the time-domain car (`kmslap laptime`, Nov 2026):

| Line | Michigan 2026 (4.5 m wide) | AC cone course |
|---|---|---|
| centerline (the old driver) | 92.4 s, 2 off course | 98.5 s, 1 cone |
| minimum curvature | 69.4 s | 68.2 s, 26 cones |
| minimum time, quasi-steady | 64.4 s | 56.6 s, 28 cones |
| minimum time, double track, plan feedforward | **59.2 s** (plan 58.9) | **50.8 s**, 43 cones (plan 49.8) |

The 2026 track's width matters most and isn't known: the same plan is 59.2 s at 4.5 m,
49.9 s at 7 m and 43.1 s at 10 m (all clean). On the cone course the lines apex every
gate, and the driver's tracking error (median ~0.2 m, ~1 m at the 99th percentile,
mostly cutting inside) clips cones: planning with more room costs time and still hits
some (0.35 m: 53.2 s, 32 cones; 0.55 m: 56.6 s, 18 cones). The gap is the plan's model
vs the time-domain car's (tire relaxation, roll and wheel-spin lags the plan doesn't
have); the driver gains don't close it.

Laps are scored for FSAE penalties: a cone hit is 2 s (a cone within its base radius of
the car's footprint); off course is 20 s (all four tires outside the edges). Every
driven lap can be saved (`reporting/runs.py`, `out/laps/<track>/`: the time series
plus lap time, penalties and settings) and raced against the others (`kmslap race`).

### Simulated car logs (Foxglove)

`kmslap mcap ac18` (into `out/mcap/ac18.mcap`; `--drivetrain 4wd_dti` for a hub motor car, its inverters in its vehicle's DBC: `cardata/mcap/README.md`) drives the track's minimum-time plan and writes
the run as the car's logger would record it on the current car: every simulated sensor
mapped to its message in this checkout's DBC (`protocols/can`), each value put through
the DBC as a CAN frame would be, in the logger's topics (`<message>_data`) and protobuf
schema. So the team's Foxglove layouts and scripts read it like a real log. The map
(`SENSORS` in `kmslap/reporting/mcap_log.py`):

| Simulated | Messages |
|---|---|
| attitude, yaw rate, g, velocity, position | `vectornav_*` (VN-300, aligned with the car) |
| wheel speeds, tire loads, damper travel | `an1_{fl,fr,rl,rr}_{wheelspeed,loadcell,shockpot}` |
| steering, brake pressures | `an1_steeringpot`, `an1_{front,rear}_brakepressure`, `vcu_pedals_travel.steering_angle` |
| pedals | `vcu_pedals_travel`, `vcu_pedal_readings` (raw) |
| motor speed / torque / currents / voltages, inverter state | `M165`-`M168`, `M170`, `M172`, `M173`; the VCU's command `M192` |
| pack current, voltage, SOC, temperatures | Orion `MSGID_0X6B1`-`6B3`, `module*_temps` (thermistor volts) |
| VCU state, energy, distance | `vcu_status`, `vcu_distance_tracker_motor`, `vcu_lifetime_distance_and_ontime` |

Board firmware / config, charger, inverter diagnostics and the temperatures the sim
doesn't model (tires, motor, coolant) aren't written. Raw ADC calibrations and shock pot
travel are estimates, noted in the table and the file's metadata. On top, `/sim/...`
topics carry what no sensor gives: the car in 3D with steered wheels (`/sim/tf`,
`/sim/car`), the track with its cones and the planned line (`/sim/track`), position
(`/sim/location`) and the true speed, body slip, g and lap (`/sim/state`). Open the
`.mcap` in Foxglove with the `.layout.json` written beside it.

The sensors and boards are stand-ins. **TODO (firmware in the loop):** run the boards'
own firmware in the sim loop in place of the stand-ins, as `controller/` already is:
the VCU first (raw pedal ADC -> travel -> plausibility -> state machine -> torque, from
`kms-vcu` once its ota-sil work settles), then the ACU and BMS. Where the reference data comes from: `cardata/mcap/README.md`.

### Battery in the loop (`kmslap hil`)

The lap sim with a real cell standing in for its battery: when the car draws (or
regenerates) current, a bidirectional load makes one real COSMX cell carry it (the pack
is 144s1p, so one cell carries the whole pack current), and the cell's measured voltage,
current and temperature go back into the car model, scaled to the pack. The rig is its
own project: `~/dev/kms-cell-load` (requirements, design, safety, the CAN protocol
`cell_load.dbc`; a copy is in `cardata/hil/`).

```sh
kmslap hil ac18                          # the sim's own pack: serve, Start from Foxglove
kmslap hil ac18 --pack virtual-cell      # the rig emulator on a virtual CAN bus
kmslap hil ac18 --pack can --can-channel can0    # the real rig
kmslap hil ac18 --autostart --once --no-realtime # one run, headless
```

Connect Foxglove to `ws://localhost:8765` and import `out/hil/hil.layout.json`: the car on
the track (isometric, following it), a map, gauges (cell current, voltage, temperature,
SoC, pack power, speed), run and rig state, Start / Stop / Reset / Abort buttons (Foxglove
service calls), and plots of the cell, the car and the loop's latency. Each run is saved
to `out/hil/*.mcap`: the car's sensors in the logger's format plus the `/hil` topics.

How the cell gets into the car model: the model's pack (open-circuit voltage from SOC,
resistance from temperature) can take both from outside (`pack_ext`; off, the model is
bit-for-bit the same). A pack backend (`kmslap/hil/backends.py`) exchanges with it every
tick: it commands the car's current to the rig and fits the cell's open-circuit voltage
and resistance live from what it measures (`CellEstimator`), so the car draws current
the way the real cell lets it; SOC is counted from the measured current, temperature is
the cell's. The `virtual-cell` backend talks the same protocol to an emulated rig
(`kmslap/hil/rig.py`, with its own cell model): the whole path runs without hardware.

TODO: a custom Foxglove extension panel for runs (pick the track, laps and backend, show
the rig's fault text), once the built-in service-call buttons get limiting.

## VCU controller (sim + car)

`controller/` is the launch/traction controller as firmware-style C++ (no heap, no Arduino, time passed
in, C ABI in `vcu_control.h`). The sim builds it with `make -C controller` (automatically, on first use)
and runs it through `kmslap/vcu/firmware.py`, feeding it modeled sensors: 19-tooth wheel speed edges, motor
rpm, torque feedback and VectorNav frames at CAN rates with latency and noise. The same sources are
meant to compile into the VCU.

- `kmslap/vcu/firmware.py`: `FirmwareController` (pass as `simulate(controller=...)`), input recording and
  `replay()` for running the controller on logged inputs.
- `kmslap/vcu/uncertainty.py`: Monte Carlo where the simulated car's coefficients are drawn from ranges while
  controllers keep their nominal beliefs.
- Calibration: the controller learns tire radii (front sensors vs VectorNav, rear motor vs ground speed
  while coasting), VectorNav accel bias (while staged) and grip; persist `vcu_learned_t` across runs.
  `kmslap.vcu.firmware.warmup()` simulates the calibration drive.
- Plausibility: the controller measures the gear ratio as motor revs over rear wheel revs
  (counted on the rear sensors' teeth, so slip and tire radius don't matter). If it disagrees
  with the configured `final_drive` by more than 8% twice in a row, it latches
  `VCU_FAULT_GEAR_RATIO` and passes the driver's torque straight through: with the wrong
  ratio, slip reads wrong and TC can hold the car on the line. A wrong ratio is caught
  within ~6 m of rolling, so the warmup drive to the line should catch it before a launch.
- Logging: `vcu_log_record_t` (packed binary, `vcu_control.h`) is what the car writes; `write_log` /
  `read_log` / `replay` in `kmslap/vcu/firmware.py`.
- `kmslap/vcu/sysid.py`: fits grip, mass, tire radius, rear inertia and tire relaxation from a log and narrows
  `uncertainty.RANGES`.
- `make -C controller teensy` (in `nix develop .#firmware`) cross-compiles the controller for the
  Teensy 4.1. CI (`.github/workflows/ci.yml`) runs the tests, the notebook and that cross-compile.

## Visualization

`kmslap viz` replays no TC vs the VCU controllers as a 3D drag race in [Rerun](https://rerun.io)
(one lane per run, body pitch from load transfer, spoked wheels so rear wheelspin is visible, arrows for rear
tire force and load) with speed / accel / slip / torque / TC / learned mu plots on the same timeline.
`--save runs.rrd` writes the recording instead; open it later with `rerun runs.rrd`. From code,
`kmslap.reporting.viz.show_runs({"name": result, ...}, car)`.

## Accumulator design

`kmslap/accumulator/` checks a tractive battery against the FSAE 2027 rules and lays out
packs. Cells come from `datasheets/` (COSMX 13 Ah pouch; Molicel P45B and P50B and Samsung
50S 21700s, with the fields that aren't from the manufacturer's sheet listed in each
TOML's `unverified`).

- `rules.py`: 42 checks (EV.3.3, EV.4.3, EV.5, EV.7.5-7.6, EV.8.3-8.5, F.10) over a
  design, each pass / fail / review with its rule number and reason, plus 27 manual
  (SES / inspection) items. `RULES.md` is the digest and the readings taken where the
  rules leave room.
- `layout.py`: cell + series x parallel (+ Module count, rows, layers) -> Modules within
  120 V / 6 MJ / 12 kg, compartments, the container with the IR/fuse/MSD bay, an itemized
  mass, CG and inertia, the pack's voltages, energy, resistance and power; then the rules.
- `cad.py`: a STEP assembly with named parts, STL, glTF (.glb, colours) and PNG renders,
  with build123d. Its OpenCascade wheels stay out of `uv.lock`: `cad.sh` runs it with
  `uv run --with build123d` and the GL/X11 libraries from nixpkgs (~300 MB, once).

```sh
kmslap accumulator layout cosmx 140 1                 # 5 Modules of 28s, 599.2 V, 6.8 kWh
kmslap accumulator check cosmx 144 1                  # fails EV.3.3.2 (616.3 V), exit 1
kmslap accumulator check cosmx 140 1 --design kmslap/accumulator/example_design.toml
kmslap accumulator enumerate p50b --pmax 6            # every legal s x p near 600 V
kmslap accumulator cad p50b 142 3                     # out/accumulator/*.step .stl .glb .png
```

## Suspension

`kmslap/suspension/` holds the double-wishbone kinematics and the first design for the next car:
10-inch wheels, a hub motor in every upright (DTI F-MOT or AMK DD5 with a planetary, brand still
open) and a steel spaceframe (tq #494).

- `geometry.py`: a corner from its hardpoints, solved in 3D (Newton, numpy only) for heave,
  roll and rack travel with the tyre on the ground. It gives camber, toe and bump steer, KPI,
  caster, scrub, trail, the front- and side-view instant centres (from the upright's velocity
  relative to the body), the roll centre and how it moves, the jacking ratio, the
  push/pullrod and rocker motion ratio, the steering curve and Ackermann.
- `packaging.py`: the 10 x 7 rim and 16 x 7.5-10 tyre, the motor (F-MOT from its drawing; AMK
  envelope an ESTIMATE), the 100 mm wheel bearings and planetary, the brake disc and caliper.
  `check` sweeps bump and steer and reports each link's and joint's smallest clearance to all
  of them, and to the other links.
- `design.py`: the targets, the hardpoints that meet them (the instant centres are adjusted
  until the measured roll centre, swing arm and anti hit the targets, the tie rod's inner
  point is placed for least bump steer, the rocker is sized for the motion ratio), and the
  rates on the rev-2 car (`REV2_CAR`: wheelbase 1535, tracks 1200 / 1200, and the chassis's
  bottom-up 277.6 kg, CG 294 mm, 52.7 % front in place of kmslap's `4wd_dti` estimate).
- `hardpoints.py` + `hardpoints.toml`: the file the chassis reads (below). `plots.py`, `cad.py`.

```sh
python -m kmslap.suspension design [--brand amk] [--write]   # numbers, packaging, plots, JSON in out/suspension/
python -m kmslap.suspension check                            # kinematics of hardpoints.toml
kmslap/accumulator/cad.sh -m kmslap.suspension.cad           # STEP, .glb, iso + corner PNGs in out/suspension/
```

Targets, and why (refs in `~/dev/racecar-refs/`: Porto 2026 roll-heave, Aston 2009, Imperial
2026, PoliTo 13 to 10 inch):

| | front | rear | why |
|---|---|---|---|
| ride frequency | 3.2 Hz | 3.4 Hz | modest aero (ClA 1.69) and ~14 kg unsprung per corner: soft enough to keep the tyre on the road. Rear ~6 % stiffer for a flat ride |
| roll gradient, TLLTD | 0.6 deg/g | front 56 % | the static front weight + 3 points gives mild understeer, and the torque vectoring trims the rest. The springs alone give ~0.7 deg/g, so the bars set the balance |
| roll centre | 30 mm | 45 mm | low: little jacking, and the springs and bars set the load transfer. The roll axis falls toward the front |
| FVSA, camber gain | 1500 mm | 1400 mm | recovers ~40 % of the roll's camber, ~1 deg per 25 mm |
| anti | 20 % dive | 25 % squat | hub motors react brake and drive torque on the upright, so one side-view geometry sets both: front anti-dive is also anti-lift under drive, rear anti-squat also anti-lift under braking. Kept low for pitch feel |
| KPI, scrub, caster | 7 deg, < 15 mm, 5 deg | 6 deg, < 15 mm, 0 | a small scrub matters more than usual: the torque vectoring's left/right torque differences act on the steering through it |
| static camber, toe | -1.5, 0 | -1.0, 0.2 in | |
| bump steer | < 0.01 deg/25 mm | | |
| travel, motion ratio | +-30 mm, 0.9 | | 54 mm of damper stroke (Ohlins TTX25 FSAE, 57 mm) |

**Rev 2 (tq #504): the hardpoints for the compact car.** Wheelbase 1535 and tracks 1200 / 1200
(top EV cars run 1530-1540 / 1200-1250, HyTech 1535 / 1200), and the points placed so the
frame can carry every one on a node:

- each axle's upper and lower pickups share two transverse stations (one frame "vertical"
  per station carries both): front legs at +105 / -15 mm from the axle, rear at +-75 mm.
  The front rear legs stay ahead of the rack (tie rods at -62 mm): swept further back (-90
  to -120) they hit the rim at full lock or squeeze the tie rod (-1 to -5 mm); the front
  hoop goes behind the rack instead;
- the rockers sit between the legs on the boxes' top rails, 25 mm above the rail's node
  (front +45 mm at z 495 on the front box top, rear at the axle at z 397 on the rear box
  top), and the transverse dampers run inboard to one node on the centreline per axle,
  end to end, as on HyTech's hub-motor car;
- the rear toe link's inner end lands 30 mm from the rear upper pickup's node, on the rear
  bulkhead.

The design meets the targets, measured by `geometry.py`. Front then rear: RC 29.8 / 45.0 mm,
FVSA 1504 / 1400 mm, camber gain -0.95 / -1.02 deg per 25 mm, bump steer -0.003 / -0.001 deg per
25 mm, KPI 7.0 / 6.0, scrub 10.4 / 11.4 mm, caster 5.0 / 0, trail 17.7 / 0 mm. With 225 lbf/in
springs at motion ratio 0.90 the ride frequencies are 3.23 / 3.46 Hz. The anti-roll bars add
54.0 / 17.7 N/mm at the wheel, which gives 0.60 deg/g and a front TLLTD of 0.557. Anti-dive is
19.9 %, anti-squat 25.0 %, rear anti-lift under braking 14.6 % and front anti-lift under drive
12.3 %. At 26 deg inner lock the outer wheel is at 20.1 deg (Ackermann 83 %) with 21.5 mm of
rack travel (the shorter wheelbase needs ~5 % less lock for the same hairpin). At 25 m/s the
aero sinks the car 6 mm at the front and 7 mm at the rear. The roll centre's lateral
movement is large (~45 mm per degree of roll); that is the next thing to tune. (Rev 1, for
wheelbase 1615 and tracks 1220 / 1200 on kmslap's 286 kg car: 3.15 / 3.42 Hz, TLLTD 0.564,
Ackermann 87 %.)

Packaging inside the 10-inch rim (inner barrel radius 112 mm, an ESTIMATE), radius from the
axle: brake disc 90 mm, caliper 104 mm, ball joints 82 / 88 mm with 12 mm housings, bearing
housing 57 mm, motor 47 mm. The motor (113 mm long) stands 48 mm out of the rim's inboard side.
The ball joints sit 22 mm inboard of the wheel's centre plane, which keeps the scrub radius
small. The legs are narrow near the joint, so the rim's edge clears them at full lock. The
steering arm sits behind the axle and 61 mm high, so the tie rod passes over the motor. The
pushrod meets the lower wishbone inboard of the motor's end, on a cross tube. Over +-30 mm
bump x full lock, the smallest clearances are 1.5 mm (front tie rod to the motor), 2.2 mm
(front lower front leg to the rim) and 5.0 mm (front upper front leg to the rim); at the
rear 1.5 mm (toe link to the upper rear leg). With the AMK motor (assumed 130 mm long) the front tie rod hits it
by 2 mm at full bump and lock. The fix is the AMK drawing, then either 2 deg less lock or a
higher steering arm.

Pushrod or pullrod: pushrod on both axles. A rear pullrod from the upper wishbone has to pass
the motor's inboard end on its way down. It either runs flat (0.22 rod-to-wheel ratio, so a
177 mm spring arm on the rocker) or, steepened, fouls the motor connector (-4 mm) and the lower
wishbone (-3 mm). The pushrod rises in free space: with no diff or chain, the rear's upper
frame is empty. That also leaves the floor behind the rear axle free for whatever #494 puts
there.

**Hardpoints file** (`kmslap/suspension/hardpoints.toml`, schema `kmslap.suspension.hardpoints/1`).
#494 had no format yet, so this package defines it, in `hardpoints.py`, for the chassis to adopt.
Coordinates are in vehicle axes, in mm: x forward from the front axle (the rear axle is at
x = -wheelbase), y left, z up from the ground, at static ride height. One table per axle gives
the left corner; the right corner mirrors y. Each table holds `actuation`, `rod_on`, `steered`,
`loaded_radius`, `half_track`, `x_axle`, `spin_axis`, `rocker_axis`, `chassis_points` (the
points the frame must carry: the wishbone pickups, rack end / toe link, rocker pivot and
damper mount), `[axle.points]` (all 14 points, `[x, y, z]`) and `[axle.measured]` (static
numbers, for information only). The file is generated. Edit the spec in `design.py` and run
`design --write`.

**Into kmslap's car model** (`out/suspension/car_fields_dti.json`; `kmslap/car` itself is not
changed here):
- `Car.roll_stiffness_front` (the front share of lateral load transfer, used by `envelope.py`,
  `mintime_dt.py`, `twotrack.py` and `torque_control.py`) becomes 0.557, in place of the 0.5
  guess.
- New `Car` fields would carry the rest: `rc_height_front/rear` (0.030 / 0.045 m),
  `anti_dive_front`, `anti_squat_rear`, `anti_lift_*` (0.20 / 0.25 / 0.15 / 0.12),
  `wheel_rate_front/rear` (31.9 kN/m), roll stiffness per axle (34.0 / 24.2 kN m/rad) and the
  unsprung mass per corner (13.8 kg).
- The double-track model would split lateral load transfer into a geometric part (sprung mass
  x RC height + unsprung mass x wheel radius, with no lag) and an elastic part (through the
  springs, lagged by `roll_tau`), in place of one lagged total. Longitudinal transfer would
  likewise go part through the anti geometry, unlagged, and only the rest through
  `pitch_tau`. `tire_radius` becomes 0.203 m.
- The roll and pitch time constants could then come from the rates and dampers instead of
  being guessed.

Open: a tyre for 10-inch rims. The 16 x 7.5-10 (Hoosier LC0 or R25B) is the size assumed. kmslap's
tyre model is fitted to the 18 x 6-7 LC0 (7-inch). It needs TTC data for the 16 x 7.5-10 on
a 7-inch rim: lateral and combined runs at 8-14 psi, -4 to 0 deg camber, 0.2-1.5 kN, plus
loaded radius and vertical stiffness against load and pressure. The kinematics don't depend
on it, but the ride rates (tyre rate 105 N/mm assumed), the loaded radius (203 mm) and the
static camber targets do. Also open: the motor brand (AMK DD5 drawing needed), the rim (a
custom CFRP rim gains barrel radius) and the steering-lock target. The frame pickups are
placed (rev 2: every one on a frame node, `kmslap chassis describe`).

## Chassis design

`kmslap/chassis/` is the next car's steel spaceframe from first principles (tq #494): the
FSAE 2027 structural, cockpit and driver rules as checks, a parametric frame built around
the 95th-percentile template, the car packaged in it, and its stiffness and CAD.

- `rules.py`: 63 checks (V.1, V.4, F.3, F.5, F.6, F.8, F.11, T.1, T.2, IN.11, DT.2.4 of the
  Driverless supplement), each pass / fail / review with its rule number and reason, plus
  36 manual (SES / inspection) items. `RULES.md` is the digest and the readings taken. Tube
  sizes, bends and triangulation apply to a tube frame; the rest reads named features a
  monocoque can fill too (#497).
- `frame.py`: nodes and members from ~60 parameters, every tube tagged with its F.3.2.1
  role; stations derived from the driver (hip to pedals, steering wheel, helmet line sets
  the main hoop height), the suspension's stations (wishbone legs, rockers) and the
  accumulator's place (behind the seat, or behind the main hoop as in rev 1).
- `packaging.py`: the driver, the accumulator (`kmslap accumulator` layout), DTI/AMK
  hub-motor corners, DTI F-SiC inverters, the vehicle computer, the front node, side-pod
  radiators (`radiator_core`, sized from the motors' and inverters' losses), ZED X and OS1
  with their forward views, the (stepped) firewall; clashes; mass, CG and inertia from the
  parts (estimates marked in each part's `source`).
- `hardpoints.py` reads the suspension's hardpoints (#495's schema
  `kmslap.suspension.hardpoints/1`); without explicit parameters the frame takes its
  wheelbase and tracks and builds its suspension stations on the pickups. A pickup within
  40 mm of a node is on it (the clevis tab); otherwise it gets a new node on a tube (bracket
  offset reported) or, past 60 mm, a node with two placeholder stubs.
- `stiffness.py`: torsional stiffness with a 3D beam FE (numpy/scipy, checked against
  closed forms in the tests): rear pickups held, a couple at the front pickups.
- `packs.py`: the accumulator's three placements, each refitted with the COSMX and the P50B
  pack (`kmslap accumulator` layouts) and built into the car. `compare.py`: the bottom-up
  car against kmslap's `ng_4wd_dti` (`car/nextgen.py`, read only).
- `cad.py`: STEP / STL / glTF / iso, side and rear 3/4 PNGs with build123d, through
  `kmslap/accumulator/cad.sh`, with the suspension's CAD (links, rockers, dampers, hub
  motors, wheels) from the same hardpoints.

```sh
kmslap chassis describe            # dimensions, mass/CG, clashes, sensor views, pickups
kmslap chassis check --manual      # rules (exit 1 on a fail)
kmslap chassis stiffness           # N m/deg between the axles
kmslap chassis packs               # where the pack goes: the placements x packs, built
kmslap chassis compare             # against car/nextgen.py, and what it would change
kmslap chassis cad                 # out/chassis/chassis_spaceframe.{step,stl,glb,json,_iso/_side/_rear34.png}
```

**Rev 2 (tq #504).** Rev 1 (#494) was long and soft: the pack hung behind the main hoop
over the rear axle, the rear box sized around it. Rev 2 follows the top EV cars
(`~/dev/racecar-refs/teams/BENCHMARK.md`; HyTech's 4WD hub-motor steel car): a short rear
box that ends just behind the rear axle and narrows hard to the pickups, both rockers on
the rear box's top with the dampers end to end across it (the front the same on the front
box's top), the radiators in side pods beside the main hoop outside the frame, a steeply
reclined driver, and every bay triangulated with every pickup on a node.

| | rev 1 (#494) | rev 2 (#504) | target |
|---|---|---|---|
| wheelbase, tracks | 1615, 1220 / 1200 | 1535, 1200 / 1200 | 1535, 1200 / 1200 |
| accumulator | COSMX 140s1p, 467 x 384 x 305, behind the main hoop over the axle | Molicel P50B 142s3p (8 Modules, 2 x 2, turned), 291 x 581 x 188, behind the seat | out of the cantilever |
| frame | 37.2 kg, 121 tubes | 37.5 kg, 140 tubes | <= 30 kg |
| torsional stiffness | 1255 N m/deg | 2802 N m/deg | >= 2500 (aim 3000) |
| frame length, main hoop top | 2315, 1165 | 2158, 1103 | |
| car with a 78 kg driver | 287.5 kg | 277.6 kg | <= 275 |
| CG height | 311 mm | 294 mm | <= 290 |
| front weight | 48.8 % | 52.7 % | 50-53 % |
| yaw inertia | 134 kg m^2 | 108 kg m^2 | |
| pickups | 9 mid-tube brackets, 3 off the frame (stubs) | all 26 on nodes | on nodes |
| rules | 62 pass, 1 review (pickups) | 63 pass, 0 review | 0 fail |

How it gets there:

- **The pack behind the seat** (`kmslap chassis packs`): between the driver's back and the
  main hoop, inside the side impact structure, the firewall stepped over it (a panel
  behind the seat back, a lid, then the main hoop panel). Of the placements, it puts the
  CG forward (52.7 % front against 45 % behind the main hoop) and close to the yaw axis
  (108 kg m^2 against 142), keeps the rear box small (frame 37.5 kg against ~42, 2160 mm
  long against ~2400) and passes every rule. Behind the main hoop it sits ~5 mm lower but
  needs a wider, longer, size-B rear box. Beside the driver no Module fits the 94 mm
  pocket between the hips and the side impact tubes (COSMX rows are 130 wide, P50B 146):
  the cockpit would widen to +-370-390 mm and the pack would sit in the side-impact crush
  zone. Only the P50B fits behind the seat (581 x 291 x 188 standing 291 deep); the COSMX
  packs are 305 high in two layers or too long in one (it would need the main hoop 190 mm
  further back). The P50B is also 8 kg lighter and 0.9 kWh bigger.
- **Stiffness**: the cockpit (open from the front hoop to the main hoop) was most of the
  twist. A diagonal in the main hoop's plane behind the pack, an X over the pack at the
  upper SIS height under the driver's back (`pack_bay_top_x` places it clear of the torso
  and the seat shell) and a W in each side impact bay close the cockpit's rear 300 mm; the
  boxes are triangulated top, bottom and sides; the cockpit is a parallel box (+-335 mm,
  the pack's width); the lower pickups' nodes sit under their clevises, deepening the
  boxes; and the tubes are the lightest that meet each size with the bigger OD where it
  costs nothing (A 1.125 x 0.083, B 1.25 x 0.049, C 1.0 x 0.049, non-primary 1.0 x 0.035).
- **Mass is not met.** The rules-sized tubes (hoops, side impact, braces, bulkhead, harness
  and shoulder bars, size A/B) weigh 18.0 kg and the size-C supports the rules ask for
  (front bulkhead supports, main hoop brace supports, the rear bulkhead) 13.2 kg: 31 kg
  before a floor or top tube. The rest is 6.2 kg of non-primary tube. 30 kg needs fewer
  C-size support bays (fewer pickup stations) or a composite/aluminium structure (#497).
- The front box is 470 mm high so the T.1.2 template (350 mm) passes over its floor tubes;
  the rear box's top is the upper SIS height (the rear bulkhead's top edge must be in the
  SIS zone); the front hoop is 90 mm behind the front wishbones' rear legs, behind the rack.
- DT.2.4.2: the OS1 moves to the nose over the attenuator (aero zone, like AMZ's front-wing
  lidar; the front box's top carries the dampers); the ZED X stays under the main hoop.

Against kmslap's `ng_4wd_dti` (`kmslap chassis compare`; `car/nextgen.py` unchanged): 277.6
against 292.5 kg (78 against 75 kg driver), CG 0.294 against 0.292 m, front 0.527 against
0.483, Izz 108 against 124 kg m^2. By group: frame +9.5 kg (37.5 against 28), pack -10.4
(P50B), corners -8.7, aero -4.8 (12 kg estimate here), driverless kit -6.7 (no EBS,
steering actuator, INS or RES here). To carry rev 2, nextgen.py would take WHEELBASE 1.535,
TRACK_REAR 1.200, a 37.5 kg frame, the P50B 142s3p pack behind the seat (x ~1.04 m, z ~0.19
m), the inverters, LV and computer in the rear box, the radiators beside the main hoop.

## Drivetrains and torque control (WIP)

`car/drivetrain.py` has the car as it is (`rwd_emrax`) and hub motor variants: DTI F-SiC or AMK
hub motors at the front wheels with the EMRAX at the rear (`awd_emrax_*`), or at all four
wheels (`4wd_*`, no EMRAX, chain or diff), with mass / weight split / CG estimates.
`vcu/torque_control.py` commands every motor: `fixed` / `load` splits, `yaw` (a yaw rate PI
for torque vectoring) and `qp` (after HyTech's drivebrain `qp_torq_allocator`: one small QP
per control period for driver torque, yaw moment, each wheel's slip, within grip, motor and
power limits). `qp` estimates wheel loads from the IMU and speed (the sensors the car has
now); `qp_lc` uses load cells. `vcu/inverter.py` models how the inverters are commanded:
DTI's native current mode (with its command timeout) and AMK's speed mode with torque
limits (torque by saturating the speed loop, as the AMK FSE firmware only offers),
`drive(..., inverters="native")`.

All the multi-car views take them: `kmslap viz --drivetrains` (3D drag race), the report's
`drivetrain_race.gif`, `kmslap birdseye --drivetrains` (an endurance flying lap) and
`kmslap laptime --drivetrain ...` laps in `kmslap race`. The lap planner (`mintime_dt`)
plans with the hub motors too: one torque control per hub motor (`hub_wheels`, scaled by
`HUB_SCALE`), through its gearbox, within its torque curve and the shared 80 kW.

### The next-gen car (`ng_4wd_dti`, `ng_4wd_amk`)

The `rwd_emrax` car and its four hub variants are KS6e-era numbers carried over
(`Car()`'s defaults, mostly ESTIMATE). `car/nextgen.py` estimates the next car
bottom-up instead: a parts list with masses and places (`budget()`, `report()`), from which
come the mass, front weight, CG height and yaw inertia, and `NextGen`, a `Car` with every
field's source and note (`kmslap export-params ng_4wd_dti` writes them out). The variants
`ng_4wd_dti` / `ng_4wd_amk` are it with DTI F-MOT or AMK DD5 hubs at all four wheels
(`variant()`, `base_car()`). Dec 2026:

| | value | from |
|---|---|---|
| mass | 292.5 kg (217.5 without the 75 kg driver; AMK 296.3) | the parts budget: hub motors, inverters, cells from datasheets, the rest ESTIMATE |
| front weight | 0.483 | parts' positions (accumulator behind the driver) |
| CG height | 0.292 m | parts' heights |
| wheelbase | 1.550 m | FSAE minimum 1525 mm + 25 mm |
| track front / rear | 1.200 / 1.170 m | Politecnico di Torino's 4WD AMK car (1200); rear 97.5% (rule: >= 75%) |
| yaw inertia | 124 kg m^2 | parallel axis over the parts, the big ones as boxes |
| wheel inertia | 0.154 kg m^2 a corner | tire as a ring, wheel, rotor, hub, gearbox carrier (+ motor rotor x 13^2 in the model) |
| tire | TTC LC0 18.0x6.0-10 fit, scale 0.6 (kept: no better data in the repo); radius 0.225 m | 0.2286 m unloaded less ~3.5 mm at the static corner load |
| aero | KS7e measured (ClA 1.69, CdA 1.30, 45% front) | kept: the same package until the new one's tested |
| motors | 4 x DTI F-MOT (31.6 N m, 35 kW) or AMK DD5 (21 N m, 35 kW), 13:1 hub gearbox | datasheets/*.toml; the ratio ESTIMATE |
| pack | 144s1p COSMX 13 Ah, 7.0 kWh, 38.7 kg of cells, ~57 kg accumulator | datasheet; cells 68% of the accumulator ESTIMATE |
| brake bias | 0.728 front | both axles lock together at 1.3 g |

The pack is today's 144s1p (604.8 V at 4.2 V a cell, so charged a little lower for
EV.3.3.2's 600 V, as firmware/vcu/docs/regen.md decided). The biggest guesses, to
measure or design first: the frame (28 kg steel spaceframe), the accumulator's
non-cell mass, the driver's place, and the hub gearbox (ratio, mass).

With no central drive its `final_drive` and `driveline_eff` are 1 (config): the drivers'
pedal maps take motor N m as wheel N m / (final_drive x driveline_eff), and the VCU takes a
hub car's torque request as all the wheels' N m, so the stack's request comes out in the
VCU's units.

DTI or AMK (Dec 2026; `kmslap torque-bench -c ng_4wd_dti -c ng_4wd_amk`, and `kmslap laptime
ac18 --grip 0.85 --margin 0.25 --step 1 --lateral lqr --torque-mode qp`):

| car / mode | accel (s) | skidpad (g) | sine: peak body slip (deg) | ac18 plan / driven (s) |
|---|--:|--:|--:|--:|
| ng_4wd_dti load | 3.619 | 1.309 | 62.2 (spins) | |
| ng_4wd_dti yaw | 3.619 | 1.303 | 4.1 | |
| ng_4wd_dti qp | 3.556 | 1.361 | 5.7 | 53.21 / 57.56, 4 cones |
| ng_4wd_amk load | 3.695 | 1.305 | 77.7 (spins) | |
| ng_4wd_amk yaw | 3.695 | 1.305 | 3.9 | |
| ng_4wd_amk qp | 3.634 | 1.352 | 5.5 | 53.37 / 57.53, 4 cones |

The DTI car is the faster on the bench and in the plan (0.08 s of accel, 0.16 s of plan; the
driven laps tie). Its F-MOT makes 31.6 N m to the DD5's 21 at the same 35 kW, and the VCU drives
DTIs already, not AMKs: it is big-sim's car. The `load` split (all the VCU has) spins on the
power-on sine steer; the DV plans don't drive that hard.

`kmslap torque-bench` scores every car x mode on a 75 m accel, the steady skidpad and a
power-on sine steer (body slip: does it spin), `-p key=value` for a controller setting,
`--inverters native|slip` through the inverter models. Nov 2026 (DTI cars; AMK alike):

| car / mode | accel (s) | skidpad (g) | sine steer: peak body slip (deg) |
|---|--:|--:|--:|
| 4wd_dti load | 3.605 | 1.334 | 88.6 (spins) |
| 4wd_dti yaw | 3.605 | 1.305 | 3.0 |
| 4wd_dti qp | 3.487 | 1.384 | 4.6 |
| awd_emrax_dti load | 3.659 | 1.297 | 37.4 (spins) |
| awd_emrax_dti yaw | 3.659 | 1.305 | 3.8 |
| awd_emrax_dti qp | 3.590 | 1.374 | 7.6 |

`kmslap report` (into `out/report/`; CI passes `--out report`) runs the headline sims and writes a drag race GIF
(rear wheels colored by slip), launch / final drive / robustness / controller-vs-truth /
system ID / gear ratio check / sensitivity ("what to measure next": seconds of accel time
each uncertain coefficient is worth) plots, a `summary.md` and a `metrics.json`. CI runs it on
every push: the tables and charts are on the run's summary page, and the GIF and plots are
in the `accel-report` artifact. On pull requests CI also runs the base branch's report and
posts `kmslap report-diff base/metrics.json report/metrics.json` as a PR comment
(accel times, robustness, system ID error, ... better / worse than base), updated on each push.

The Rerun viewer sends anonymous usage stats by default (features used, not your data);
`rerun analytics disable` turns that off.

## Running jobs on another machine

`kmslap/ops/remote.py` runs a command on another machine (default the desktop's WSL,
`desktop` on Tailscale) on exactly your working tree, and copies results back:

```sh
kmslap remote setup       # once: checks git + nix, clones, builds the env
kmslap remote run --fetch out/strategy -- kmslap strategy --regen
kmslap remote run --detach --fetch out/strategy -- kmslap strategy
kmslap remote log         # follow a detached job; then: fetch out/strategy
```

It snapshots tracked files including uncommitted edits (`git stash create`, your branch
and stash untouched), pushes that over SSH, checks it out there and runs it in
`nix develop` (`--uv` for `uv run`). Untracked files aren't sent. `--host` /
`$ACCEL_REMOTE_HOST` and `--dir` / `$ACCEL_REMOTE_DIR` pick another machine or clone.

The remote, once (Windows: WSL2 Ubuntu):

1. `wsl --install`, then in WSL: Tailscale (or use the Windows host's), an SSH server
   (`sudo apt install openssh-server && sudo service ssh start`), git, and Nix with
   flakes (e.g. the Determinate Systems installer).
2. From this machine: `ssh-copy-id <host>` so SSH works without a password (the tool
   runs SSH non-interactively), then `kmslap remote setup`.

Parallel jobs (`kmslap strategy`, Monte Carlo) use all the remote's cores
(`--workers`).

**Both machines at once:** `kmslap/ops/cluster.py` spreads independent tasks over this
machine and remotes: a task queue here (stdlib `multiprocessing.managers`), one worker
per core on each machine pulling from it (faster machines take more), remotes reached
through an SSH reverse tunnel with the working tree pushed as above. In a terminal it
shows a live dashboard (per-core load per machine, each worker's task and elapsed time,
progress, throughput, ETA); `save_timeline()` plots every task on every worker and the
CPU load.

```sh
kmslap strategy --regen --remote user@desktop
kmslap cluster selftest --remote user@desktop   # try the dashboard
kmslap bench single|parallel|cluster                          # benchmarks: out/bench/
```

Benchmarks (Nov 2026): the laptop (Ryzen 5 7640U, 12 threads) runs single sims ~25%
faster than the desktop's WSL (Ryzen 7 5800XT, 16 threads); in parallel they're even,
1.33 vs 1.28 strategy evaluations/s; the cluster ran both at 2.41/s, 93% of their sum
(the rest is start-up and the last tasks finishing).

## Validation against car data

`kmslap/validation/` checks the models against the team's logs:

- `compare.py`: KS5e launches and an OptimumLap run against the accel sim (`accel_sim.ipynb`).
- `dyno.py` (`kmslap dyno`): dyno pulls (`cardata/dyno/`) against the inverter log of the
  same pull, aligned by speed, and against the motor model. On the KS6e 2023 pull the
  DC → wheels efficiency is 0.875 measured vs 0.870 from the model (motor map × inverter
  × driveline), the fitted roller radius at FD 3.0 is the sim's 0.229 m, and the inverter's
  torque feedback is within 5% of the dyno's. The 2024 228HV pull, on a pack sagging to
  ~176 V, is 16% less efficient than the map: deep field weakening the map doesn't cover.
- `pack_thermal.py` (`kmslap pack-temps`): the KS6e accumulator tests as top-down cell
  heatmaps (GIF) and the sim's lumped pack thermal model fitted to them (0.4 K RMS without
  fans: R ~1.3x the datasheet's, hA ~11.5 W/K for that pack; the with-fans test never
  cools down, so its hA isn't identified).

- `aero.py` (`kmslap aero`): the KS7e aero tests of 6 July 2024 (`cardata/aero/`), with and
  without the package. Downforce from the shock pots, calibrated in newtons from load
  transfer (no spring rates needed): ClA 1.69 with aero (45% front), ~0 without, so the
  package is ~1.7 (58% front). Drag from coast-downs: the package adds CdA ~0.4; the
  absolute CdA (~1.2-1.45 with aero) depends on separating it from rolling / driveline drag
  over 7-13 m/s, so it's soft. Speeds only reached 19 m/s; no DRS test. `Car()` uses
  these: ClA 1.69, 45% front, CdA 1.30 (they replaced placeholders of ClA 5.0, CdA 2.08).

`legacy/README.md` reviews the old notebooks and scripts and indexes the team log
archive for what to validate next.

## Car data to collect

TODO: everything the sim uses that hasn't been measured on the current car. Values in
`kmslap/car/params.py` (`Car`), `kmslap/car/powertrain.py` (`Pack`, motor) and `kmslap/vcu/firmware.py`
(sensors) are marked ESTIMATE / PLACEHOLDER / VERIFY in the code; `kmslap report`'s
"what to measure next" ranks how much each matters for accel time.

- **Aero:** closed wing measured on the 2024 package (`kmslap aero`) and applied: ClA 1.69,
  45% front, CdA 1.30 (soft: 1.2-1.45). Still wanted: the DRS-open values (estimated
  1.22 / 62% front / 1.14 from a typical rear-wing share and published DRS losses; with
  them DRS doesn't pay in the endurance tuning, so measuring them decides DRS), faster
  coast-downs for the absolute CdA, and a check above 19 m/s. For DRS: a with / without
  DRS run like the 2024 aero tests (`kmslap aero` takes the same signals), and the
  actuator travel time. DRS-loss sources: [Monash](https://people.eng.unimelb.edu.au/imarusic/proceedings/19/387.pdf),
  [Princeton](https://theses-dissertations.princeton.edu/entities/publication/d8f28794-2ba5-4118-a56a-78053fdba607/full).
- **Mass properties:** mass with driver, CG height, weight distribution, yaw inertia,
  wheel and driveline inertias, motor rotor inertia (EMRAX datasheet, VERIFY).
- **Geometry:** front/rear track, steering ratio and maximum steering angle,
  loaded tire radius.
- **Suspension:** roll stiffness distribution, pitch/roll response times.
- **Diff:** Drexler preload and ramp angles (locking factors, drive and coast).
- **Brakes:** bias and maximum brake torque.
- **Tires:** road grip scale vs the TTC fit (0.6 now), relaxation lengths.
- **Pack:** COSMX cell open-circuit voltage curve (the repo's is adjusted from LG HE2,
  not measured, and tops out at 4.2 V where the datasheet allows 4.28), heat capacity,
  pack-to-ambient heat transfer (no cooling), resistance vs temperature and current (the
  sim uses the datasheet's 1.5 mOhm high-rate DCIR; it's up to 5 mOhm at low rates), the
  BMS's actual limits (the sim uses the datasheet's continuous ratings: 149.5 A
  discharge, 65 A charge, 3.0-4.28 V; the 2 s peaks aren't modeled). Datasheet values are
  in `datasheets/cosmx_95b0d0hd.toml`.
- **Powertrain:** inverter torque response, driveline efficiency, rolling resistance,
  inverter efficiency (regen uses 0.97), whether the inverter regens in field
  weakening, the inverter's torque limit (240 Nm in the sim; the EMRAX 228 datasheet
  allows 240 for a few seconds). The motor efficiency map is digitized from the EMRAX
  datasheet (motoring; assumed the same generating); outside its 86% contour it's a
  fitted loss model.
- **Sensors / CAN:** VectorNav breakout send rates and latency; INS status on CAN; the
  VCU will need the DRS wing state too (its grip model depends on the downforce).

## Repo layout

| Path | What |
|---|---|
| `kmslap/` | the package (see the table at the top) |
| `controller/` | VCU launch/traction controller (C++), Makefile for sim and Teensy builds |
| `out/` | what the commands make, gitignored: one folder per command (`out/report/`, `out/race/`, `out/birdseye/`, ...; a command's `--out` writes elsewhere), and the saved laps `kmslap race` races (`out/laps/<track>/`). Each command prints `output: <path>` as it starts |
| `build/` | caches, gitignored and safe to delete: compiled CasADi models, grip envelopes, lap plans, racing lines, tire tables |
| `tests/` | pytest suite |
| `accel_sim.ipynb` | main accel notebook |
| `tracks/` | tracks (GeoJSON): the FSAE Michigan 2026 EV endurance line, the Assetto Corsa Michigan cone course |
| `datasheets/` | COSMX cell (image + `cosmx_95b0d0hd.toml`, read by `Pack`), EMRAX 228 PDF, its efficiency map digitized to CSV (`extract_emrax_efficiency.py`, with a check overlay) |
| `cardata/`, `olapsims/` | logged car data (KS5e launches, KS6e accumulator tests, dyno pulls in `cardata/dyno/`, 2024 aero tests in `cardata/aero/`), the logger's format for simulated logs (`cardata/mcap/`), OptimumLap export |
| `legacy/` | older log analysis, motor curve, battery and wiring notebooks and scripts (many read logs from paths that aren't in the repo); to review for what's worth bringing back |
| `pyproject.toml`, `uv.lock` | Python dependencies and their lock (uv) |
| `flake.nix`, `flake.lock` | Nix dev shell: builds the env from `uv.lock` via uv2nix, plus compilers and the Rerun viewer |
