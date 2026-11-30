"""Test vectors for every implementation of the protocol: <out>/<car>/vectors.txt.

    python3 vectors.py --out codec-output

cantools is the reference: for each message, values on the signals' raw grid (each field's
lowest and highest raw value, and seeded random ones), and each multiplexer value, with
the bytes cantools encodes them to. Saturation lines are the codec's rule
(ksu_can_core.hpp), which cantools doesn't have: past a field's range encodes as its end.
Rounding lines are the codec's rule too: values off the grid (halfway, either side of it,
NaN, infinities) to the raw value (value - offset) / scale rounds to, in doubles, halves away
from 0. Protected messages (protect in messages.yaml) get sealed frames: the counter in place
and the CRC-8 SAE J1850 over the ID (2 bytes, little-endian) and every other byte.
Every implementation replays them: the C++ codec here, the VCU's and daq's builds of it, and
the Python API.

One line per vector:

    R <message> <hex bytes> <signal>=<value> ...   encode(values) == bytes and decode(bytes) == values
    E <message> <hex bytes> <signal>=<value> ...   encode(values) == bytes (saturation, rounding)
    S <message> <hex bytes> <counter> <signal>=<value> ...
                                                   encode(values) sealed with counter == bytes
    Q <message> <scenario> <now ms> <hex bytes or -> <status or -> <fresh> <valid> <fault or ->
                                                   one step of a receiver (Rx): the frame at now (or none,
                                                   just asking), what on_frame said, fresh() and valid()
                                                   after it, and take_fault() if it's not -. A scenario's
                                                   lines are in order, from a new Rx

Values are decimal: integers exactly, floats as Python's repr (they parse back exactly).
"""
import argparse
import math
import os
import random

import spec


def raw_range(s):
    if s.is_signed:
        return -(2 ** (s.length - 1)), 2 ** (s.length - 1) - 1
    return 0, 2 ** s.length - 1


def physical(s, raw):
    """The value a raw value stands for, as the codec's field holds it."""
    if s.scale == 1 and float(s.offset).is_integer():
        return raw + int(s.offset)
    return raw * s.scale + s.offset


def text(v) -> str:
    return str(v) if isinstance(v, int) else repr(float(v))


def present(m, s, mux_value):
    return not s.multiplexer_ids or mux_value in s.multiplexer_ids


def c_round(x: float) -> int:
    """C's round: to nearest, halves away from 0 (on the double x, exactly)"""
    a = abs(x)
    f = math.floor(a)
    r = f + 1 if a - f >= 0.5 else f
    return int(-r if x < 0 else r)


def rule_raw(s, v: float) -> int:
    """The raw value the codec encodes v as (ksu_can_core.hpp encode_physical)"""
    lo, hi = raw_range(s)
    if math.isnan(v):
        return 0
    if math.isinf(v):
        return hi if v > 0 else lo
    return min(max(c_round((v - s.offset) / s.scale), lo), hi)


def rounding(m):
    """[("E", data, values)]: every scaled signal off its grid at once, the others 0.
    Multiplexed messages are left to the grid vectors"""
    if any(s.is_multiplexer or s.multiplexer_ids for s in m.signals):
        return []
    scaled = {s.name for s in m.signals if not (s.scale == 1 and float(s.offset).is_integer())}
    if not scaled:
        return []
    cases = [
        lambda s, lo, hi: ((lo + hi) // 2 + 0.5) * s.scale + s.offset,           # halfway
        lambda s, lo, hi: ((lo + hi) // 2 - 0.5) * s.scale + s.offset,
        lambda s, lo, hi: (lo + 2.5) * s.scale + s.offset,                       # near the low end
        lambda s, lo, hi: math.nextafter(0.5, 0.0) * s.scale + s.offset,         # just under half
        lambda s, lo, hi: 0.5000000000000001 * s.scale + s.offset,               # just over
        lambda s, lo, hi: (lo + 1.25) * s.scale + s.offset,
        lambda s, lo, hi: float("nan"),
        lambda s, lo, hi: float("inf"),
        lambda s, lo, hi: float("-inf"),
    ]
    out = []
    for case in cases:
        values = {s.name: 0 for s in m.signals}
        raws = {}
        for s in m.signals:
            if s.name in scaled:
                values[s.name] = case(s, *raw_range(s))
                raws[s.name] = rule_raw(s, values[s.name])
            else:
                lo, hi = raw_range(s)
                raws[s.name] = min(max(-int(s.offset), lo), hi)
        data = m.encode(raws, scaling=False, strict=False, padding=False)
        out.append(("E", bytes(data).ljust(m.length, b"\0"), values))
    return out


def crc8_j1850(data: bytes) -> int:
    crc = 0xFF
    for byte in data:
        crc ^= byte
        for _ in range(8):
            crc = (crc << 1 ^ 0x1D if crc & 0x80 else crc << 1) & 0xFF
    return crc ^ 0xFF


def sealed(m, protect: dict, seed: int):
    """[("S", data, counter, values)]: a protected message's frames, sealed"""
    rng = random.Random(seed)
    crc, counter = m.get_signal_by_name(protect["crc8"]), m.get_signal_by_name(protect["counter"])
    crc_byte = crc.start // 8  # one whole byte (spec.py checks)
    out = []
    for n in (0, 1, 2 ** counter.length - 1, rng.randrange(2 ** counter.length)):
        sigs = [s for s in m.signals if s.name not in (crc.name, counter.name)]
        raws = {s.name: rng.randint(*raw_range(s)) for s in sigs}
        values = {s.name: physical(s, raws[s.name]) for s in sigs}
        data = bytearray(m.encode({**raws, counter.name: n, crc.name: 0}, scaling=False,
                                  strict=False, padding=False).ljust(m.length, b"\0"))
        body = bytes(data[b] for b in range(m.length) if b != crc_byte)
        data[crc_byte] = crc8_j1850(bytes([m.frame_id & 0xFF, m.frame_id >> 8 & 0xFF]) + body)
        out.append(("S", bytes(data), n, values))
    return out




# --- the receiver: sequences of frames, and what Rx makes of each ------------------------


class RefRx:
    """The receiver's rules (ksu_can_core.hpp Rx), written again from its comment: the
    reference the sequence vectors are made with"""

    def __init__(self, m, rt: dict):
        self.m, self.rt = m, rt
        self.protected = bool(rt.get("crc8"))
        self.heard = None
        self.in_seq, self.counter, self.run, self.fault = False, 0, 0, "OK"

    def fresh(self, now):
        stale = self.rt.get("stale_after_ms") or 0
        return self.heard is not None and 0 <= now - self.heard and (not stale or now - self.heard <= stale)

    def valid(self, now):
        return self.fresh(now) and (not self.protected or self.run > self.rt["confirm"])

    def bad(self, status):
        self.run = 0
        if self.fault == "OK":
            self.fault = status
        return status

    def take(self):
        f, self.fault = self.fault, "OK"
        return f

    def frame(self, data: bytes, now) -> str:
        m, rt = self.m, self.rt
        if len(data) < m.length or (self.protected and len(data) != m.length):
            return self.bad("BAD_LENGTH")
        if self.protected:
            crc = m.get_signal_by_name(rt["crc8"])
            counter = m.get_signal_by_name(rt["counter"])
            byte = crc.start // 8
            body = bytes(data[b] for b in range(m.length) if b != byte)
            if data[byte] != crc8_j1850(bytes([m.frame_id & 0xFF, m.frame_id >> 8 & 0xFF]) + body):
                return self.bad("BAD_CRC")
            used = bytearray(m.length)
            for s in m.signals:
                for b, bit in positions(s):
                    used[b] |= 1 << bit
            if any(data[b] & ~used[b] & 0xFF for b in range(m.length)):
                return self.bad("BAD_LAYOUT")
            if not self.fresh(now):
                self.in_seq = False
            c = m.decode(bytes(data), decode_choices=False, scaling=False)[counter.name]
            if self.in_seq:
                if not 1 <= (c - self.counter) % 2 ** counter.length <= rt["max_lost"] + 1:
                    self.in_seq = False
                    return self.bad("BAD_COUNTER")
            else:
                self.run = 0
            self.in_seq, self.counter = True, c
            self.run = min(self.run + 1, rt["confirm"] + 1)
        self.heard = now
        return "OK"


def positions(s):
    """(byte, bit) of each of a signal's bits"""
    if s.byte_order == "little_endian":
        return [((s.start + i) // 8, (s.start + i) % 8) for i in range(s.length)]
    out, pos = [], s.start
    for _ in range(s.length):
        out.append((pos // 8, pos % 8))
        pos = pos + 15 if pos % 8 == 0 else pos - 1
    return out


def seal(m, rt: dict, raws: dict, n: int) -> bytes:
    crc, counter = m.get_signal_by_name(rt["crc8"]), m.get_signal_by_name(rt["counter"])
    data = bytearray(m.encode({**raws, counter.name: n % 2 ** counter.length, crc.name: 0},
                              scaling=False, strict=False, padding=False).ljust(m.length, b"\0"))
    byte = crc.start // 8
    body = bytes(data[b] for b in range(m.length) if b != byte)
    data[byte] = crc8_j1850(bytes([m.frame_id & 0xFF, m.frame_id >> 8 & 0xFF]) + body)
    return bytes(data)


def scenarios(m, rt: dict):
    """{name: [(now_ms, frame bytes or None, take_fault?)]}: what a receiver goes through"""
    if rt.get("crc8"):
        raws = {s.name: 0 for s in m.signals if s.name not in (rt["crc8"], rt["counter"])}
        f = lambda n: seal(m, rt, raws, n)  # noqa: E731
        stale, lost = rt["stale_after_ms"], rt["max_lost"]
        every = rt.get("every_ms") or 10
        flipped = bytearray(f(2))
        flipped[0] ^= 1
        def resealed_with(byte, bits):  # a set bit outside the signals, under a good CRC
            d = bytearray(f(2))
            d[byte] |= bits
            crc = m.get_signal_by_name(rt["crc8"])
            cb = crc.start // 8
            body = bytes(d[b] for b in range(m.length) if b != cb)
            d[cb] = crc8_j1850(bytes([m.frame_id & 0xFF, m.frame_id >> 8 & 0xFF]) + body)
            return bytes(d)
        used = bytearray(m.length)
        for s in m.signals:
            for b, bit in positions(s):
                used[b] |= 1 << bit
        spare = next(((b, ~used[b] & 0xFF) for b in range(m.length) if ~used[b] & 0xFF), None)
        out = {
            "settles": [(0, f(0), True), (every, f(1), True), (2 * every, f(2), True)],
            "frozen_past_stale": [(t * (stale + 1), f(5), True) for t in range(5)]
                                 + [(4 * (stale + 1) + 1, None, False)],
            "frozen_within_stale": [(t * every, f(5), True) for t in range(5)],
            "rogue_counter": [(0, f(0), True), (every, f(1), True), (2 * every, f(9 + lost), True),
                              (3 * every, f(2), True), (4 * every, f(3), True)],
            "losses": [(0, f(0), True), (every, f(1), True), (2 * every, f(2 + lost), True),
                       (3 * every, f(4 + 2 * lost), True)],
            "bad_then_good": [(0, f(0), True), (every, f(1), True), (every + 1, bytes(flipped), False),
                              (2 * every, f(2), False), (2 * every + 1, None, True), (3 * every, f(3), True)],
            "wraps": [(i * every, f(n), True) for i, n in enumerate(
                [2 ** m.get_signal_by_name(rt["counter"]).length - 2 + k for k in range(4)])],
            "lengths": [(0, f(0)[:-1], True), (every, f(0) + b"\0", True), (2 * every, f(1), True)],
            "stale": [(0, f(0), True), (every, f(1), True), (every + stale, None, False),
                      (every + stale + 1, None, False), (every + stale + 2, f(2), True),
                      (2 * every + stale + 2, f(3), True)],
        }
        if spare:
            out["layout"] = [(0, f(0), True), (every, f(1), True), (2 * every, resealed_with(*spare), True),
                             (3 * every, f(3), True)]
        return out
    stale = rt.get("stale_after_ms")
    if not stale:
        return {}
    frame = bytes(m.encode({s.name: 0 for s in m.signals}, scaling=False, strict=False, padding=False)
                  ).ljust(m.length, b"\0")
    return {"fresh_for_stale_after": [(0, frame, True), (stale, None, False), (stale + 1, None, False),
                                      (stale + 2, frame, True)],
            "short": [(0, frame[:-1], True), (1, frame, True)]}


def sequences(m, rt: dict):
    """[(scenario, now, data or None, status, fresh, valid, fault or None)]"""
    out = []
    for name, steps in scenarios(m, rt).items():
        r = RefRx(m, rt)
        rows = []
        for now, data, take in steps:
            status = r.frame(data, now) if data is not None else "-"
            rows.append((name, now, data, status, r.fresh(now), r.valid(now), r.take() if take else None))
        # What the scenarios are for, checked here so the reference can't drift from them
        if name.startswith("frozen"):
            assert not any(v for *_, v, _ in rows), f"{m.name}: a frozen frame became valid"
        if name == "rogue_counter":
            assert [s for _, _, _, s, *_ in rows].count("BAD_COUNTER") == 1 and rows[-1][5], m.name
        if name == "bad_then_good":
            assert rows[4][6] == "BAD_CRC", f"{m.name}: the bad frame's fault wasn't latched"
        out += rows
    return out


def vectors(m, seed: int):
    """[(kind, data, {signal: value})] for one message."""
    rng = random.Random(seed)
    mux = next((s for s in m.signals if s.is_multiplexer), None)
    mux_values = sorted({i for s in m.signals for i in (s.multiplexer_ids or [])}) if mux else [None]
    out = []
    for mux_value in mux_values:
        sigs = [s for s in m.signals if present(m, s, mux_value)]
        picks = [lambda s: raw_range(s)[0], lambda s: raw_range(s)[1]] + \
                [lambda s: rng.randint(*raw_range(s))] * 3
        for pick in picks:
            raws = {s.name: pick(s) for s in sigs}
            if mux is not None:
                raws[mux.name] = mux_value
            values = {s.name: physical(s, raws[s.name]) for s in sigs}
            data = m.encode(values, scaling=True, strict=False, padding=False)
            data = bytes(data).ljust(m.length, b"\0")
            # cantools must decode it back to the same values
            back = m.decode(data, decode_choices=False, scaling=True, allow_truncated=False)
            for k, v in values.items():
                if abs(back[k] - v) > abs(m.get_signal_by_name(k).scale) * 1e-6:
                    raise AssertionError(f"{m.name}.{k}: cantools round trip {v} -> {back[k]}")
            out.append(("R", data, values))
        # saturation: every signal (but the multiplexer) past both ends of its field
        for end in (0, 1):
            raws, values = {}, {}
            for s in sigs:
                lo, hi = raw_range(s)
                if s is mux:
                    raws[s.name] = mux_value
                    values[s.name] = physical(s, mux_value)
                    continue
                raws[s.name] = hi if end else lo
                beyond = (hi + 1000) if end else (lo - 1000)
                values[s.name] = physical(s, beyond)
            data = m.encode({k: physical(m.get_signal_by_name(k), r) for k, r in raws.items()},
                            scaling=True, strict=False, padding=False)
            out.append(("E", bytes(data).ljust(m.length, b"\0"), values))
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--out", required=True)
    ap.add_argument("--vehicle", action="append")
    args = ap.parse_args()
    cars = spec.load_cars()
    messages = spec.load_messages()
    rt = spec.runtime(messages)
    for car in args.vehicle or cars["cars"]:
        db = spec.build(car, cars, messages)
        os.makedirs(os.path.join(args.out, car), exist_ok=True)
        path = os.path.join(args.out, car, "vectors.txt")
        n = 0
        with open(path, "w") as f:
            f.write(f"# {car}: test vectors for the CAN codec (protocols/can/gen_tool/vectors.py)\n")
            for i, m in enumerate(db.messages):
                if not m.signals:
                    continue
                for kind, data, values in vectors(m, seed=i) + rounding(m):
                    vals = " ".join(f"{k}={text(v)}" for k, v in values.items())
                    f.write(f"{kind} {m.name} {data.hex()} {vals}\n")
                    n += 1
                protect = rt.get(m.name, {})
                if protect.get("crc8"):
                    for kind, data, counter, values in sealed(m, protect, seed=i):
                        vals = " ".join(f"{k}={text(v)}" for k, v in values.items())
                        f.write(f"{kind} {m.name} {data.hex()} {counter} {vals}\n")
                        n += 1
                if m.name in rt:
                    for scenario, now, data, status, fresh, valid, fault in sequences(m, rt[m.name]):
                        frame = data.hex() if data is not None else "-"
                        f.write(f"Q {m.name} {scenario} {now} {frame} {status} {int(fresh)} {int(valid)} "
                                f"{fault or '-'}\n")
                        n += 1
        print(f"{car}: {n} vectors -> {path}")


if __name__ == "__main__":
    main()
