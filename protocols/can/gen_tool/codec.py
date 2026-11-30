"""Generate a car's C++ codec from its database: <out>/<car>/ksu_can.hpp.

    python3 codec.py --out codec-output            # every car
    python3 codec.py --out codec-output --vehicle rwd_emrax

The header has every message the car's DBC has (ours and its devices'): a table of each
message's signals (ksu::can::SignalDef, from ../codec/ksu_can_core.hpp), and a struct per
message with a typed field per signal, encode() and decode(). The behaviour is the core's;
this only lays out tables and calls it.

    ksu::can::vcu_status s;
    s.vcu_power_limit_kw = 80;
    uint8_t data[8];
    uint8_t len = s.encode(data);           // ksu::can::vcu_status::kId on the wire
    s.decode(data, len);

Field types: bool for an unsigned 1-bit signal, an integer for a signal with scale 1 and a
whole offset (the smallest type that holds its range), uint64_t for a 64-bit raw field,
double otherwise. A multiplexed message encodes the multiplexed signals of its
multiplexer's value only, and decode() leaves the others as they were.
"""
import argparse
import json
import os
import re

import spec

CPP_KEYWORDS = set("""
alignas alignof and and_eq asm auto bitand bitor bool break case catch char char8_t char16_t
char32_t class compl concept const consteval constexpr constinit const_cast continue co_await
co_return co_yield decltype default delete do double dynamic_cast else enum explicit export
extern false float for friend goto if inline int long mutable namespace new noexcept not not_eq
nullptr operator or or_eq private protected public register reinterpret_cast requires return
short signed sizeof static static_assert static_cast struct switch template this thread_local
throw true try typedef typeid typename union unsigned using virtual void volatile wchar_t while
xor xor_eq
""".split())
RESERVED_MEMBERS = {"encode", "decode", "get", "set", "exact", "get_bits", "kId", "kExtended", "kLength",
                    "kName", "kBus", "kSignalCount", "kSignals", "kEveryMs",
                    "kStaleAfterMs", "kCrcSignal", "kCounterSignal", "kMaxLost", "kConfirm"}


def ident(name: str) -> str:
    """A C++ identifier for a DBC name."""
    out = re.sub(r"\W", "_", name)
    if out[0].isdigit():
        out = "_" + out
    if out in CPP_KEYWORDS:
        out += "_"
    return out


def num(x) -> str:
    """A double literal that parses back to exactly x."""
    r = repr(float(x))
    return r if any(c in r for c in ".einf") else r + ".0"


def field_type(s) -> str:
    """The C++ type of a signal's field."""
    whole = s.scale == 1 and float(s.offset).is_integer()
    if not whole:
        return "double"
    if not s.is_signed and s.length == 1 and s.offset == 0:
        return "bool"
    if not s.is_signed and s.length == 64 and s.offset == 0:
        return "uint64_t"
    lo = (-(2 ** (s.length - 1)) if s.is_signed else 0) + int(s.offset)
    hi = ((2 ** (s.length - 1) - 1) if s.is_signed else 2 ** s.length - 1) + int(s.offset)
    for bits in (8, 16, 32):
        if lo >= 0 and hi < 2 ** bits:
            return f"uint{bits}_t"
        if -(2 ** (bits - 1)) <= lo and hi < 2 ** (bits - 1):
            return f"int{bits}_t"
    # Wider: int64_t, whose encode saturates and applies the offset. uint64_t is only the
    # whole 64-bit field above (encode_unsigned64 does neither)
    if -(2 ** 63) <= lo and hi < 2 ** 63:
        return "int64_t"
    raise ValueError(f"{s.name}: [{lo}, {hi}] fits no integer type")


def _mux_ids_name(m, s) -> str:
    return f"{ident(m.name)}_{ident(s.name)}_mux_ids"


def _mux_condition(field: str, ids) -> str:
    """C++ for: field is one of ids (as ranges)."""
    ids = sorted(ids)
    runs, start = [], ids[0]
    for a, b in zip(ids, ids[1:] + [None]):
        if b != a + 1:
            runs.append((start, a))
            start = b
    parts = [f"v == {a}" if a == b else f"(v >= {a} && v <= {b})" for a, b in runs]
    return f"[](int64_t v) {{ return {' || '.join(parts)}; }}(int64_t({field}))"


def _signal_def(m, s) -> str:
    mux = f"{_mux_ids_name(m, s)}, {len(s.multiplexer_ids)}" if s.multiplexer_ids else "nullptr, 0"
    lo = s.minimum if s.minimum is not None else float("nan")
    hi = s.maximum if s.maximum is not None else float("nan")
    rng = lambda x: "NAN" if x != x else num(x)  # noqa: E731
    return (f'    {{"{s.name}", {s.start}, {s.length}, {str(s.byte_order == "big_endian").lower()}, '
            f'{str(s.is_signed).lower()}, {num(s.scale)}, {num(s.offset)}, {rng(lo)}, {rng(hi)}, '
            f'{str(bool(s.is_multiplexer)).lower()}, {mux}}},')


def _encode_field(t: str, i: int, f: str) -> str:
    if t == "double":
        return f"detail::encode_physical({f}, kSignals[{i}])"
    if t == "uint64_t":
        return f"detail::encode_unsigned64({f}, kSignals[{i}])"
    if t == "bool":
        return f"detail::encode_integer({f} ? 1 : 0, kSignals[{i}])"
    return f"detail::encode_integer(int64_t({f}), kSignals[{i}])"


def _decode_field(t: str, i: int) -> str:
    bits = f"detail::get_raw(data, len, kSignals[{i}])"
    if t == "double":
        return f"detail::decode_physical({bits}, kSignals[{i}])"
    if t == "uint64_t":
        return bits
    if t == "bool":
        return f"{bits} != 0"
    return f"{t}(detail::decode_integer({bits}, kSignals[{i}]))"


def message_code(m, bus_of, rt: dict | None = None) -> tuple[str, str]:
    """(the signal table, the struct) of one message."""
    name = ident(m.name)
    if name in RESERVED_MEMBERS:
        raise ValueError(f"message name {m.name} clashes with the codec's API")
    sigs = list(m.signals)
    fields = []
    for s in sigs:
        f = ident(s.name)
        if f == name or f in RESERVED_MEMBERS:
            f += "_"
        fields.append(f)
    if len(set(fields)) != len(fields):
        raise ValueError(f"{m.name}: signal names collide as C++ identifiers")
    types = [field_type(s) for s in sigs]
    mux = next((i for i, s in enumerate(sigs) if s.is_multiplexer), -1)

    ids = [f"inline constexpr int32_t {_mux_ids_name(m, s)}[] = {{{', '.join(map(str, s.multiplexer_ids))}}};"
           for s in sigs if s.multiplexer_ids]
    table = ids + [f"inline constexpr SignalDef {name}_signals[] = {{"] + [_signal_def(m, s) for s in sigs] + ["};"]
    if not sigs:
        table = [f"inline constexpr const SignalDef *{name}_signals = nullptr;"]
    bus = bus_of(m)

    lines = [f"// {m.comment}".replace("\n", " ") if m.comment else f"// {m.name}"]
    lines.append(f"struct {name} {{")
    lines.append(f"  static constexpr uint32_t kId = 0x{m.frame_id:X};")
    lines.append(f"  static constexpr bool kExtended = {str(m.is_extended_frame).lower()};")
    lines.append(f"  static constexpr uint8_t kLength = {m.length};")
    lines.append(f'  static constexpr const char *kName = "{m.name}";')
    bus_literal = f'"{bus}"' if bus else "nullptr"
    lines.append(f"  static constexpr const char *kBus = {bus_literal};")
    lines.append(f"  static constexpr size_t kSignalCount = {len(sigs)};")
    lines.append(f"  static constexpr const SignalDef *kSignals = {name}_signals;")
    # The runtime's (ksu_can_core.hpp Tx/Rx): how often, how long it's good for, and its
    # protection's signals (-1: none). 0 ms: not periodic / never stale
    rt = rt or {}
    index = {s.name: i for i, s in enumerate(sigs)}
    lines.append(f"  static constexpr uint32_t kEveryMs = {rt.get('every_ms', 0)};")
    lines.append(f"  static constexpr uint32_t kStaleAfterMs = {rt.get('stale_after_ms', 0)};")
    lines.append(f"  static constexpr int kCrcSignal = {index[rt['crc8']] if rt.get('crc8') else -1};")
    lines.append(f"  static constexpr int kCounterSignal = {index[rt['counter']] if rt.get('counter') else -1};")
    lines.append(f"  static constexpr uint8_t kMaxLost = {rt.get('max_lost') or 0};")
    lines.append(f"  static constexpr uint8_t kConfirm = {rt.get('confirm') or 0};")
    lines.append("")
    for s, f, t in zip(sigs, fields, types):
        unit = f" [{s.unit}]" if s.unit else ""
        lines.append(f"  {t} {f} = {'false' if t == 'bool' else '0'};{f'  //{unit}' if unit else ''}")
    lines.append("")

    # encode
    lines.append("  // Into data (kLength bytes; unused bits 0). Returns kLength")
    lines.append("  uint8_t encode(uint8_t *data) const {")
    lines.append("    for (uint8_t i = 0; i < kLength; i++)")
    lines.append("      data[i] = 0;")
    for i, (s, f, t) in enumerate(zip(sigs, fields, types)):
        put = f"detail::set_raw(data, kSignals[{i}], {_encode_field(t, i, f)});"
        if s.multiplexer_ids and mux >= 0:
            lines.append(f"    if ({_mux_condition(fields[mux], s.multiplexer_ids)})")
            lines.append(f"      {put}")
        else:
            lines.append(f"    {put}")
    lines.append("    return kLength;")
    lines.append("  }")

    # decode
    lines.append("  // From a frame of this message: false (and nothing changed) if it's shorter")
    lines.append("  bool decode(const uint8_t *data, uint8_t len) {")
    lines.append("    if (len < kLength)")
    lines.append("      return false;")
    if not sigs:
        lines.append("    (void)data;")
    order = ([mux] if mux >= 0 else []) + [i for i in range(len(sigs)) if i != mux]
    for i in order:
        s, f, t = sigs[i], fields[i], types[i]
        get = f"{f} = {_decode_field(t, i)};"
        if s.multiplexer_ids and mux >= 0:
            lines.append(f"    if ({_mux_condition(fields[mux], s.multiplexer_ids)})")
            lines.append(f"      {get}")
        else:
            lines.append(f"    {get}")
    lines.append("    return true;")
    lines.append("  }")

    # by index, for tools and the test vectors
    lines.append("  // Signal i by index (kSignals' order), physical")
    lines.append("  double get(size_t i) const {")
    lines.append("    switch (i) {")
    for i, (f, t) in enumerate(zip(fields, types)):
        lines.append(f"    case {i}: return double({f});")
    lines.append("    default: return NAN;")
    lines.append("    }")
    lines.append("  }")
    lines.append("  // Signal i from text (an integer field takes it exactly); false if i or text is bad")
    lines.append("  bool set(size_t i, const char *text) {")
    lines.append("    char *end = nullptr;")
    lines.append("    switch (i) {")
    for i, (f, t) in enumerate(zip(fields, types)):
        if t == "double":
            conv = "std::strtod(text, &end)"
        elif t == "uint64_t":
            conv = "detail::parse_u64(text, &end)"
        elif t == "bool":
            conv = "std::strtoll(text, &end, 10) > 0"
        else:
            conv = f"detail::clamp_to<{t}>(std::strtoll(text, &end, 10))"
        lines.append(f"    case {i}: {f} = {conv}; break;")
    lines.append("    default: return false;")
    lines.append("    }")
    lines.append("    return end && *end == '\\0' && end != text;")
    lines.append("  }")
    lines.append("  // Whether signal i is an integer field (compare exactly), or a double")
    lines.append("  static constexpr bool exact(size_t i) {")
    exact = [i for i, t in enumerate(types) if t != "double"]
    lines.append("    switch (i) {")
    for i in exact:
        lines.append(f"    case {i}:")
    if exact:
        lines.append("      return true;")
    lines.append("    default: return false;")
    lines.append("    }")
    lines.append("  }")
    lines.append("  // Signal i of an integer field, exactly (0 for a double)")
    lines.append("  uint64_t get_bits(size_t i) const {")
    lines.append("    switch (i) {")
    for i, (f, t) in enumerate(zip(fields, types)):
        if t == "double":
            continue
        lines.append(f"    case {i}: return uint64_t({f});")
    lines.append("    default: return 0;")
    lines.append("    }")
    lines.append("  }")
    lines.append("};")
    return "\n".join(table), "\n".join(lines)


def header(car: str, db, cars: dict, rt: dict | None = None) -> str:
    def bus_of(m):
        return m.bus_name
    seen = {}
    for m in db.messages:
        n = ident(m.name)
        if n in seen:
            raise ValueError(f"{m.name} and {seen[n]} are both {n} in C++")
        seen[n] = m.name
    rt = rt or {}
    tables, structs = zip(*(message_code(m, bus_of, rt.get(m.name)) for m in db.messages)) if db.messages else ((), ())
    names = [ident(m.name) for m in db.messages]
    out = [
        "#pragma once",
        f"// The CAN codec for the car {car}: every message of its DBC. Generated by",
        "// protocols/can/gen_tool/codec.py from protocols/can/spec; don't edit.",
        "",
        "#include <cmath>",
        "#include <cstddef>",
        "#include <cstdint>",
        "#include <cstdlib>",
        "",
        "#include \"ksu_can_core.hpp\"",
        "",
        "// Which messages this car has, for code that only builds where they are",
        "// (#ifdef KSU_CAN_HAS_M166_Current_Info)",
        *[f"#define KSU_CAN_HAS_{n} 1" for n in names],
        "",
        "namespace ksu::can {",
        "",
        f'inline constexpr const char *kCar = "{car}";',
        "",
        "\n\n".join(tables),
        "",
        "\n\n".join(structs),
        "",
        "// Every message, in the DBC's order",
        "inline constexpr MessageDef kMessages[] = {",
    ]
    for m, n in zip(db.messages, names):
        mux = next((i for i, s in enumerate(m.signals) if s.is_multiplexer), -1)
        bus = f'"{m.bus_name}"' if m.bus_name else "nullptr"
        out.append(f'    {{"{m.name}", 0x{m.frame_id:X}, {str(m.is_extended_frame).lower()}, {m.length}, {bus}, '
                   f'{n}_signals, {len(m.signals)}, {mux}}},')
    out += [
        "};",
        f"inline constexpr size_t kMessageCount = {len(names)};",
        "",
        "// The definition of a frame ID; nullptr if none. An ID is one message's across the car:",
        "// the spec's checks see each bus's traffic, what the VCU forwards included, and DAQ",
        "// carries everything",
        "inline const MessageDef *find(uint32_t id, bool extended) {",
        "  for (const MessageDef &m : kMessages)",
        "    if (m.id == id && m.extended == extended)",
        "      return &m;",
        "  return nullptr;",
        "}",
        "",
        "// Decode a frame as each message with its ID (and bus, if given), calling f with the",
        "// typed struct. The number of messages it matched",
        "template <class F>",
        "int visit(uint32_t id, bool extended, const uint8_t *data, uint8_t len, F &&f,",
        "          const char *bus = nullptr) {",
        "  int n = 0;",
        "  auto on_bus = [bus](const char *b) { return !bus || !b || same_name(bus, b); };",
    ]
    for n in names:
        out.append(f"  if (id == {n}::kId && extended == {n}::kExtended && on_bus({n}::kBus)) {{")
        out.append(f"    {n} m;")
        out.append("    if (m.decode(data, len)) {")
        out.append("      f(m);")
        out.append("      n++;")
        out.append("    }")
        out.append("  }")
    out += ["  return n;", "}", "",
            "// Call f with a default message named name (the DBC's name); false if there's none",
            "template <class F> bool by_name(const char *name, F &&f) {"]
    for m, n in zip(db.messages, names):
        out.append(f'  if (same_name(name, "{m.name}")) {{')
        out.append(f"    {n} m;")
        out.append("    f(m);")
        out.append("    return true;")
        out.append("  }")
    out += ["  return false;", "}", "", "} // namespace ksu::can", ""]
    return "\n".join(out)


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
        path = os.path.join(args.out, car, "ksu_can.hpp")
        with open(path, "w") as f:
            f.write(header(car, db, cars, rt))
        # What the DBC can't say, for the Python API (python/ksu_can): the car's messages
        # that have any of it
        with open(os.path.join(args.out, car, "runtime.json"), "w") as f:
            json.dump({m.name: {k: v for k, v in rt[m.name].items() if v is not None} for m in db.messages
                       if any(rt.get(m.name, {}).values())}, f, indent=1, sort_keys=True)
            f.write("\n")
        print(f"{car}: {len(db.messages)} messages -> {path}")


if __name__ == "__main__":
    main()
