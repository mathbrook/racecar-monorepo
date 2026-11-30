"""The car's CAN messages from Python: the same codec and runtime as the C++ one
(codec/ksu_can_core.hpp), for the tools, tests and the SIL and Renode fakes.

    car = ksu_can.load(codec / "rwd_emrax")      # a codec output's car: car.dbc, runtime.json
    m = car["pi_torque_command"]
    data = m.encode({"pi_torque_ceiling": 120.0, "pi_engage": 1})
    m.decode(data)                                # {"pi_torque_ceiling": 120.0, ...}

    tx = ksu_can.Tx(m)                            # its schedule (every), counter and CRC
    tx.values["pi_engage"] = 1
    if tx.due(now_ms):
        bus.send(tx.frame())

    rx = ksu_can.Rx(car["vcu_pi_status"])         # CRC, counter, stale_after
    rx.on_frame(data, now_ms) is ksu_can.Status.OK and rx.fresh(now_ms)

The behaviour is the C++ core's, and the same test vectors check both:
- physical -> raw: (value - offset) / scale, rounded to nearest (halves away from 0), then
  saturated to the field's bits. NaN encodes as 0; a signal not given encodes as 0.
- raw -> physical: raw * scale + offset, sign-extended for a signed signal; an integer for a
  signal with scale 1 and a whole offset.
- a protected message's CRC is CRC-8 SAE J1850 over its ID (2 bytes, little-endian) and
  every byte of the frame but the CRC's own.

The DBC gives the layout (cantools reads it); runtime.json beside it gives what the DBC
can't: every, stale_after and protect, from the spec (gen_tool/codec.py writes it).
"""
from __future__ import annotations

import enum
import json
import math
from pathlib import Path

import cantools

__all__ = ["Car", "Message", "Rx", "Status", "Tx", "crc8_j1850", "load"]


def crc8_j1850(data: bytes, crc: int = 0xFF) -> int:
    """CRC-8 SAE J1850 (AUTOSAR's CRC8): poly 0x1D, init 0xFF, final xor 0xFF"""
    for byte in data:
        crc ^= byte
        for _ in range(8):
            crc = (crc << 1 ^ 0x1D if crc & 0x80 else crc << 1) & 0xFF
    return crc ^ 0xFF


def _round(x: float) -> float:
    """To nearest, halves away from 0 (C's round), not Python's to even. Not floor(|x| + 0.5):
    that addition rounds, so 0.49999999999999994 would come out 1"""
    a = abs(x)
    if math.isinf(a) or a >= 2.0 ** 52:  # already whole
        return x
    f = math.floor(a)
    return math.copysign(f + 1 if a - f >= 0.5 else f, x)  # a - f is exact


def _positions(s) -> list[tuple[int, int]]:
    """(byte, bit) of each of a signal's bits, LSB first for little-endian, MSB first for big"""
    if s.byte_order == "little_endian":
        return [((s.start + i) // 8, (s.start + i) % 8) for i in range(s.length)]
    out, pos = [], s.start
    for _ in range(s.length):
        out.append((pos // 8, pos % 8))
        pos = pos + 15 if pos % 8 == 0 else pos - 1
    return out


class Message:
    """One message of a car: its layout (the DBC's) and its runtime (the spec's)."""

    def __init__(self, db_message, runtime: dict | None = None):
        rt = runtime or {}
        self.db = db_message
        self.name: str = db_message.name
        self.id: int = db_message.frame_id
        self.extended: bool = db_message.is_extended_frame
        self.length: int = db_message.length
        self.every_ms: int = rt.get("every_ms", 0)              # 0: not on a schedule
        self.stale_after_ms: int = rt.get("stale_after_ms", 0)  # 0: never stale
        self.crc_signal: str | None = rt.get("crc8")
        self.counter_signal: str | None = rt.get("counter")
        self.max_lost: int = rt.get("max_lost", 2)  # the receiver's rules, if it's protected
        self.confirm: int = rt.get("confirm", 1)
        self.signals = {s.name: s for s in db_message.signals}
        self._mux = next((s for s in db_message.signals if s.is_multiplexer), None)

    def __repr__(self):
        return f"<Message {self.name} 0x{self.id:X}>"

    @property
    def protected(self) -> bool:
        return self.crc_signal is not None and self.counter_signal is not None

    @staticmethod
    def exact(s) -> bool:
        """Whether a signal's values are integers (scale 1, a whole offset)"""
        return s.scale == 1 and float(s.offset).is_integer()

    @staticmethod
    def _raw_range(s) -> tuple[int, int]:
        if s.is_signed:
            return -(2 ** (s.length - 1)), 2 ** (s.length - 1) - 1
        return 0, 2 ** s.length - 1

    def _raw(self, s, value) -> int:
        lo, hi = self._raw_range(s)
        if self.exact(s) and isinstance(value, (bool, int)):
            raw = int(value) - int(s.offset)
        else:
            value = float(value)
            if math.isnan(value):
                return 0
            raw = _round((value - s.offset) / s.scale)
            if math.isinf(raw):
                return hi if raw > 0 else lo
            raw = int(raw)
        return min(max(raw, lo), hi)

    def _present(self, s, mux_value: int | None) -> bool:
        return not s.multiplexer_ids or mux_value in s.multiplexer_ids

    def encode(self, values: dict | None = None) -> bytes:
        """The frame for these values (by signal name; any not given are 0). A multiplexed
        message carries its multiplexer value's signals only. Not sealed: Tx, or seal()"""
        values = values or {}
        unknown = set(values) - set(self.signals)
        if unknown:
            raise KeyError(f"{self.name} has no signal {', '.join(sorted(unknown))}")
        raws = {n: self._raw(s, values.get(n, 0)) for n, s in self.signals.items()}
        mux_value = raws[self._mux.name] if self._mux else None
        raws = {n: r for n, r in raws.items() if self._present(self.signals[n], mux_value)}
        data = self.db.encode(raws, scaling=False, padding=False, strict=False)
        return bytes(data).ljust(self.length, b"\0")

    def decode(self, data: bytes, choices: bool = False) -> dict | None:
        """{signal: value} of a frame of this message, or None if it's shorter. With
        choices, a value the signal names (its choices) is that name"""
        if len(data) < self.length:
            return None
        raws = self.db.decode(bytes(data[: self.length]), decode_choices=False, scaling=False)
        out = {}
        for n, raw in raws.items():
            s = self.signals[n]
            out[n] = int(raw) + int(s.offset) if self.exact(s) else raw * s.scale + s.offset
            if choices and s.choices and int(raw) in s.choices:
                out[n] = str(s.choices[int(raw)])
        return out

    # --- protection ------------------------------------------------------------------

    def _crc_bytes(self) -> set[int]:
        return {b for b, _ in _positions(self.signals[self.crc_signal])}

    def crc(self, data: bytes) -> int:
        """A protected message's CRC of a frame (its ID, then every byte but the CRC's)"""
        skip = self._crc_bytes()
        body = bytes(data[b] for b in range(self.length) if b not in skip)
        return crc8_j1850(bytes([self.id & 0xFF, self.id >> 8 & 0xFF]) + body)

    def _set_raw(self, data: bytearray, name: str, raw: int):
        s = self.signals[name]
        bits = _positions(s)
        order = range(len(bits)) if s.byte_order == "little_endian" else reversed(range(len(bits)))
        for k, i in enumerate(order):
            byte, bit = bits[i]
            data[byte] = data[byte] & ~(1 << bit) | ((raw >> k) & 1) << bit

    def _get_raw(self, data: bytes, name: str) -> int:
        s = self.signals[name]
        bits = _positions(s)
        order = range(len(bits)) if s.byte_order == "little_endian" else reversed(range(len(bits)))
        return sum(((data[bits[i][0]] >> bits[i][1]) & 1) << k for k, i in enumerate(order))

    def seal(self, data: bytes, counter: int) -> bytes:
        """An encoded protected frame with its counter (its low bits) and then its CRC"""
        if not self.protected:
            raise ValueError(f"{self.name} isn't protected")
        out = bytearray(data)
        n = self.signals[self.counter_signal]
        self._set_raw(out, self.counter_signal, counter & (2 ** n.length - 1))
        self._set_raw(out, self.crc_signal, self.crc(out))
        return bytes(out)

    def crc_ok(self, data: bytes) -> bool:
        return len(data) >= self.length and self._get_raw(data, self.crc_signal) == self.crc(data)

    def counter_of(self, data: bytes) -> int:
        return self._get_raw(data, self.counter_signal)

    def unused_bits_clear(self, data: bytes) -> bool:
        """Every bit outside the signals in this frame (for a multiplexed message, those of its
        multiplexer's value) is 0"""
        if len(data) < self.length:
            return False
        mux_value = self._get_raw(data, self._mux.name) if self._mux else None
        used = [0] * self.length
        for s in self.signals.values():
            if not self._present(s, mux_value):
                continue
            for byte, bit in _positions(s):
                used[byte] |= 1 << bit
        return all(data[b] & ~used[b] & 0xFF == 0 for b in range(self.length))


class Car:
    """A car's messages, by name: car["vcu_status"], and by ID: car.by_id(0x0C0)"""

    def __init__(self, db: cantools.database.Database, runtime: dict):
        self.db = db
        self.messages = {m.name: Message(m, runtime.get(m.name)) for m in db.messages}
        self._by_id = {(m.id, m.extended): m for m in self.messages.values()}

    def __getitem__(self, name: str) -> Message:
        return self.messages[name]

    def __contains__(self, name: str) -> bool:
        return name in self.messages

    def by_id(self, frame_id: int, extended: bool = False) -> Message | None:
        """The message with this ID. One across the car: the spec's checks see each bus's
        traffic, what the VCU forwards included (gen_tool/spec.py traffic)"""
        return self._by_id.get((frame_id, extended))


def load(path: str | Path) -> Car:
    """A car from a codec output's car folder (car.dbc and runtime.json), or a car.dbc
    with runtime.json beside it. Without a runtime.json, nothing is scheduled or protected"""
    path = Path(path)
    folder = path if path.is_dir() else path.parent
    dbc = folder / "car.dbc" if path.is_dir() else path
    runtime = folder / "runtime.json"
    rt = json.loads(runtime.read_text()) if runtime.exists() else {}
    return Car(cantools.database.load_file(dbc, strict=False), rt)


# --- the runtime: schedules, freshness ---------------------------------------------


class Tx:
    """Sending a message: its values, its schedule (every) and, if it's protected, its
    counter. frame() seals it (the counter moving on each time)."""

    def __init__(self, message: Message, values: dict | None = None):
        self.message = message
        self.values: dict = dict(values or {})
        self.counter = 0  # the next frame's: a sender that restarts starts it where it likes
        self._next_ms: int | None = None

    def due(self, now_ms: int) -> bool:
        """Whether one is due: each a period after the last was due, so the rate doesn't
        drift; after a long gap it starts again from now"""
        every = self.message.every_ms
        if not every:
            raise ValueError(f"{self.message.name} has no `every`: it isn't on a schedule")
        if self._next_ms is None:
            self._next_ms = now_ms
        if now_ms < self._next_ms:
            return False
        self._next_ms += every
        if now_ms >= self._next_ms:
            self._next_ms = now_ms + every
        return True

    def encode(self) -> bytes:
        data = self.message.encode(self.values)
        if self.message.protected:
            data = self.message.seal(data, self.counter)
            bits = self.message.signals[self.message.counter_signal].length
            self.counter = (self.counter + 1) % 2 ** bits
        return data

    def frame(self):
        """As a python-can Message"""
        import can

        return can.Message(arbitration_id=self.message.id, is_extended_id=self.message.extended,
                           data=self.encode())
class Status(enum.Enum):
    OK = 0
    BAD_LENGTH = 1   # shorter than the message (or, protected, not exactly its length)
    BAD_CRC = 2      # protected, and the CRC doesn't match
    BAD_COUNTER = 3  # protected, and the counter didn't move on by 1 to max_lost + 1
    BAD_LAYOUT = 4   # protected, and a bit outside its signals is set


class Rx:
    """Receiving a message: the last good one's values, and whether it can be trusted, as
    ksu_can_core.hpp's Rx (its comment has the rules):
    - fresh(): a good frame within stale_after;
    - valid(): protected, `confirm` good frames in sequence after the first, with no fault
      or silence since; unprotected, the same as fresh().
    A fault is latched until take_fault() reads it."""

    def __init__(self, message: Message):
        self.message = message
        self.values: dict = {}  # the last good one's
        self.last = Status.OK   # what the last frame was
        self.heard_ms: int | None = None
        self.valid_since_ms: int | None = None
        self.bad_frames = 0
        self._in_sequence = False
        self._counter = 0
        self._run = 0
        self._fault = Status.OK

    @property
    def heard(self) -> bool:
        return self.heard_ms is not None

    def fresh(self, now_ms: int) -> bool:
        """A good one within stale_after (any good one, for a message without it)"""
        stale = self.message.stale_after_ms
        # Before the last one heard (a clock gone back) isn't fresh, as in C++'s unsigned sum
        return self.heard and 0 <= now_ms - self.heard_ms and (not stale or now_ms - self.heard_ms <= stale)

    def valid(self, now_ms: int) -> bool:
        if self.message.protected:
            return self.fresh(now_ms) and self._run > self.message.confirm
        return self.fresh(now_ms)

    def take_fault(self) -> Status:
        """The first fault since the last call (OK if none), clearing it"""
        f, self._fault = self._fault, Status.OK
        return f

    def _fault_with(self, s: Status) -> Status:
        self._run = 0
        if self._fault is Status.OK:
            self._fault = s
        self.bad_frames = min(self.bad_frames + 1, 255)
        self.last = s
        return s

    def on_frame(self, data: bytes, now_ms: int) -> Status:
        """A frame of the message's ID. On anything but OK, values stay as they were"""
        m = self.message
        if len(data) < m.length or (m.protected and len(data) != m.length):
            return self._fault_with(Status.BAD_LENGTH)
        if m.protected:
            if not m.crc_ok(data):
                return self._fault_with(Status.BAD_CRC)
            if not m.unused_bits_clear(data):
                return self._fault_with(Status.BAD_LAYOUT)
            if not self.fresh(now_ms):
                self._in_sequence = False  # a silence: start afresh
            c = m.counter_of(data)
            if self._in_sequence:
                mask = 2 ** m.signals[m.counter_signal].length - 1
                if not 1 <= (c - self._counter) & mask <= m.max_lost + 1:
                    self._in_sequence = False  # the next good frame starts afresh
                    return self._fault_with(Status.BAD_COUNTER)
            else:
                self._run = 0
            self._in_sequence = True
            self._counter = c
            if self._run <= m.confirm:
                self._run += 1
                if self._run > m.confirm:
                    self.valid_since_ms = now_ms
        elif not self.fresh(now_ms):
            self.valid_since_ms = now_ms
        self.values = m.decode(data)
        self.heard_ms = now_ms
        self.last = Status.OK
        return self.last
