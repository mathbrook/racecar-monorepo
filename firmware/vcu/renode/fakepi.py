"""The Raspberry Pi on the DAQ bus, as far as the VCU sees it: a torque
ceiling (pi_torque_command), sealed with the rolling counter and CRC the VCU
checks by protocols/can's Python API, and the VCU's vcu_pi_status read back.

It answers each vcu_pi_status (100 Hz of the VCU's time) with a command,
like a controller working off the VCU's data, rather than sending by the
host's clock: every frame from the host costs Renode several ms of wall
time (renode/README.md), so 100 Hz of host time would slow the emulation
to a crawl and make the Pi look slow to the VCU.
"""
from __future__ import annotations

import threading
import time

import can
import ksu_can

from fakecar import car

LOCAL, PI = 0, 1  # vcu_pi_mode


class FakePi:
    def __init__(self, channel="vcan_daq"):
        self.bus = can.Bus(interface="socketcan", channel=channel)
        self.ceiling_nm = 240.0
        self.engage = True
        self.talking = False
        self.corrupt_next = False  # one frame with a wrong checksum
        self.status: dict = {}
        self.status_at = 0.0
        self._command = ksu_can.Tx(car()["pi_torque_command"])
        self._stop = threading.Event()
        self._threads = [threading.Thread(target=self._listen, daemon=True)]
        for t in self._threads:
            t.start()

    def close(self):
        self._stop.set()
        for t in self._threads:
            t.join(timeout=2)
        self.bus.shutdown()

    def _send(self):
        self._command.values = {"pi_torque_ceiling": self.ceiling_nm, "pi_engage": int(self.engage)}
        frame = self._command.frame()
        if self.corrupt_next:
            self.corrupt_next = False
            frame.data[7] ^= 0xFF
        self.bus.send(frame)

    def _listen(self):
        status = car()["vcu_pi_status"]
        while not self._stop.is_set():
            m = self.bus.recv(timeout=0.2)
            if m is not None and m.arbitration_id == status.id:
                self.status = status.decode(m.data) or {}
                self.status_at = time.monotonic()
                if self.talking:
                    self._send()

    def wait_mode(self, mode: int, timeout: float) -> bool:
        """Wait for a status, sent after this was called, saying `mode`"""
        since, deadline = time.monotonic(), time.monotonic() + timeout
        while time.monotonic() < deadline:
            if self.status_at > since and self.status.get("vcu_pi_mode") == mode:
                return True
            time.sleep(0.02)
        return False
