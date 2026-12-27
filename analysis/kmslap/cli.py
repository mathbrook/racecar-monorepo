"""The `kmslap` command: every tool in this package as a subcommand, with tab completion.

    kmslap --install-completion     # once, for your shell (zsh / bash / fish)
    kmslap --help                   # or `kmslap <command> --help`

Installed by `uv sync` (non-Nix) or present in the Nix dev shell (editable install).
`python -m kmslap ...` is the same command.

Commands import what they need only when they run, so completion stays fast.
"""
import json
import shutil
import subprocess
from enum import Enum
from typing import Annotated, Optional

import typer

from kmslap import dirs  # light: pathlib only
from kmslap.ops import remote as _remote_defaults  # light: stdlib only

app = typer.Typer(no_args_is_help=True, rich_markup_mode="rich", add_completion=True,
                  help="FSAE sims: accel, the VCU controller, endurance, strategy tuning, and "
                       "running them on other machines.")
remote_app = typer.Typer(no_args_is_help=True, help="Run jobs on another machine (ops.remote).")
cluster_app = typer.Typer(no_args_is_help=True, help="Spread jobs over machines (ops.cluster).")
app.add_typer(remote_app, name="remote")
app.add_typer(cluster_app, name="cluster")
from kmslap.accumulator.cli import app as _accumulator_app  # noqa: E402  light: typer only
app.add_typer(_accumulator_app, name="accumulator")
from kmslap.chassis.cli import app as _chassis_app  # noqa: E402  light: typer only
app.add_typer(_chassis_app, name="chassis")

Out = Annotated[Optional[str], typer.Option(help="where to write (default: out/<command>/ in the repo)")]


def _into(path):
    """Say where a command's output goes, before it starts."""
    try:
        shown = path.relative_to(dirs.REPO)
    except ValueError:
        shown = path
    print(f"output: {shown}")
    return path


# --- choices (listed here so completion doesn't import the model; tests check them) ---

class Motor(str, Enum):
    m208HV = "208HV"
    m208MV = "208MV"
    m228HV = "228HV"
    m228MV = "228MV"


class PackName(str, Enum):
    cosmx300v = "cosmx300v"
    cosmx400v = "cosmx400v"
    cosmx600v = "cosmx600v"
    energus250v = "energus250v"
    energus300v = "energus300v"


class Tire(str, Enum):
    lc0 = "lc0"
    curve = "curve"


class DvProfile(str, Enum):
    conservative = "conservative"
    fast = "fast"


class TrackName(str, Enum):
    michigan2026 = "michigan2026"
    ac18 = "ac18"


# car/drivetrain.VARIANTS and vcu/torque_control.MODES, here so the CLI stays light
Drivetrain = Enum("Drivetrain", {k: k for k in ("rwd_emrax", "awd_emrax_dti", "awd_emrax_amk", "4wd_dti",
                                                "4wd_amk", "ng_4wd_dti", "ng_4wd_amk")}, type=str)
TorqueMode = Enum("TorqueMode", {k: k for k in ("fixed", "load", "yaw", "qp", "qp_lc")}, type=str)


class Lateral(str, Enum):
    pid = "pid"
    lqr = "lqr"


class Bench(str, Enum):
    single = "single"
    parallel = "parallel"
    cluster = "cluster"


def complete_hosts(incomplete: str) -> list[str]:
    """Online Tailscale machines (and the default remote host) for --remote / --host."""
    hosts = [_remote_defaults.DEFAULT_HOST]
    if shutil.which("tailscale"):
        try:
            status = json.loads(subprocess.run(["tailscale", "status", "--json"], capture_output=True,
                                               text=True, timeout=2).stdout)
            for peer in (status.get("Peer") or {}).values():
                if peer.get("Online"):
                    hosts.append(peer.get("DNSName", "").split(".")[0] or peer.get("HostName", ""))
        except (subprocess.SubprocessError, json.JSONDecodeError, OSError):
            pass
    user = _remote_defaults.DEFAULT_HOST.split("@")[0] + "@" if "@" in _remote_defaults.DEFAULT_HOST else ""
    out = []
    for h in hosts:
        for cand in (h, f"{user}{h}" if user and "@" not in h else h):
            if cand and cand.startswith(incomplete) and cand not in out:
                out.append(cand)
    return out


Remote = Annotated[list[str], typer.Option("--remote", "-r", autocompletion=complete_hosts,
                                           help="also run on this machine (repeatable)")]
Workers = Annotated[Optional[int], typer.Option(help="workers here (default: all cores)")]
Host = Annotated[str, typer.Option(autocompletion=complete_hosts, help="user@host to run on")]
Dir = Annotated[str, typer.Option("--dir", help="the remote clone, relative to its $HOME")]


# --- sims ---------------------------------------------------------------------------

@app.command()
def accel(fd: Annotated[Optional[list[float]], typer.Argument(help="final drive(s)", show_default="Car's, 4.18")] = None,
        motor: Motor = Motor.m228HV, pack: PackName = PackName.cosmx600v, tire: Tire = Tire.lc0,
        mu: Annotated[float, typer.Option(help="peak mu for --tire curve")] = 1.4,
        mass: Annotated[Optional[float], typer.Option(help="kg (default: Car's)")] = None,
        plot: Annotated[Optional[str], typer.Option(help="save time traces (PNG)")] = None):
    """Accel event: ideal TC vs no TC vs TC, for each final drive."""
    from kmslap.car.params import Car
    from kmslap.events.accel_compare import run
    run(fd or [Car.final_drive], motor.value, pack.value, tire.value, mu,
        mass if mass is not None else Car.mass, plot)


@app.command()
def report(out: Out = None, plants: Annotated[int, typer.Option(help="Monte Carlo plants")] = 20):
    """Headline accel sims: drag race GIF, plots, summary.md, metrics.json (what CI runs)."""
    from kmslap.reporting.report import run
    run(_into(dirs.out("report", out)), plants)


@app.command("report-diff")
def report_diff(base: str, head: str, artifact_url: Optional[str] = None):
    """Compare two metrics.json files as markdown (the PR comment)."""
    from kmslap.reporting.report_diff import run
    run(base, head, artifact_url)


@app.command("junit-summary")
def junit_summary(xml: str, artifact_url: Optional[str] = None):
    """pytest's --junitxml results as a markdown table (the CI job summary)."""
    from kmslap.reporting.junit_summary import run
    run(xml, artifact_url)


@app.command()
def viz(save: Annotated[Optional[str], typer.Option(help="write this .rrd instead of opening the viewer")] = None,
        fd: float = 3.0,
        drivetrains: Annotated[bool, typer.Option(help="race the drivetrain variants instead")] = False):
    """3D drag race of no TC vs the VCU controllers (or the drivetrain variants) in Rerun."""
    from kmslap.reporting.viz import run
    run(save, fd, drivetrains)


@app.command()
def drive(out: Out = None):
    """Double-track demo: skidpad and a short course, plotted."""
    from kmslap.driving.drive import demo
    demo(_into(dirs.out("drive", out, "drive.png")))


@app.command()
def endurance(laps: int = 18, margin: Annotated[float, typer.Option(help="fraction of the grip envelope")] = 0.8,
              out: Out = None):
    """Endurance event: wing closed / open / DRS / lift-and-coast compared."""
    from kmslap.events.endurance import compare
    compare(laps, margin, _into(dirs.out("endurance", out, "endurance.png")))


@app.command("endurance-trackdrive")
def endurance_trackdrive(drivetrain: Annotated[Drivetrain, typer.Option("--drivetrain", "-d")] = Drivetrain.rwd_emrax,
                         laps: Annotated[Optional[int], typer.Option(help="default: about 22 km of ac18 (19)")] = None,
                         soc: Annotated[float, typer.Option(help="the pack's charge at the start (D.13.2.2: full)")] = 1.0,
                         regen: Annotated[bool, typer.Option(help="the stack's braking, regen first on the hub "
                                                                  "motors (#557); --no-regen: hydraulics only")] = True,
                         out: Out = None):
    """big-sim's driverless endurance mission predicted: the trackdrive plan for ~22 km, one stint
    (no driver change), energy, SOC, pack temperature and each lap (endurance_trackdrive.json)."""
    import json
    from pathlib import Path
    from kmslap.events.endurance import trackdrive_endurance
    res = trackdrive_endurance(drivetrain.value, laps, soc, regen=regen)
    s = res.summary
    for k, v in s.items():
        if not isinstance(v, list):
            print(f"  {k}: {v:.4g}" if isinstance(v, float) else f"  {k}: {v}")
    for n, (t, e, r) in enumerate(zip(s["lap_times_s"], s["lap_energy_kwh"], s["lap_regen_kwh"]), 1):
        print(f"  lap {n}: {t:.2f} s, {e:.4f} kWh net, {r:.4f} kWh back by regen")
    path = Path(_into(dirs.out("endurance-trackdrive", out))) / f"endurance_trackdrive_{drivetrain.value}.json"
    path.write_text(json.dumps(s, indent=1))
    print(f"  {path}")


@app.command()
def laptime(track: Annotated[TrackName, typer.Argument(help="michigan2026: the traced 2026 line, 4.5 m wide; "
                                                             "ac18: the Assetto Corsa cone course")] = TrackName.michigan2026,
            grip: Annotated[float, typer.Option(help="fraction of the tires' grip the plan uses")] = 0.85,
            margin: Annotated[float, typer.Option(help="m kept between the car's side and the edge / cones")] = 0.15,
            step: Annotated[float, typer.Option(help="m between the solver's nodes")] = 2.0,
            label: Annotated[Optional[str], typer.Option(help="name of the saved lap")] = None,
            width: Annotated[Optional[float], typer.Option(help="track width, m (michigan2026: a line only)")] = None,
            drivetrain: Annotated[Drivetrain, typer.Option(help="car/drivetrain.py variant")] = "rwd_emrax",
            torque_mode: Annotated[TorqueMode, typer.Option(help="hub cars: the torque controller's mode")] = "qp",
            inverters: Annotated[bool, typer.Option(help="hub cars: through the inverters' command models")] = False,
            regen_travel: Annotated[Optional[float], typer.Option(
                help="brake pedal travel that's regen only, then hydraulics (FSAE T.3.2.4: <= 0.9); "
                     "0: no regen. Default: 0.9 with hub motors, 0 for the rear-drive car")] = None,
            soc: Annotated[float, typer.Option(help="pack state of charge the lap is driven at "
                                                    "(a full pack takes little regen)")] = 1.0,
            power: Annotated[float, typer.Option(help="kW the accumulator may deliver (FSAE: 80; more is a what-if)")] = 80.0,
            lateral: Annotated[Lateral, typer.Option(help="the driver's lateral feedback: pid, or lqr (speed-scheduled)")] = "pid",
            verbose: bool = False):
    """Minimum-time racing line (double track, ~5-7 min, cached), driven, scored, lap saved."""
    from kmslap.events.laptime import run
    run(track.value, grip, margin, step, label, verbose, width, drivetrain.value, torque_mode.value, inverters,
        regen_travel, soc, power, lateral.value)


@app.command()
def race(track: Annotated[TrackName, typer.Argument()] = TrackName.michigan2026,
         label: Annotated[list[str], typer.Option(help="only these saved laps (repeatable)")] = [],
         match: Annotated[Optional[str], typer.Option(help="only the saved laps whose name contains this")] = None,
         out: Annotated[Optional[str], typer.Option(help=".gif, or .mp4 (smaller, faster); "
                                                         "default out/race/<track>.mp4")] = None,
         speedup: Annotated[float, typer.Option(help="playback speed")] = 4.0,
         rerun: Annotated[bool, typer.Option("--rerun", help="3D in the Rerun viewer instead")] = False,
         save: Annotated[Optional[str], typer.Option(help="with --rerun: write this .rrd, don't open")] = None):
    """Race the laps saved on a track (kmslap laptime, ...) against each other: a video, or 3D in Rerun."""
    from kmslap.events.track import TRACK_NAMES
    from kmslap.reporting import birdseye, runs
    laps = runs.load_laps(track.value, label or None)
    if match:
        laps = {k: v for k, v in laps.items() if match in k}
    if not laps:
        raise typer.BadParameter(f"no saved laps for {track.value} (run kmslap laptime {track.value})")
    t = TRACK_NAMES[track.value]()
    for name, d in laps.items():
        print(f"{name:52s} {d.attrs['lap_time']:6.2f} s  {d.attrs.get('penalties', '')}")
    if rerun:
        from kmslap.reporting.race3d import show
        print(f"wrote {show(laps, t, save)}")
        return
    out = _into(dirs.out("race", out, f"{track.value}.mp4"))
    birdseye.lap_gif(laps, track=t, out=str(out), speedup=speedup, title=f"{t.name}: flying laps ({len(laps)})")
    print(f"wrote {out}")


@app.command()
def mcap(track: Annotated[TrackName, typer.Argument()] = TrackName.ac18,
         laps: int = 2, grip: float = 0.85,
         margin: Annotated[float, typer.Option(help="m kept between the car's side and the edge / cones")] = 0.35,
         step: Annotated[float, typer.Option(help="m between the solver's nodes (coned tracks want 1)")] = 2.0,
         width: Annotated[Optional[float], typer.Option(help="track width, m (michigan2026)")] = None,
         out: Out = None,
         start: Annotated[Optional[str], typer.Option(help="log start time, ISO (default now)")] = None,
         drivetrain: Annotated[Drivetrain, typer.Option(help="car/drivetrain.py variant: hub motor cars log their "
                                                             "inverters in their vehicle's DBC")] = "rwd_emrax",
         soc: Annotated[float, typer.Option(help="pack state of charge")] = 1.0,
         power: Annotated[float, typer.Option(help="kW the accumulator may deliver (FSAE: 80; more is a what-if)")] = 80.0,
         lateral: Annotated[Lateral, typer.Option(help="the driver's lateral feedback: pid, or lqr (speed-scheduled)")] = "pid"):
    """A simulated log in the car logger's MCAP format (same topics / schemas), for Foxglove."""
    from kmslap.reporting.mcap_log import run
    name = (track.value + ("" if drivetrain.value == "rwd_emrax" else f"_{drivetrain.value}")
            + ("" if power == 80.0 else f"_{power:g}kw"))
    run(track.value, laps, grip, margin, step, width=width, out=str(_into(dirs.out("mcap", out, f"{name}.mcap"))),
        start=start, drivetrain=drivetrain.value, soc=soc, power=power, lateral=lateral.value)


class PackBackend(str, Enum):
    sim = "sim"
    virtual_cell = "virtual-cell"
    can = "can"


@app.command()
def hil(track: Annotated[TrackName, typer.Argument()] = TrackName.ac18,
        pack: Annotated[PackBackend, typer.Option(help="sim: the model's pack; virtual-cell: the rig emulator; "
                                                       "can: the real rig")] = PackBackend.sim,
        laps: int = 2, grip: float = 0.85,
        margin: Annotated[float, typer.Option(help="m kept between the car's side and the edge / cones")] = 0.35,
        regen: bool = True,
        realtime: Annotated[bool, typer.Option(help="pace to the wall clock (always, with a cell in the loop)")] = True,
        port: int = 8765, out: Out = None,
        can_interface: Annotated[str, typer.Option(help="python-can interface for --pack can")] = "socketcan",
        can_channel: str = "can0",
        autostart: Annotated[bool, typer.Option(help="start a run right away, without Foxglove's Start")] = False,
        once: Annotated[bool, typer.Option(help="exit after one run")] = False):
    """The lap sim with its battery in the loop (a real cell on the rig, or stand-ins), live in Foxglove."""
    from kmslap.hil.runner import HilRunner
    r = HilRunner(track.value, pack.value, laps=laps, grip=grip, margin=margin, regen=regen,
                  realtime=realtime or pack.value != "sim", port=port, out=str(dirs.out("hil", out)),
                  can_interface=can_interface, can_channel=can_channel)
    r.serve(autostart=autostart, once=once)


@app.command("power-sweep")
def power_sweep(track: Annotated[TrackName, typer.Argument()] = TrackName.michigan2026,
                drivetrain: Annotated[list[Drivetrain], typer.Option("--drivetrain", "-d",
                                                                     help="variants (repeatable)")] = [],
                power: Annotated[list[float], typer.Option("--power", "-p", help="kW limits (repeatable)")] = [],
                grip: Annotated[list[float], typer.Option("--grip", "-g", help="plan grips (repeatable; "
                                                          "several: contour plots too)")] = [],
                margin: Annotated[float, typer.Option(help="m kept between the car's side and the edge / cones")] = 0.15,
                step: Annotated[float, typer.Option(help="m between the solver's nodes")] = 2.0,
                soc: Annotated[float, typer.Option(help="pack state of charge")] = 1.0,
                remote: Remote = [],
                local_only: Annotated[bool, typer.Option("--local-only", help="don't use other machines")] = False,
                threads: Annotated[int, typer.Option(help="OMP threads per solve")] = 2,
                out: Out = None):
    """Planned lap time vs the power limit (and grip) per drivetrain: CSV, line and contour
    plots. Each power step starts from the one below (~5-15 min a plan, cached). The
    solves spread over this machine and the remotes free now (ops.dispatch; default: the
    desktop)."""
    from kmslap.events.power_sweep import run
    run(track.value, [d.value for d in drivetrain] or ["rwd_emrax", "4wd_dti"],
        power or [80, 90, 100, 110, 120, 140], grip or [0.85], margin, step, soc,
        str(_into(dirs.out("power-sweep", out))), [] if local_only else (remote or None), threads)


@app.command("export-params")
def export_params(vehicle: Annotated[Optional[list[Drivetrain]], typer.Argument(help="variants (default: all)")] = None,
                  out: Out = None):
    """Vehicle parameters (TOML, with units and sources) and reference vectors (CSV) for
    the car's C++ in ksu_daq: vehicle_params/<vehicle>.toml, vectors/wheel_loads_<vehicle>.csv."""
    from kmslap.car.export import run
    run([v.value for v in vehicle or []], str(_into(dirs.out("export-params", out))))


@app.command("export-plant")
def export_plant(vehicle: Annotated[Optional[list[Drivetrain]], typer.Argument(help="variants (default: all)")] = None,
                 out: Out = None):
    """The double-track car model as CasADi-generated C for ksu_daq's plant node, with its
    vector layouts (JSON), parity vectors (CSV) and the tracks (centerline, cones)."""
    from kmslap.car.export_plant import run
    run([v.value for v in vehicle or []], str(_into(dirs.out("export-plant", out))))


@app.command("export-plan")
def export_plan(track: Annotated[TrackName, typer.Argument()] = TrackName.ac18,
                drivetrain: Annotated[Drivetrain, typer.Option("--drivetrain", "-d")] = Drivetrain.rwd_emrax,
                grip: Annotated[float, typer.Option(help="plan grip")] = 0.85,
                margin: Annotated[float, typer.Option(help="m kept between the car's side and the edge / cones")] = 0.25,
                step: Annotated[float, typer.Option(help="m between the solver's nodes")] = 1.0,
                lateral: Annotated[Optional[Lateral], typer.Option(help="the follower's lateral feedback "
                                                                   "(default: the track's best)")] = None,
                soc: Annotated[float, typer.Option(help="pack state of charge (hub cars plan with regen)")] = 1.0,
                out: Out = None):
    """A lap plan for a scripted driver in ksu_daq: the line, speeds and feedforward per
    0.5 m (CSV) and the follower's gains (JSON). Defaults: ac18's best (59.11 s, clean)."""
    from pathlib import Path
    from kmslap.car.export_plant import write_plan
    write_plan(track.value, drivetrain.value, grip, margin, step, Path(_into(dirs.out("export-plan", out))),
               lateral.value if lateral else None, soc)


@app.command("export-dv")
def export_dv(seed: Annotated[Optional[list[int]], typer.Option("--seed", help="an autocross course per seed "
                                                                 "(repeatable; default 1, 2, 3)")] = None,
              drivetrain: Annotated[Drivetrain, typer.Option("--drivetrain", "-d")] = Drivetrain.rwd_emrax,
              grip: Annotated[Optional[float], typer.Option(help="the plans' fraction of the tires' grip "
                                                            "(default: the profile's)")] = None,
              profile: Annotated[DvProfile, typer.Option(help="the plans' limits: conservative (grip 0.7, "
                                                         "6 m/s^2) or fast (the car's envelope with a margin, "
                                                         "plans/dv_*_<drivetrain>_fast)")] = DvProfile.conservative,
              out: Out = None):
    """The FSAE Driverless tracks for ksu_daq's plant and the stack's driver: acceleration
    and skidpad from the rules' layouts, the EBS test, generated autocross courses, each with its cones
    coloured and a plan to drive it (tracks/dv_*.json, plans/dv_*_<drivetrain>[_fast].{csv,json})."""
    from pathlib import Path
    from kmslap.car.export_plant import write_dv
    write_dv(seed or [1, 2, 3], drivetrain.value, grip, Path(_into(dirs.out("export-dv", out))), profile.value)


@app.command("export-trackdrive")
def export_trackdrive(drivetrain: Annotated[Drivetrain, typer.Option("--drivetrain", "-d")] = Drivetrain.rwd_emrax,
                      grip: Annotated[Optional[float], typer.Option(help="the plan's fraction of the tires' grip "
                                                                    "(default: the conservative DV plans' 0.7)")] = None,
                      out: Out = None):
    """The driverless trackdrive plan on ac18 (big-sim --mission trackdrive): the course's centreline
    as a loop, at the conservative DV plans' limits (plans/ac18_trackdrive_<drivetrain>.{csv,json})."""
    from pathlib import Path
    from kmslap.car.export_trackdrive import write_trackdrive
    write_trackdrive(drivetrain.value, Path(_into(dirs.out("export-trackdrive", out))), grip)


@app.command("export-endurance")
def export_endurance(drivetrain: Annotated[Drivetrain, typer.Option("--drivetrain", "-d")] = Drivetrain.rwd_emrax,
                     soc_end: Annotated[float, typer.Option(help="the SOC to finish with (the pack gives out "
                                                            "at ~0.05)")] = 0.15,
                     laps: Annotated[int, typer.Option(help="ac18's laps (19: D.12.2.1's ~22 km)")] = 19,
                     regen: Annotated[Optional[bool], typer.Option("--regen/--no-regen",
                                                                   help="regen first, #557 (default: the hub cars; rwd_emrax's "
                                                                        "rear regen is nil at this braking, #580)")] = None,
                     predict: Annotated[bool, typer.Option(help="then drive it in kmslap, every lap, open loop "
                                                           "(endurance_plan_<drivetrain>.json)")] = False,
                     out: Out = None):
    """The driverless endurance plan (big-sim --mission endurance, #575): trackdrive's line with its speeds
    the fastest within the pack's usable energy over the laps (mintime.solve_on_line), and what the stack's
    pacer works to (plans/ac18_endurance_<drivetrain>.{csv,json})."""
    import json
    from pathlib import Path
    from kmslap.car.export_trackdrive import endurance_plan, write_endurance
    where = Path(_into(dirs.out("export-endurance", out)))
    plan = endurance_plan(drivetrain.value, soc_end, laps, regen)
    write_endurance(drivetrain.value, where, plan=plan)
    if predict:
        from kmslap.events.endurance import trackdrive_endurance
        s = trackdrive_endurance(drivetrain.value, laps, regen=bool(plan.regen), plan=plan).summary
        for k in ("finished", "laps", "driving_time_s", "energy_kwh", "soc_end", "pack_temp_max_c", "fade_s"):
            print(f"  {k}: {s[k]:.4g}" if isinstance(s[k], float) else f"  {k}: {s[k]}")
        (where / f"endurance_plan_{drivetrain.value}.json").write_text(json.dumps(s, indent=1))


@app.command("torque-bench")
def torque_bench(car: Annotated[list[Drivetrain], typer.Option("--car", "-c", help="variants (repeatable)")] = [],
                 mode: Annotated[list[TorqueMode], typer.Option("--mode", "-m", help="modes (repeatable)")] = [],
                 param: Annotated[list[str], typer.Option("--param", "-p", help="controller key=value (repeatable)")] = [],
                 inverters: Annotated[Optional[str], typer.Option(help="native, or slip (AMK speed loop as TC)")] = None):
    """Benchmark the multi-motor torque controllers: accel, skidpad, a power-on sine steer."""
    import ast
    from kmslap.vcu import torque_bench as tb
    params = {k: ast.literal_eval(v) for k, v in (p.split("=", 1) for p in param)}
    tb.run([c.value for c in car] or tb.CARS, [m.value for m in mode] or tb.MODES, params, inverters=inverters)


@app.command()
def birdseye(out: Out = None, gif: Annotated[bool, typer.Option(help="also the lap GIF (~1 min)")] = True,
             drivetrains: Annotated[bool, typer.Option(help="the best preset on each drivetrain variant")] = False):
    """Endurance strategy presets (or drivetrain variants) racing a flying lap on Michigan 2026: GIF + speed map."""
    from kmslap.reporting.birdseye import run
    run(_into(dirs.out("birdseye", out)), gif=gif, drivetrains=drivetrains)


@app.command()
def strategy(out: Out = None, workers: Workers = None,
             regen: Annotated[bool, typer.Option(help="also search regen strategies")] = False,
             remote: Remote = [],
             soc_floor: Annotated[float, typer.Option(help="SOC reserve the event must end above")] = 0.10):
    """Tune pace, lift-and-coast, DRS (and regen) for the fastest finishing event."""
    from kmslap.strategy import run
    run(_into(dirs.out("strategy", out)), workers, regen, remote, soc_floor)


@app.command()
def bench(what: Bench, n: Annotated[int, typer.Option(help="strategy evaluations")] = 96,
          workers: Workers = None, remote: Remote = [], out: Out = None):
    """Benchmarks: single-thread timings, parallel throughput, or the cluster."""
    from kmslap.ops.bench import record
    record(what.value, n, workers, remote, _into(dirs.out("bench", out)))


@app.command()
def dyno(out: Out = None):
    """Dyno pulls vs the inverter logs and the motor model (validation.dyno)."""
    from kmslap.validation.dyno import run_all
    run_all(_into(dirs.out("dyno", out)))


@app.command()
def overpeak(out: Out = None):
    """Commands above the old 230 N m peak in the dyno logs vs the plant's model (validation.overpeak)."""
    from kmslap.validation.overpeak import run_all
    run_all(_into(dirs.out("overpeak", out)))


@app.command()
def aero(out: Out = None):
    """2024 aero tests: CdA from coast-downs, ClA and balance from shock pots (validation.aero)."""
    from kmslap.validation.aero import run
    run(_into(dirs.out("aero", out)))


@app.command("pack-temps")
def pack_temps(out: Out = None,
               gif: Annotated[bool, typer.Option(help="also render the top-down heatmap GIFs (~1 min)")] = True):
    """KS6e accumulator thermal tests: top-down heatmaps, lumped model fit (validation.pack_thermal)."""
    from kmslap.validation.pack_thermal import run
    run(_into(dirs.out("pack-temps", out)), gif)


# --- remote ---------------------------------------------------------------------------

@remote_app.command("setup")
def remote_setup(host: Host = _remote_defaults.DEFAULT_HOST, dir: Dir = _remote_defaults.DEFAULT_DIR):
    """Check git / nix there, clone, build the environment."""
    _remote_defaults.setup(host, dir)


@remote_app.command("run", context_settings={"allow_extra_args": True, "ignore_unknown_options": True})
def remote_run(ctx: typer.Context,
               fetch: Annotated[list[str], typer.Option(help="copy this path back afterwards (repeatable)")] = [],
               detach: Annotated[bool, typer.Option(help="start it and return; see `log` / `fetch`")] = False,
               uv: Annotated[bool, typer.Option(help="`uv run` instead of nix develop")] = False,
               host: Host = _remote_defaults.DEFAULT_HOST, dir: Dir = _remote_defaults.DEFAULT_DIR):
    """Run a command there on this working tree: kmslap remote run [opts] -- kmslap strategy ..."""
    _remote_defaults.run(host, dir, list(ctx.args), fetch, detach, uv)


@remote_app.command("fetch")
def remote_fetch(paths: list[str], host: Host = _remote_defaults.DEFAULT_HOST,
                 dir: Dir = _remote_defaults.DEFAULT_DIR):
    """Copy paths back from the remote clone."""
    _remote_defaults.fetch(host, dir, paths)


@remote_app.command("log")
def remote_log(host: Host = _remote_defaults.DEFAULT_HOST, dir: Dir = _remote_defaults.DEFAULT_DIR):
    """Follow a detached job's output."""
    _remote_defaults.log(host, dir)


# --- cluster --------------------------------------------------------------------------

@cluster_app.command("selftest")
def cluster_selftest(n: int = 60, remote: Remote = [], workers: Workers = None):
    """Sleep tasks across this machine and remotes, to try the live dashboard."""
    from kmslap.ops.cluster import selftest
    selftest(n, remote, workers)


@cluster_app.command("node", hidden=True)
def cluster_node(address: Annotated[str, typer.Option()], authkey: Annotated[str, typer.Option()],
                 name: Annotated[str, typer.Option()], workers: Annotated[int, typer.Option()],
                 threads: Annotated[int, typer.Option()] = 0):
    """(started by kmslap.ops.cluster) run workers against a coordinator."""
    from kmslap.ops.cluster import node
    node(address, bytes.fromhex(authkey), name, workers, threads)


def main():
    app(prog_name="kmslap")


if __name__ == "__main__":
    main()
