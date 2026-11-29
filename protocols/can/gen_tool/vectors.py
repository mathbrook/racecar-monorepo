"""Test vectors for every implementation of the protocol: <out>/<car>/vectors.txt.

    python3 vectors.py --out codec-output

cantools is the reference: for each message, values on the signals' raw grid (each field's
lowest and highest raw value, and seeded random ones), and each multiplexer value, with
the bytes cantools encodes them to. Saturation lines are the codec's rule
(ksu_can_core.hpp), which cantools doesn't have: past a field's range encodes as its end.
Every implementation replays them: the C++ codec here, the VCU's and daq's builds of it.

One line per vector:

    R <message> <hex bytes> <signal>=<value> ...   encode(values) == bytes and decode(bytes) == values
    E <message> <hex bytes> <signal>=<value> ...   encode(values) == bytes (saturation)

Values are decimal: integers exactly, floats as Python's repr (they parse back exactly).
"""
import argparse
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
                for kind, data, values in vectors(m, seed=i):
                    vals = " ".join(f"{k}={text(v)}" for k, v in values.items())
                    f.write(f"{kind} {m.name} {data.hex()} {vals}\n")
                    n += 1
        print(f"{car}: {n} vectors -> {path}")


if __name__ == "__main__":
    main()
