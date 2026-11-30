"""Generate the logger's protobuf schema for each car: <out>/<car>/ksu_can.proto.

    python3 proto.py --out codec-output

A message per CAN message (its name lowercased), a field per signal, numbered in the
order the car's DBC lists them (cantools' writer sorts them). It's the schema
software/daq's dbc_to_proto.py made from the DBC, kept the same so old logs still decode
(gen_tool/tests/proto.sha256 holds it):
- float: a scaled signal (scale not 1) or a float one;
- string: a signal with choices (the logger writes the choice's name);
- bool: 1 bit; uint32: unsigned 32 bits; int32: up to 32 bits; uint64 / int64: wider.
"""
import argparse
import os

import cantools

import spec


def field_name(name: str) -> str:
    return name.replace(" ", "_").replace("(", "").replace(")", "")


def field_type(s) -> str:
    if s.is_float or (s.scale is not None and s.scale != 1.0):
        return "float"
    if s.choices is not None:
        return "string"
    if s.length == 1:
        return "bool"
    if s.length == 32 and not s.is_signed:
        return "uint32"  # past 2^31 doesn't fit an int32
    if s.length <= 32:
        return "int32"
    return "int64" if s.is_signed else "uint64"


def schema(db) -> str:
    # The fields' numbers are the DBC file's order, which isn't the spec's
    db = cantools.database.load_string(db.as_dbc_string(), strict=False)
    out = ['syntax = "proto3";', ""]
    for m in db.messages:
        out.append(f"message {m.name.lower()} {{")
        for i, s in enumerate(m.signals, 1):
            out.append(f"    {field_type(s)} {field_name(s.name)} = {i};")
        out += ["}", ""]
    return "\n".join(out) + "\n"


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
        path = os.path.join(args.out, car, "ksu_can.proto")
        with open(path, "w") as f:
            f.write(schema(db))
        print(f"{car}: {len(db.messages)} messages -> {path}")


if __name__ == "__main__":
    main()
