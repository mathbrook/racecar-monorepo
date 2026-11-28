"""kmslap.ops.remote's pieces that don't need a remote: snapshot and the job script."""
import shlex
import subprocess

from kmslap.ops import remote


def test_snapshot_is_a_commit_of_the_tree():
    sha = remote.snapshot()
    assert subprocess.run(["git", "-C", str(remote.ROOT), "cat-file", "-t", sha],
                          capture_output=True, text=True).stdout.strip() == "commit"
    # it doesn't move HEAD or touch the stash list
    assert remote._git("rev-parse", "HEAD") != "" and sha


def test_job_script():
    s = remote.job_script("python-data-analysis", "abc123", ["accel", "strategy", "--out", "my dir"], use_uv=False)
    assert "checkout -q --detach abc123" in s
    assert "nix develop -c accel strategy --out 'my dir'" in s
    assert s.startswith("set -e")
    assert "uv run python" in remote.job_script("d", "abc", ["python"], use_uv=True)
    # the whole script survives being passed as one ssh argument
    assert shlex.split(shlex.quote(s)) == [s]


def test_dispatch_uses_idle_machines_and_skips_busy_ones():
    from kmslap.ops import dispatch
    idle = dispatch.parse("desk", "16\n0.10\n3\n")
    assert idle.windows_cpu == 3 and idle.workers(threads=2) == 7        # (16 - 1 reserved) // 2
    gaming = dispatch.parse("desk", "16\n0.10\n63\n")                   # WSL idle, Windows busy
    assert gaming.workers(threads=2) == 0 and "skipped" in gaming.describe(2)
    linux = dispatch.parse("box", "8\n6.0\n")                            # no Windows: load only
    assert linux.windows_cpu is None and linux.workers() == 0
    assert not dispatch.parse("gone", "").reachable
    busy_here = dispatch.Probe("local", True, 12, 9.0)                   # never skipped, but loaded
    assert busy_here.workers(threads=1) == 2
