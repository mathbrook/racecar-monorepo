"""Write each car's DBC from the spec (protocols/can/spec/, see spec.py).

    python3 vehicles.py --out dbc-output              # car.dbc + vehicles/car_<name>.dbc
    python3 vehicles.py --out dbc-output --vehicle 4wd_dti

car.dbc is the default car's (the one the firmware takes). Inverter messages of instanced
devices are named inv_<position>_<message> (inv_fl_erpm_duty_voltage, inv_rl_setpoints_1)
and sent by the node inv_<position>; the VCU sends the commands.
"""
import argparse
import os

import cantools

import spec


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--out", required=True, help="folder: car.dbc and vehicles/car_<name>.dbc go in it")
    ap.add_argument("--vehicle", action="append", help="only these (repeatable); default: all")
    args = ap.parse_args()
    cars = spec.load_cars()
    messages = spec.load_messages()
    os.makedirs(os.path.join(args.out, "vehicles"), exist_ok=True)
    default = spec.default_car(cars)
    for name in args.vehicle or cars["cars"]:
        db = spec.build(name, cars, messages)
        path = os.path.join(args.out, "vehicles", f"car_{name}.dbc")
        cantools.db.dump_file(db, path)
        print(f"{name}: {len(db.messages)} messages -> {path}")
        if name == default:
            cantools.db.dump_file(db, os.path.join(args.out, "car.dbc"))
            print(f"  (default) -> {os.path.join(args.out, 'car.dbc')}")


if __name__ == "__main__":
    main()
