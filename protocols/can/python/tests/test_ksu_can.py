"""The Python API against the vectors every implementation replays (gen_tool/vectors.py),
and its runtime on the Pi's torque command, as codec/test/test_codec.cpp does the C++ one.

    KSU_CAN_CODEC=$(nix build --no-link --print-out-paths ..#codec) pytest
"""
import os
import subprocess
from pathlib import Path

import pytest

import ksu_can
from ksu_can import Rx, Status, Tx

HERE = Path(__file__).resolve().parent


def codec() -> Path:
    path = os.environ.get("KSU_CAN_CODEC")
    if not path:
        path = subprocess.run(["nix", "build", "--no-link", "--print-out-paths", f"{HERE.parents[1]}#codec"],
                              check=True, capture_output=True, text=True).stdout.strip()
    return Path(path)


CODEC = codec()
CARS = sorted(p.name for p in CODEC.iterdir() if (p / "car.dbc").exists())


def parse(text: str):
    return float(text) if any(c in text for c in ".einan") else int(text)


@pytest.mark.parametrize("car", CARS)
def test_vectors(car):
    c = ksu_can.load(CODEC / car)
    n = 0
    for line in (CODEC / car / "vectors.txt").read_text().splitlines():
        if not line or line.startswith("#"):
            continue
        if line.startswith("Q "):
            continue  # test_sequences
        kind, name, data_hex, *pairs = line.split()
        counter = int(pairs.pop(0)) if kind == "S" else None
        values = {k: parse(v) for k, v in (p.split("=", 1) for p in pairs)}
        m = c[name]
        data = m.encode(values)
        if kind == "S":
            # Sealed: counter and CRC in place, and any one byte changed fails the CRC
            data = m.seal(data, counter)
            assert m.crc_ok(data), line
            for b in range(len(data)):
                assert not m.crc_ok(data[:b] + bytes([data[b] ^ 0x10]) + data[b + 1:]), f"{line}: byte {b}"
        assert data.hex() == data_hex, line
        if kind == "R":
            back = m.decode(bytes.fromhex(data_hex))
            for k, v in values.items():
                if m.exact(m.signals[k]):
                    assert back[k] == v, f"{line}: {k}"
                else:
                    assert back[k] == pytest.approx(v, abs=abs(m.signals[k].scale) * 1e-6 + 1e-12), \
                        f"{line}: {k}"
        n += 1
    assert n > 0


@pytest.fixture
def car():
    return ksu_can.load(CODEC / CARS[0])


def test_crc_check_value():
    assert ksu_can.crc8_j1850(b"123456789") == 0x4B


def test_rounding_and_saturation(car):
    m = car["pi_torque_command"]
    raw = lambda v: m.decode(m.encode({"pi_torque_ceiling": v}))["pi_torque_ceiling"]  # noqa: E731
    assert raw(0.05) == pytest.approx(0.1)        # halves away from 0, not to even
    assert raw(0.25) == pytest.approx(0.3)
    assert raw(1e9) == pytest.approx(6553.5)      # saturated
    assert raw(-5) == 0
    assert raw(float("nan")) == 0
    with pytest.raises(KeyError):
        m.encode({"no_such_signal": 1})


def test_runtime_spec(car):
    m = car["pi_torque_command"]
    assert (m.every_ms, m.stale_after_ms) == (10, 30)
    assert m.protected
    assert car["vcu_status"].every_ms == 100 and not car["vcu_status"].protected


def test_sealed(car):
    m = car["pi_torque_command"]
    tx = Tx(m, {"pi_torque_ceiling": 123.4, "pi_engage": 1})
    tx.counter = 9
    d = tx.encode()
    assert len(d) == 8 and d[0] == 0xD2 and d[1] == 0x04 and d[2] == 1 and d[6] == 9, d.hex()
    want = ksu_can.crc8_j1850(bytes([m.id & 0xFF, m.id >> 8]) + d[:7])
    assert d[7] == want
    assert m.crc_ok(d) and m.unused_bits_clear(d)
    spare = bytearray(d)
    spare[3] = 0x01  # bytes 3-5 are no signal's
    assert not m.unused_bits_clear(spare)
    assert tx.counter == 10


def test_received(car):
    """The Tx's frames through an Rx (each fault and the settling are the Q vectors')"""
    m = car["pi_torque_command"]
    assert (m.max_lost, m.confirm) == (2, 1)
    tx = Tx(m, {"pi_torque_ceiling": 123.4, "pi_engage": 1})
    rx = Rx(m)
    assert rx.on_frame(tx.encode(), 1000) is Status.OK and rx.values["pi_torque_ceiling"] > 123.3
    assert rx.fresh(1000) and not rx.valid(1000)
    assert rx.on_frame(tx.encode(), 1010) is Status.OK and rx.valid(1010)
    assert rx.valid_since_ms == 1010 and rx.take_fault() is Status.OK


@pytest.mark.parametrize("car_name", CARS)
def test_sequences(car_name):
    """Every receiver scenario (Q lines), each from a new Rx"""
    c = ksu_can.load(CODEC / car_name)
    rxs, n = {}, 0
    for line in (CODEC / car_name / "vectors.txt").read_text().splitlines():
        if not line.startswith("Q "):
            continue
        _, name, scenario, now, frame, status, fresh, valid, fault = line.split()
        rx = rxs.setdefault((name, scenario), Rx(c[name]))
        now = int(now)
        if frame != "-":
            assert rx.on_frame(bytes.fromhex(frame), now).name == status, line
        assert rx.fresh(now) == bool(int(fresh)), line
        assert rx.valid(now) == bool(int(valid)), line
        if fault != "-":
            assert rx.take_fault().name == fault, line
        n += 1
    assert n > 0


def test_schedule(car):
    tx = Tx(car["pi_torque_command"])
    assert sum(tx.due(t) for t in range(100)) == 10
    with pytest.raises(ValueError):
        Tx(car["vcu_set_parameter"]).due(0)


def test_choices(car):
    m = car["vcu_pi_status"]
    data = m.encode({"vcu_pi_mode": 1, "vcu_pi_reason": 1})
    assert m.decode(data)["vcu_pi_mode"] == 1
    named = m.decode(data, choices=True)
    assert named["vcu_pi_mode"] == "pi" and named["vcu_pi_reason"] == "silent"


def test_rounding_is_cs():
    from ksu_can import _round

    assert _round(0.49999999999999994) == 0 and _round(-0.49999999999999994) == 0
    assert _round(0.5) == 1 and _round(-0.5) == -1 and _round(2.5) == 3
    assert _round(4503599627370497.0) == 4503599627370497.0  # 2^52 + 1, whole already


def test_not_fresh_before_heard(car):
    rx = Rx(car["pi_torque_command"])
    tx = Tx(car["pi_torque_command"])
    rx.on_frame(tx.encode(), 1000)
    assert not rx.fresh(999)



MUXED_DBC = '''VERSION ""
BO_ 100 m: 8 Vector__XXX
 SG_ g M : 0|8@1+ (1,0) [0|255] "" Vector__XXX
 SG_ a m0 : 8|16@1+ (1,0) [0|65535] "" Vector__XXX
 SG_ b m1 : 8|8@1+ (1,0) [0|255] "" Vector__XXX
'''


def test_unused_bits_follow_the_multiplexer():
    """Group 0 uses bytes 1-2, group 1 only byte 1: byte 2 is unused in group 1's frames
    (as in C++: test_codec.cpp's core())"""
    import cantools

    m = ksu_can.Car(cantools.database.load_string(MUXED_DBC), {})["m"]
    assert m.unused_bits_clear(bytes([0, 0x34, 0x12, 0, 0, 0, 0, 0]))
    assert not m.unused_bits_clear(bytes([1, 0x34, 0x12, 0, 0, 0, 0, 0]))
    assert m.unused_bits_clear(bytes([1, 0x34, 0, 0, 0, 0, 0, 0]))
