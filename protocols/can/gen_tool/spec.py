"""The CAN spec (protocols/can/spec/) as cantools databases, one per car.

    spec/messages.yaml     our messages, with their IDs and bits
    spec/cars.toml         the buses, the networks on them, and each car's devices
    spec/devices/<name>/   a device: device.yaml, and its vendor DBC if it has one

A car's database is our messages, then its instanced devices' messages (DTI, AMK: one set
per instance, at its node), then its whole-DBC devices (Cascadia, Orion, Elcon) as their
DBCs have them, in the order cars.toml lists them. That's the order today's DBCs have, and
it's kept: car.dbc must stay byte-identical to what the JSON descriptor built
(tests/test_vehicles.py checks the layout; CI the hashes, through the consumers' builds).
"""
import copy
import os
import tomllib

import cantools
import yaml

HERE = os.path.dirname(os.path.abspath(__file__))
SPEC = os.path.normpath(os.path.join(HERE, "..", "spec"))


def load_cars(path: str = os.path.join(SPEC, "cars.toml")) -> dict:
    with open(path, "rb") as f:
        return tomllib.load(f)


def load_messages(path: str = os.path.join(SPEC, "messages.yaml")) -> dict:
    with open(path) as f:
        return yaml.safe_load(f)["messages"]


def load_device(name: str) -> dict:
    with open(os.path.join(SPEC, "devices", name, "device.yaml")) as f:
        return yaml.safe_load(f)


def default_car(cars: dict) -> str:
    defaults = [name for name, c in cars["cars"].items() if c.get("default")]
    if len(defaults) != 1:
        raise ValueError(f"cars.toml needs exactly one default car, has {defaults}")
    return defaults[0]


def duration_ms(text: str | None) -> int:
    """'10ms', '1s' -> milliseconds; 0 for none"""
    if text is None:
        return 0
    if text.endswith("ms"):
        return int(text[:-2])
    if text.endswith("s"):
        return int(text[:-1]) * 1000
    raise ValueError(f"{text}: a duration is like 10ms or 1s")


def runtime(messages: dict) -> dict:
    """{message: {every_ms, stale_after_ms, crc8, counter}}: what the runtime does with each
    of our messages (none of it is in a DBC). Checks the protected signals exist."""
    out = {}
    for name, m in messages.items():
        protect = m.get("protect") or {}
        for role in ("crc8", "counter"):
            if role in protect and protect[role] not in m["signals"]:
                raise ValueError(f"{name}: protect.{role} is {protect[role]}, which it doesn't have")
        if bool(protect.get("crc8")) != bool(protect.get("counter")):
            raise ValueError(f"{name}: protect has a crc8 and a counter, or neither")
        if protect:
            _check_protection(name, m["signals"], protect)
            for k, lo in (("max_lost", 0), ("confirm", 0)):
                v = protect.get(k, lo)
                bits = bits_of(m["signals"][protect["counter"]])
                if not isinstance(v, int) or v < lo or (k == "max_lost" and v + 1 >= 2 ** bits - 1):
                    raise ValueError(f"{name}: protect.{k} is {v}")
        out[name] = {"every_ms": duration_ms(m.get("every")),
                     "stale_after_ms": duration_ms(m.get("stale_after")),
                     "crc8": protect.get("crc8"), "counter": protect.get("counter"),
                     # the receiver's rules (ksu_can_core.hpp Rx): frames it may lose in a row,
                     # and good ones in sequence after the first before it's trusted
                     "max_lost": protect.get("max_lost", 2) if protect else None,
                     "confirm": protect.get("confirm", 1) if protect else None}
    return out


def bits_of(s: dict) -> int:
    return bits(s["bits"])[1]


def _check_protection(name: str, signals: dict, protect: dict):
    """The CRC is a whole byte of its own (so the bytes it covers are every other byte), the
    counter 1-8 bits; both raw (unsigned, scale 1, offset 0) and in every frame"""
    for role, widths in (("crc8", (8,)), ("counter", range(1, 9))):
        s = signals[protect[role]]
        start, length = bits(s["bits"])
        what = f"{name}: protect.{role} ({protect[role]})"
        if length not in widths:
            raise ValueError(f"{what} is {length} bits")
        if s.get("signed") or s.get("scale", 1) != 1 or s.get("offset", 0) != 0:
            raise ValueError(f"{what} isn't raw: unsigned, scale 1, offset 0")
        if s.get("mux") or s.get("multiplexer"):
            raise ValueError(f"{what} is multiplexed")
        if role == "crc8" and start % 8 != (7 if s.get("byte_order") == "big" else 0):
            raise ValueError(f"{what} isn't one whole byte")


def bits(spec: str) -> tuple[int, int]:
    """'start+length' -> (start, length)"""
    start, length = spec.split("+")
    return int(start), int(length)


def _signal(name: str, s: dict) -> cantools.db.Signal:
    start, length = bits(s["bits"])
    sig = cantools.db.Signal(name=name, start=start, length=length)
    sig.byte_order = "big_endian" if s.get("byte_order") == "big" else "little_endian"
    if "scale" in s:
        sig.scale = s["scale"]
    if "offset" in s:
        sig.offset = s["offset"]
    if "choices" in s:
        sig.choices = {int(k): v for k, v in s["choices"].items()}
    sig.is_signed = s.get("signed", False)
    sig.minimum, sig.maximum = s["range"]
    sig.initial = s.get("initial", sig.minimum)
    if s.get("multiplexer"):
        sig.is_multiplexer = True
    if "mux" in s:
        sig.multiplexer_signal = s["mux"]["by"]
        sig.multiplexer_ids = s["mux"]["ids"]
    if "doc" in s:
        sig.comment = s["doc"]
    if "unit" in s:
        sig.unit = s["unit"]
    return sig


def our_messages(messages: dict) -> tuple[list, list]:
    """Our messages as cantools Messages, and the nodes that send them (in order)."""
    out, nodes = [], []
    for name, m in messages.items():
        senders = m.get("senders")
        for sender in senders or []:
            if sender not in nodes:
                nodes.append(sender)
        msg = cantools.db.Message(
            frame_id=m["id"], name=name, length=m["length"],
            signals=[_signal(n, s) for n, s in m["signals"].items()], senders=senders)
        if "doc" in m:
            msg.comment = m["doc"]
        msg.is_extended_frame = bool(m.get("extended")) or m["id"] > 0x7FF
        nets = m.get("bus") or []
        msg.networks = [nets] if isinstance(nets, str) else list(nets)  # first: the DBC's, kBus
        if msg.networks:
            msg.bus_name = msg.networks[0]
        out.append(msg)
    return out, nodes


def _node(instance: dict) -> str:
    return f"inv_{instance['name']}"


def _dbc(device: str, d: dict) -> cantools.db.Database:
    """A device's vendor DBC (its only firmware's, for now)."""
    (fw,) = d["firmware"].values()
    db = cantools.database.Database()
    with open(os.path.join(SPEC, "devices", device, fw["dbc"])) as f:
        db.add_dbc(f)
    return db


def _amk_messages(d: dict, instance: dict, bus: str) -> list:
    out = []
    for name, m in d["messages"].items():
        signals = []
        for sname, s in m["signals"].items():
            start, length = bits(s["bits"])
            signed = s.get("signed", False)
            scale = s.get("scale", 1)
            signals.append(cantools.db.Signal(
                name=sname, start=start, length=length, byte_order="little_endian", is_signed=signed,
                conversion=cantools.database.conversion.BaseConversion.factory(scale=scale, offset=0),
                minimum=(-(2 ** (length - 1)) if signed else 0) * scale,
                maximum=((2 ** (length - 1) - 1) if signed else 2 ** length - 1) * scale,
                unit=s.get("unit"), comment=s.get("doc")))
        sender = _node(instance) if m["sender"] == "inverter" else m["sender"]
        out.append(cantools.db.Message(
            frame_id=m["base_id"] + instance["node"], name=f"{_node(instance)}_{name}", length=m["length"],
            signals=signals, senders=[sender],
            comment=f"{m['doc']}, {instance['name']} (node {instance['node']})", bus_name=bus))
    return out


def _dti_messages(device: str, d: dict, instance: dict, bus: str) -> list:
    (fw,) = d["firmware"].values()
    db = cantools.database.load_file(os.path.join(SPEC, "devices", device, fw["dbc"]), strict=False)
    rename = {k: (_node(instance) if v == "inverter" else v) for k, v in d["senders"].items()}
    prefix = d["strip_prefix"]
    out = []
    for m in db.messages:
        if m.name.startswith("VECTOR__"):
            continue
        packet = m.frame_id >> 8                      # extended ID: packet << 8 | node
        signals = [copy.deepcopy(s) for s in m.signals]
        for s in signals:
            s.receivers = [rename.get(r, r) for r in s.receivers]
        name = m.name[len(prefix):] if m.name.startswith(prefix) else m.name
        out.append(cantools.db.Message(
            frame_id=(packet << 8) | instance["node"], name=f"{_node(instance)}_{name.lower()}", length=m.length,
            signals=signals, senders=[rename.get(s, s) for s in m.senders], is_extended_frame=True,
            comment=f"DTI HV500 {name}, {instance['name']} (node {instance['node']})", bus_name=bus))
    return out


INSTANCED = {"base_plus_node", "dti_extended"}


def instance_messages(cars: dict, instance: dict) -> list:
    """The messages of one instanced device (none for a whole-DBC one)."""
    device = instance["device"]
    d = load_device(device)
    network = device_network(cars, instance)
    if d["instancing"] == "base_plus_node":
        out = _amk_messages(d, instance, network)
    elif d["instancing"] == "dti_extended":
        out = _dti_messages(device, d, instance, network)
    else:
        return []
    for m in out:
        m.networks = [network]
    return out


def device_network(cars: dict, instance: dict) -> str:
    """The network a device is on: cars.toml says, for every one"""
    network = instance.get("network")
    if network not in cars["networks"]:
        raise ValueError(f"device {instance['name']}: network is {network!r}, not one of {sorted(cars['networks'])}")
    return network


def build(car: str, cars: dict | None = None, messages: dict | None = None) -> cantools.db.Database:
    """The car's database."""
    cars = cars or load_cars()
    msgs, nodes = our_messages(messages if messages is not None else load_messages())
    dbs = []
    for instance in cars["cars"][car]["devices"]:
        d = load_device(instance["device"])
        if d["instancing"] in INSTANCED:
            msgs += instance_messages(cars, instance)
            if _node(instance) not in nodes:
                nodes.append(_node(instance))
        else:
            dbs.append((_dbc(instance["device"], d), device_network(cars, instance)))
    for db, network in dbs:
        for m in db.messages:  # a vendor DBC is on its device's network
            m.bus_name, m.networks = network, [network]
        msgs += db.messages
        for node in db.nodes:
            if node.name not in nodes:
                nodes.append(node.name)
    # A bus's comment stays in cars.toml: cantools writes each as a global CM_ in the DBC
    buses = [cantools.db.Bus(name, None, b["bitrate"]) for name, b in cars["buses"].items()]
    db = cantools.db.Database(msgs, nodes=[cantools.db.Node(n) for n in nodes], buses=buses)
    for m in db.messages:                              # logical networks onto the physical buses
        if m.bus_name in cars["networks"]:
            m.bus_name = cars["networks"][m.bus_name]
        check(m)
    return db


def traffic(db, cars: dict) -> dict:
    """{physical bus: {(extended, id): [(message, how)]}}: each bus's frames, the ones sent
    on it (how: the network) and the ones the VCU forwards onto it (how: 'from <network>',
    cars.toml's [[forward]]). Two messages under one key on a bus collide there"""
    out = {bus: {} for bus in cars["buses"]}

    def put(network, m, how):
        out[cars["networks"][network]].setdefault((m.is_extended_frame, m.frame_id), []).append((m.name, how))

    for m in db.messages:
        for network in getattr(m, "networks", []):
            put(network, m, network)
    for rule in cars.get("forward", []):
        only = rule.get("messages")
        for m in db.messages:
            if rule["from"] in getattr(m, "networks", []) and (only is None or m.name in only):
                if rule["to"] not in m.networks:
                    put(rule["to"], m, f"from {rule['from']}")
    return out


def check(m):
    """What every implementation of the codec relies on, ours or a vendor's: no signal has
    scale 0, and a multiplexer is its raw value (unsigned, scale 1, offset 0), so mux ids
    mean the same in the C++ core, the generated structs and Python."""
    for s in m.signals:
        if s.scale == 0:
            raise ValueError(f"{m.name}.{s.name}: scale 0")
        if s.is_multiplexer and (s.is_signed or s.scale != 1 or s.offset != 0):
            raise ValueError(f"{m.name}.{s.name}: a multiplexer is unsigned, scale 1, offset 0")
