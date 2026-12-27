"""The generated DBCs: every car in spec/cars.toml builds, its messages are well-formed and
don't collide on a bus, the DBCs are byte for byte what they're recorded as, and the
inverter messages match their sources (AMK's manual, DTI's DBC)."""
import hashlib
import json
import os

import cantools
import jsonschema
import pytest
import yaml

import spec

HERE = os.path.dirname(os.path.abspath(__file__))
CARS = spec.load_cars()
MESSAGES = spec.load_messages()
VEHICLES = list(CARS["cars"])
DBC_HASHES = os.path.join(HERE, "dbc.sha256")


@pytest.fixture(scope="module")
def dbs():
    return {name: spec.build(name, CARS, MESSAGES) for name in VEHICLES}


def _layout(m):
    """A message's definition (signals by name: DBC text has no order for a
    multiplexed message's signals)."""
    return (m.frame_id, m.is_extended_frame, m.length,
            sorted((s.name, s.start, s.length, s.byte_order, s.is_signed, s.scale, s.offset) for s in m.signals))


def _field_range(s):
    """(lowest, highest) value the signal's bits can carry."""
    lo = (-(2 ** (s.length - 1)) if s.is_signed else 0) * s.scale + s.offset
    hi = ((2 ** (s.length - 1) - 1) if s.is_signed else 2 ** s.length - 1) * s.scale + s.offset
    return min(lo, hi), max(lo, hi)


# declared ranges wider than the field can carry, known: the ACU current senses' range
# leaves out their offset (which is right is a calibration question for the ACU board);
# DTI's map version is 0..255 at a 0.1 scale in DTI's own DBC; Cascadia's DBC has the
# fast torque command up to 32767.7 N m (3276.7: a typo)
KNOWN_RANGE_ISSUES = {"acu_sdc_current", "acu_glv_current", "CAN_map_version", "INV_Fast_Torque_Command"}


def test_one_default_vehicle():
    assert spec.default_car(CARS) == "rwd_emrax"


def _hash(db, tmp_path, name):
    path = tmp_path / f"{name}.dbc"
    cantools.db.dump_file(db, str(path))
    return hashlib.sha256(path.read_bytes()).hexdigest()


@pytest.mark.parametrize("name", VEHICLES)
def test_dbcs_are_byte_for_byte_as_recorded(dbs, name, tmp_path):
    """Every car's DBC text is what tests/dbc.sha256 records: when the spec was translated
    from can_descriptor.json (2026-11-29) these were that JSON's DBCs exactly; since then,
    an1_steeringpot has the VCU as a sender too and the old bus's comment is gone (the
    three buses' stay in cars.toml). A spec change
    that should change a DBC updates the hash in the same commit, so it's never by accident
    (the firmware, the logger and old logs all read these)."""
    with open(DBC_HASHES) as f:
        recorded = dict(line.split()[::-1] for line in f if line.strip())
    assert _hash(dbs[name], tmp_path, name) == recorded[f"car_{name}.dbc"], name


def test_unknown_device_raises():
    with pytest.raises(FileNotFoundError):
        spec.load_device("definitely_not_a_device")


@pytest.mark.parametrize("name", VEHICLES)
def test_no_id_collisions_on_a_bus(dbs, name):
    """No two messages share an ID on any bus, counting what the VCU forwards onto it
    (cars.toml's [[forward]]): DAQ carries all of the accumulator's and inverters' traffic
    as well as its own, so an ID can't be reused across them"""
    for bus, frames in spec.traffic(dbs[name], CARS).items():
        for (extended, frame_id), where in frames.items():
            names = {m for m, _ in where}
            assert len(names) == 1, f"{name}: {sorted(where)} share {hex(frame_id)} on {bus}"


def test_collisions_through_a_gateway_are_seen():
    """An ID on one network and reused on another meets on the bus it's forwarded to"""
    a = cantools.db.Message(frame_id=0x123, name="acc_thing", length=8, signals=[])
    b = cantools.db.Message(frame_id=0x123, name="daq_thing", length=8, signals=[])
    a.networks, b.networks = ["accumulator"], ["daq"]
    db = cantools.db.Database([a, b])
    shared = spec.traffic(db, CARS)["DAQ"][(False, 0x123)]
    assert {m for m, _ in shared} == {"acc_thing", "daq_thing"}
    assert ("acc_thing", "from accumulator") in shared


@pytest.mark.parametrize("name", VEHICLES)
def test_names_unique(dbs, name):
    names = [m.name for m in dbs[name].messages]
    assert len(names) == len(set(names))


@pytest.mark.parametrize("name", VEHICLES)
def test_every_message_is_on_a_bus(dbs, name):
    """Ours by their bus, the devices' by the network cars.toml puts them on"""
    for m in dbs[name].messages:
        assert m.bus_name in CARS["buses"], (m.name, m.bus_name)
        assert m.networks and set(m.networks) <= set(CARS["networks"]), (m.name, m.networks)


@pytest.mark.parametrize("name", VEHICLES)
def test_dbc_text_reloads_strictly(dbs, name, tmp_path):
    """Dumped and loaded back with cantools' checks on (overlapping signals, signals
    past the frame): what the firmware's and the logger's code generators read."""
    path = tmp_path / f"{name}.dbc"
    cantools.db.dump_file(dbs[name], str(path))
    again = cantools.database.load_file(str(path), strict=True)
    assert [_layout(m) for m in again.messages] == [_layout(m) for m in dbs[name].messages]


def _example(s):
    """A value inside both the signal's declared range and its field, that survives
    its scaling."""
    if s.choices:
        return next(iter(s.choices))
    lo, hi = _field_range(s)
    lo = max(lo, s.minimum) if s.minimum is not None else lo
    hi = min(hi, s.maximum) if s.maximum is not None else hi
    raw = round(((lo + hi) / 2 - s.offset) / s.scale)
    return raw * s.scale + s.offset


@pytest.mark.parametrize("name", VEHICLES)
def test_messages_round_trip(dbs, name):
    for m in dbs[name].messages:
        if m.is_multiplexed() or not m.signals:
            continue
        data = {s.name: _example(s) for s in m.signals}
        out = m.decode(m.encode(data, strict=False), decode_choices=False, scaling=True)
        for k, v in data.items():
            assert out[k] == pytest.approx(v, abs=abs(m.get_signal_by_name(k).scale) / 2 + 1e-9), (m.name, k)


@pytest.mark.parametrize("name", VEHICLES)
def test_declared_ranges_fit_the_field(dbs, name):
    bad = []
    for m in dbs[name].messages:
        for s in m.signals:
            lo, hi = _field_range(s)
            if s.name not in KNOWN_RANGE_ISSUES and (
                    (s.minimum is not None and s.minimum < lo - 1e-9) or (s.maximum is not None and s.maximum > hi + 1e-9)):
                bad.append(f"{m.name}.{s.name}: field [{lo:g}, {hi:g}], declared [{s.minimum}, {s.maximum}]")
    assert not bad, bad


def test_messages_match_the_schema():
    with open(os.path.join(spec.SPEC, "schema", "messages.schema.json")) as f:
        schema = json.load(f)
    with open(os.path.join(spec.SPEC, "messages.yaml")) as f:
        jsonschema.validate(yaml.safe_load(f), schema)


def test_signals_fit_their_frame():
    for name, m in MESSAGES.items():
        for s, sig in m["signals"].items():
            start, length = spec.bits(sig["bits"])
            if sig.get("byte_order") != "big":
                assert start + length <= 8 * m["length"], f"{name}.{s} past the frame"
            lo, hi = sig["range"]
            assert lo <= hi, f"{name}.{s}: range {sig['range']}"


def test_every_network_is_on_a_bus():
    used = set()
    for m in MESSAGES.values():
        bus = m.get("bus") or []
        used |= {bus} if isinstance(bus, str) else set(bus)
    assert used <= set(CARS["networks"]), used - set(CARS["networks"])
    assert set(CARS["networks"].values()) <= set(CARS["buses"])


def test_car_devices_exist_and_instances_are_unique():
    for name, car in CARS["cars"].items():
        positions = [d["name"] for d in car["devices"]]
        assert len(positions) == len(set(positions)), name
        for device in {d["device"] for d in car["devices"]}:
            spec.load_device(device)                       # exists
            nodes = [d["node"] for d in car["devices"] if d["device"] == device and "node" in d]
            assert len(nodes) == len(set(nodes)), (name, device, nodes)


def _instances(car, device):
    return [d for d in CARS["cars"][car]["devices"] if d["device"] == device]


# --- the inverters against their sources ------------------------------------------

AMK_MANUAL = {   # PDK_205481 p. 61-62: field -> (offset, bits, signed)
    "actual_values_1": {"actual_velocity": (16, 16, True), "torque_current": (32, 16, True),
                        "magnetizing_current": (48, 16, True), "system_ready": (8, 1, False),
                        "error": (9, 1, False), "warning": (10, 1, False), "quit_dc_on": (11, 1, False),
                        "dc_on": (12, 1, False), "quit_inverter_on": (13, 1, False), "inverter_on": (14, 1, False),
                        "derating": (15, 1, False)},
    "actual_values_2": {"temp_motor": (0, 16, True), "temp_inverter": (16, 16, True), "error_info": (32, 16, False),
                        "temp_igbt": (48, 16, True)},
    "setpoints_1": {"inverter_on": (8, 1, False), "dc_on": (9, 1, False), "enable": (10, 1, False),
                    "error_reset": (11, 1, False), "target_velocity": (16, 16, True),
                    "torque_limit_positive": (32, 16, True), "torque_limit_negative": (48, 16, True)},
}
AMK_BASE = {"actual_values_1": 0x282, "actual_values_2": 0x284, "setpoints_1": 0x183}


def test_amk_messages_match_the_manual(dbs):
    db = dbs["4wd_amk"]
    for inv in _instances("4wd_amk", "amk_kw26"):
        for msg, fields in AMK_MANUAL.items():
            m = db.get_message_by_name(f"inv_{inv['name']}_{msg}")
            assert m.frame_id == AMK_BASE[msg] + inv["node"] and not m.is_extended_frame
            assert m.length == 8
            for f, (offset, bits, signed) in fields.items():
                s = m.get_signal_by_name(f)
                assert (s.start, s.length, s.is_signed, s.byte_order) == (offset, bits, signed, "little_endian"), (msg, f)
        assert db.get_message_by_name(f"inv_{inv['name']}_actual_values_1").senders == [f"inv_{inv['name']}"]
        assert db.get_message_by_name(f"inv_{inv['name']}_setpoints_1").senders == ["vcu"]


def test_amk_torque_limit_in_tenths_of_a_percent(dbs):
    m = dbs["4wd_amk"].get_message_by_name("inv_fl_setpoints_1")
    data = {s.name: 0 for s in m.signals}
    data.update(target_velocity=-1200, torque_limit_positive=21.4, torque_limit_negative=-100.0)
    raw = m.encode(data)
    assert int.from_bytes(raw[2:4], "little", signed=True) == -1200
    assert int.from_bytes(raw[4:6], "little", signed=True) == 214       # 0.1 % MN units
    assert int.from_bytes(raw[6:8], "little", signed=True) == -1000


def test_dti_instances_are_dtis_dbc_at_their_nodes(dbs):
    dti = cantools.database.load_file(os.path.join(spec.SPEC, "devices", "dti_hv500", "can2-map-v2.5-eid.dbc"),
                                      strict=False)
    db = dbs["4wd_dti"]
    for inv in _instances("4wd_dti", "dti_hv500"):
        for src in dti.messages:
            if src.name.startswith("VECTOR__"):
                continue
            m = db.get_message_by_name(f"inv_{inv['name']}_{src.name.removeprefix('HV500_').lower()}")
            assert m.is_extended_frame and m.frame_id == (src.frame_id >> 8) << 8 | inv["node"]
            assert [(s.name, s.start, s.length, s.byte_order, s.is_signed, s.scale) for s in m.signals] == \
                   [(s.name, s.start, s.length, s.byte_order, s.is_signed, s.scale) for s in src.signals]


def test_dti_ac_current_command_encodes(dbs):
    m = dbs["4wd_dti"].get_message_by_name("inv_rr_setaccurrent")
    assert m.frame_id & 0xFF == 4
    decoded = m.decode(m.encode({s.name: 0 for s in m.signals} | {m.signals[0].name: 12.3}))
    assert decoded[m.signals[0].name] == pytest.approx(12.3, abs=0.05)


def test_pi_motor_torque_command_regen_and_drive(dbs):
    m = dbs["4wd_dti"].get_message_by_name("pi_motor_torque_command")
    data = {"pi_motor_torque_fl": 31.6, "pi_motor_torque_fr": -20.0, "pi_motor_torque_rl": 0.0,
            "pi_motor_torque_rr": -40.96, "pi_motor_engage": 1, "pi_motor_counter": 7, "pi_motor_checksum": 0}
    out = m.decode(m.encode(data))
    for k, v in data.items():
        assert out[k] == pytest.approx(v, abs=0.011)
    assert m.encode(data)[7] == 0                                         # byte 7: the CRC, the VCU's to fill


def test_hub_cars_have_their_inverters_only(dbs):
    names = {n: {m.name for m in db.messages} for n, db in dbs.items()}
    assert not any(n.startswith("inv_") for n in names["rwd_emrax"])
    assert {"inv_fl_setpoints_1", "inv_fr_setpoints_1"} <= names["awd_emrax_amk"]
    assert "inv_rl_setpoints_1" not in names["awd_emrax_amk"]
    assert "M192_Command_Message" in names["awd_emrax_dti"]              # the EMRAX's Cascadia stays
    assert "M192_Command_Message" not in names["4wd_dti"]                 # no EMRAX on a 4WD hub car


@pytest.mark.parametrize("name", VEHICLES)
def test_protos_are_as_recorded(dbs, name):
    """Every car's protobuf schema is what tests/proto.sha256 records: software/daq's
    dbc_to_proto.py's, which it replaced (2026-11-29). The logger's MCAP files carry these
    schemas, so a change to a field's number or type is a change to what old logs mean."""
    import proto

    with open(os.path.join(HERE, "proto.sha256")) as f:
        recorded = dict(line.split()[::-1] for line in f if line.strip())
    text = proto.schema(dbs[name], MESSAGES).encode()
    assert hashlib.sha256(text).hexdigest() == recorded[f"{name}.proto"], name


def test_signals_added_later_keep_the_old_fields_numbers(dbs):
    """A signal added to a message after the logger's schema numbered it (`proto: N`) goes past
    the others: dv_abort and dv_abort_reason (#539) leave dv_drive_command's six fields where
    old logs have them, and vcu_dv_abort_reason vcu_dv_status's twelve."""
    import re

    import proto

    text = proto.schema(dbs["rwd_emrax"], MESSAGES)

    def fields(msg):
        body = re.search(rf"message {msg} \{{(.*?)\}}", text, re.S).group(1)
        return {n: (int(i), t) for t, n, i in re.findall(r"(\w+) (\w+) = (\d+);", body)}

    f = fields("dv_drive_command")
    assert f["dv_mission_finished"] == (4, "bool")
    assert f["dv_counter"] == (5, "int32") and f["dv_checksum"] == (6, "int32")
    assert f["dv_abort"] == (7, "bool") and f["dv_abort_reason"] == (8, "string")
    s = fields("vcu_dv_status")
    assert s["vcu_dv_rejected_frames"] == (12, "int32") and s["vcu_dv_abort_reason"] == (13, "string")
    # A number that isn't past the others is refused
    bad = {"dv_drive_command": {"signals": {"dv_abort": {"proto": 5}}}}
    with pytest.raises(ValueError, match="isn't past"):
        proto.schema(dbs["rwd_emrax"], bad)


def _protected(crc: dict, counter: dict) -> dict:
    return {"m": {"signals": {"v": {"bits": "0+16", "range": [0, 65535]}, "n": counter, "c": crc},
                  "protect": {"crc8": "c", "counter": "n"}}}


GOOD_CRC = {"bits": "56+8", "range": [0, 255]}
GOOD_COUNTER = {"bits": "48+4", "range": [0, 15]}


@pytest.mark.parametrize("crc, counter", [
    ({"bits": "52+8", "range": [0, 255]}, GOOD_COUNTER),                # not one whole byte
    ({"bits": "56+4", "range": [0, 15]}, GOOD_COUNTER),                 # not 8 bits
    ({**GOOD_CRC, "signed": True, "range": [-128, 127]}, GOOD_COUNTER),
    (GOOD_CRC, {"bits": "48+12", "range": [0, 4095]}),                  # a counter of 12 bits
    (GOOD_CRC, {**GOOD_COUNTER, "scale": 2, "range": [0, 30]}),
])
def test_protection_must_be_raw_and_whole(crc, counter):
    """The CRC covers every byte but its own, so it has to be a byte of its own"""
    with pytest.raises(ValueError):
        spec.runtime(_protected(crc, counter))


def test_protection_accepts_the_pi_layout():
    assert spec.runtime(_protected(GOOD_CRC, GOOD_COUNTER))["m"]["crc8"] == "c"
    big = {**GOOD_CRC, "bits": "63+8", "byte_order": "big"}  # byte 7, Motorola
    assert spec.runtime(_protected(big, GOOD_COUNTER))["m"]["counter"] == "n"


def test_scale_zero_and_raw_multiplexers():
    a = cantools.db.Signal("a", 0, 8)
    a.scale = 0
    zero = cantools.db.Message(frame_id=1, name="z", length=8, signals=[a])
    with pytest.raises(ValueError):
        spec.check(zero)
    mux = cantools.db.Signal("g", 0, 4, is_multiplexer=True)
    mux.offset = 1
    with pytest.raises(ValueError):
        spec.check(cantools.db.Message(frame_id=1, name="x", length=8, signals=[mux]))


def test_forwarding_rules_name_real_networks_and_messages(dbs):
    """A rule's networks exist, and each message it names is in some car (one only some
    cars have, like the Cascadia's, is skipped on the others)"""
    every = {m.name for db in dbs.values() for m in db.messages}
    for rule in CARS["forward"]:
        assert {rule["from"], rule["to"]} <= set(CARS["networks"]), rule
        assert set(rule.get("messages", [])) <= every, rule
