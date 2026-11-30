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
        print(f"{car}: {n} vectors -> {path}")


if __name__ == "__main__":
    main()
