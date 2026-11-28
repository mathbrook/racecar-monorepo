"""Which machines a batch of solves should use, and how many workers on each: each one
is probed for how busy it is right now, instead of a fixed rule.

    from kmslap.ops import dispatch
    hosts = dispatch.choose(threads=2)        # {"local": 5, "user@desktop": 7}

A machine is free when its CPU use is below `busy` (default 25 %); a free machine gives
its idle cores (less one, for whoever is at it) to workers of `threads` cores each. A
busy or unreachable one gets none. On WSL (the desktop) Linux's load doesn't see
Windows programs (a game, a render), so Windows' own CPU use is asked too, through the
WSL interop.
"""
import os
import subprocess
from dataclasses import dataclass

from kmslap.ops import remote

POWERSHELL = "/mnt/c/Windows/System32/WindowsPowerShell/v1.0/powershell.exe"
# three 1 s samples of Windows' CPU use, averaged (one sample catches a spike)
_WINDOWS_CPU = ("$s = 1..3 | % { (Get-CimInstance Win32_Processor | Measure-Object -Property LoadPercentage "
                "-Average).Average; Start-Sleep -Milliseconds 700 }; ($s | Measure-Object -Average).Average")
_PROBE = ("nproc; cut -d' ' -f1 /proc/loadavg; "
          f"if [ -x {POWERSHELL} ] && [ -e /proc/sys/fs/binfmt_misc/WSLInterop ]; then "
          f"{POWERSHELL} -NoProfile -Command '{_WINDOWS_CPU}' 2>/dev/null | tr -d '\\r'; fi")


@dataclass
class Probe:
    host: str                       # "local", or an ssh host
    reachable: bool
    cores: int = 0
    load: float = 0.0               # 1-minute load average (Linux / WSL)
    windows_cpu: float | None = None   # % (WSL only)

    @property
    def usage(self) -> float:
        """The fraction of the machine in use: the larger of Linux's and Windows' view."""
        u = self.load / max(self.cores, 1)
        if self.windows_cpu is not None:
            u = max(u, self.windows_cpu / 100)
        return min(u, 1.0)

    def workers(self, threads: int = 1, busy: float = 0.25, reserve: int = 1) -> int:
        """Workers of `threads` cores this machine can take now (0: busy or unreachable).
        The local machine (the one asking: its user chose to run this) is never skipped
        as busy, but its load still takes cores off."""
        if not self.reachable or (self.host != "local" and self.usage >= busy):
            return 0
        idle = int(self.cores * (1 - self.usage)) - reserve
        return max(idle // max(threads, 1), 0)

    def describe(self, threads: int = 1, busy: float = 0.25) -> str:
        if not self.reachable:
            return f"{self.host}: unreachable"
        win = f", Windows CPU {self.windows_cpu:.0f} %" if self.windows_cpu is not None else ""
        n = self.workers(threads, busy)
        verdict = f"{n} workers x {threads} threads" if n else f"in use (>= {busy:.0%}): skipped"
        return f"{self.host}: {self.cores} cores, load {self.load:.1f}{win} -> {verdict}"


def parse(host: str, text: str) -> Probe:
    """A Probe from _PROBE's output: cores, load, then Windows' CPU % if asked."""
    lines = [x.strip() for x in text.splitlines() if x.strip()]
    try:
        cores, load = int(lines[0]), float(lines[1])
    except (IndexError, ValueError):
        return Probe(host, False)
    win = None
    if len(lines) > 2:
        try:
            win = float(lines[2])
        except ValueError:
            pass
    return Probe(host, True, cores, load, win)


def probe(host: str, timeout: float = 20.0) -> Probe:
    """How busy `host` is ("local": this machine)."""
    try:
        if host == "local":
            return Probe("local", True, os.cpu_count() or 1, os.getloadavg()[0])
        out = subprocess.run(remote.ssh_command(host, _PROBE), capture_output=True, text=True, timeout=timeout)
    except (subprocess.TimeoutExpired, OSError):
        return Probe(host, False)
    return parse(host, out.stdout) if out.returncode == 0 else Probe(host, False)


def choose(hosts=(remote.DEFAULT_HOST,), threads: int = 1, busy: float = 0.25, local: bool = True,
           verbose: bool = True) -> dict[str, int]:
    """{host: workers} for the machines free now ("local" is this one), probed in turn."""
    probes = ([probe("local")] if local else []) + [probe(h) for h in hosts]
    if verbose:
        for p in probes:
            print("  " + p.describe(threads, busy))
    return {p.host: p.workers(threads, busy) for p in probes if p.workers(threads, busy)}
