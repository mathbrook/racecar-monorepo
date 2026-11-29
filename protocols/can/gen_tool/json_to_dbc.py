import json
import sys

import cantools
from utils import get_dbc_files


def cantools_json_to_dbc(input_json: str, outfilename: str, dbs=None):
    """Write input_json's messages, then those of the DBCs in dbs, to outfilename.dbc."""
    cantools.db.dump_file(build_database(input_json, dbs), outfilename + ".dbc")


def build_database(input_json: str, dbs=None, buses=None, extra_messages=(), extra_nodes=()):
    """The cantools Database of input_json's messages (can_descriptor.json), then
    extra_messages (built elsewhere: vehicles.py's inverters), then the messages of the
    DBCs in dbs. buses: the cantools Buses (default: the one KSX bus)."""
    if dbs is None:
        dbs = []
    with open(input_json) as file:
        can_json_input = json.load(file)

    new_signal_dict = {}
    nodes = []

    for signal in can_json_input["signals"]:
        new_signal = cantools.db.Signal(
            name=signal["name"], start=signal["start"], length=signal["length"]
        )

        # Set byte order, if Null assume little endian
        new_signal.byte_order = signal.get("byte_order", "little_endian")

        # If there is weird conversion math, set it all
        if "conversion" in signal:
            if "scale" in signal["conversion"]:
                new_signal.scale = signal["conversion"]["scale"]

            if "offset" in signal["conversion"]:
                new_signal.offset = signal["conversion"]["offset"]

            if "choices" in signal["conversion"]:
                # JSON keys are strings; a value table's are the raw values
                new_signal.choices = {int(k): v for k, v in signal["conversion"]["choices"].items()}

        # Set if its signed, if Null assume it isn't
        new_signal.is_signed = signal.get("is_signed", False)

        # Set signal minimum, if Null try to guess minimum
        if "min" in signal:
            new_signal.minimum = signal["min"]
        else:
            sig_min = 0
            if "conversion" in signal:
                if not new_signal.is_signed and signal["conversion"]["is_float"]:
                    sig_min = 0.0
                elif new_signal.is_signed and signal["conversion"]["is_float"]:
                    sig_min = ((2 ** (new_signal.length - 1)) * -1) * signal["conversion"]["scale"]
            elif new_signal.is_signed:
                sig_min = (2 ** (new_signal.length - 1)) * -1
            new_signal.minimum = sig_min

        # Set signal maximum, if Null try to guess maximum
        if "max" in signal:
            new_signal.maximum = signal["max"]
        else:
            sig_max = 2 ** (new_signal.length) - 1
            if "conversion" in signal:
                if not new_signal.is_signed and signal["conversion"]["is_float"]:
                    sig_max = (2 ** (new_signal.length) - 1) * signal["conversion"]["scale"]
                elif new_signal.is_signed and signal["conversion"]["is_float"]:
                    sig_max = (2 ** (new_signal.length - 1) - 1) * signal["conversion"]["scale"]
            elif new_signal.is_signed:
                sig_max = 2 ** (new_signal.length - 1) - 1
            new_signal.maximum = sig_max

        # Set its initial value, if Null assume minimum
        new_signal.initial = signal.get("initial", new_signal.minimum)

        # Set if the signal is the multiplexer ID field
        if "is_multiplexer" in signal:
            new_signal.is_multiplexer = signal["is_multiplexer"]

        # Set the sub ID and the controller if it has a multiplexer_signal
        if "multiplexer_signal" in signal:
            new_signal.multiplexer_signal = signal["multiplexer_signal"]
            new_signal.multiplexer_ids = signal["multiplexer_ids"]

        if "comment" in signal:
            new_signal.comment = signal["comment"]

        if "units" in signal:
            new_signal.unit = signal["units"]
        new_signal_dict[new_signal.name] = new_signal

    list_of_cantools_msgs = []

    for message in can_json_input["messages"]:
        message_info = can_json_input["messages"][message]
        signals = [new_signal_dict[s] for s in message_info["signals"]]

        senders = message_info.get("senders", [])

        if isinstance(senders, str):
            senders = [senders]

        for sender in senders:
            if sender not in nodes:
                nodes.append(sender)

        new_message = cantools.db.Message(
            frame_id=message_info["id"],
            name=message,
            length=message_info["length"],
            signals=signals,
            senders=message_info.get("senders"),
        )
        if "comment" in message_info:
            new_message.comment = message_info["comment"]
        new_message.is_extended_frame = bool(message_info.get("is_extended_frame"))
        if new_message.frame_id > 2047:
            new_message.is_extended_frame = True
        if "bus_name" in message_info:
            new_message.bus_name = message_info["bus_name"]
        list_of_cantools_msgs.append(new_message)

    list_of_cantools_msgs.extend(extra_messages)
    for name in extra_nodes:
        if name not in nodes:
            nodes.append(name)

    for db in dbs:
        for message in db.messages:
            list_of_cantools_msgs.append(message)

        for node in db.nodes:
            name = node.name
            if name not in nodes:
                nodes.append(name)

    if buses is None:
        buses = [cantools.db.Bus("KSX", "can bus of KSU motorsports vehicles", 500000)]

    node_objs = [cantools.db.Node(name) for name in nodes]

    return cantools.db.Database(list_of_cantools_msgs, nodes=node_objs, buses=buses)


def json_gen(infile, outfile, dbs):
    """infile: the descriptor JSON; outfile: the DBC's path without .dbc; dbs: keywords
    of the DBCs in dbc-files/ to add."""
    db_list = [get_dbc_files(arg) for arg in dbs]
    cantools_json_to_dbc(input_json=infile, outfilename=outfile, dbs=db_list)


if __name__ == "__main__":
    # json_to_dbc.py <descriptor.json> <output path without .dbc> <dbc keyword>...
    print(sys.argv)
    json_gen(sys.argv[1], sys.argv[2], sys.argv[3:])
