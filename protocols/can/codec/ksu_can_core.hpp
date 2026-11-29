#pragma once
// The CAN codec's hand-written core: bit placement, scaling and saturation for every
// message of every car. The generated part (gen_tool/codec.py: <car>/ksu_can.hpp) is only
// tables of these definitions and typed structs that call these functions, so this file is
// where the codec's behaviour lives (protocols/DESIGN.md, "Generated code").
//
// C++17, no heap, no exceptions: the VCU's Teensy build uses it as is.
//
// Behaviour, which every implementation of the protocol shares (the test vectors check):
// - physical -> raw: (value - offset) / scale, rounded to nearest (halves away from 0),
//   then saturated to what the field's bits hold. NaN encodes as 0.
// - raw -> physical: raw * scale + offset, raw sign-extended for a signed signal.
// - bit numbering is the DBC's: little-endian start is the LSB's bit; big-endian start is
//   the MSB's bit in DBC (Motorola) numbering.

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>

namespace ksu::can {

struct SignalDef {
  const char *name;
  uint16_t start;
  uint8_t length;
  bool big_endian;
  bool is_signed;
  double scale;
  double offset;
  double minimum; // declared range, physical (not enforced by the codec)
  double maximum;
  bool multiplexer;
  // present when the multiplexer is one of these values (mux_id_count of them); always
  // when there are none
  const int32_t *mux_ids;
  uint8_t mux_id_count;
};

struct MessageDef {
  const char *name;
  uint32_t id;
  bool extended;
  uint8_t length;
  const char *bus; // the physical bus (cars.toml), or nullptr
  const SignalDef *signals;
  uint8_t signal_count;
  int8_t multiplexer; // index of the multiplexer signal, -1 if none
};

namespace detail {

// The bit positions a signal covers, in transmission order of significance: bit i of the
// raw value (i = 0 is the LSB) sits at byte bit_byte(), bit bit_bit() of the frame.
struct BitPos {
  uint16_t byte;
  uint8_t bit;
};

inline BitPos position(const SignalDef &s, uint8_t i) {
  if (!s.big_endian) {
    const uint16_t b = uint16_t(s.start + i);
    return {uint16_t(b / 8), uint8_t(b % 8)};
  }
  // Motorola: start is the MSB, in DBC numbering (byte * 8 + bit, bit 7 = MSB of the
  // byte). Walk from the MSB down: within a byte towards bit 0, then the next byte's bit 7.
  const uint8_t from_msb = uint8_t(s.length - 1 - i);
  int byte = s.start / 8, bit = s.start % 8;
  for (uint8_t k = 0; k < from_msb; k++) {
    if (bit == 0) {
      bit = 7;
      byte++;
    } else {
      bit--;
    }
  }
  return {uint16_t(byte), uint8_t(bit)};
}

inline uint64_t get_raw(const uint8_t *data, uint8_t len, const SignalDef &s) {
  uint64_t raw = 0;
  for (uint8_t i = 0; i < s.length; i++) {
    const BitPos p = position(s, i);
    if (p.byte < len && (data[p.byte] >> p.bit) & 1u)
      raw |= uint64_t(1) << i;
  }
  return raw;
}

inline void set_raw(uint8_t *data, const SignalDef &s, uint64_t raw) {
  for (uint8_t i = 0; i < s.length; i++) {
    const BitPos p = position(s, i);
    const uint8_t mask = uint8_t(1u << p.bit);
    if ((raw >> i) & 1u)
      data[p.byte] |= mask;
    else
      data[p.byte] &= uint8_t(~mask);
  }
}

// The field's raw range, as signed values (for a 64-bit unsigned field, hi doesn't fit:
// the unsigned paths below handle it)
inline int64_t raw_min(const SignalDef &s) {
  return s.is_signed ? -(int64_t(1) << (s.length - 1)) : 0;
}
inline int64_t raw_max(const SignalDef &s) {
  if (s.is_signed)
    return (int64_t(1) << (s.length - 1)) - 1;
  return s.length >= 63 ? INT64_MAX : (int64_t(1) << s.length) - 1;
}

inline uint64_t mask(uint8_t length) {
  return length >= 64 ? ~uint64_t(0) : (uint64_t(1) << length) - 1;
}

// A raw value from its bits: sign-extended for a signed signal
inline int64_t to_signed(uint64_t raw, const SignalDef &s) {
  if (s.is_signed && s.length < 64 && (raw >> (s.length - 1)) & 1u)
    return int64_t(raw | ~mask(s.length));
  return int64_t(raw);
}

// Physical value -> the field's bits, rounded and saturated
inline uint64_t encode_physical(double value, const SignalDef &s) {
  if (std::isnan(value))
    return 0;
  const double r = std::round((value - s.offset) / s.scale);
  if (!s.is_signed && s.length == 64) {
    if (r <= 0)
      return 0;
    if (r >= 18446744073709551615.0)
      return ~uint64_t(0);
    return uint64_t(r);
  }
  const double lo = double(raw_min(s)), hi = double(raw_max(s));
  int64_t raw;
  if (r <= lo)
    raw = raw_min(s);
  else if (r >= hi)
    raw = raw_max(s);
  else
    raw = int64_t(r);
  return uint64_t(raw) & mask(s.length);
}

// An integer value (scale 1, a whole offset) -> the field's bits, exactly, saturated
inline uint64_t encode_integer(int64_t value, const SignalDef &s) {
  const int64_t off = int64_t(s.offset);
  // value - off without overflow, saturating
  int64_t raw;
  if (off > 0 && value < INT64_MIN + off)
    raw = INT64_MIN;
  else if (off < 0 && value > INT64_MAX + off)
    raw = INT64_MAX;
  else
    raw = value - off;
  if (raw < raw_min(s))
    raw = raw_min(s);
  if (raw > raw_max(s))
    raw = raw_max(s);
  return uint64_t(raw) & mask(s.length);
}

inline uint64_t encode_unsigned64(uint64_t value, const SignalDef &s) {
  return value & mask(s.length);
}

inline double decode_physical(uint64_t bits, const SignalDef &s) {
  if (!s.is_signed && s.length == 64)
    return double(bits) * s.scale + s.offset;
  return double(to_signed(bits, s)) * s.scale + s.offset;
}

inline int64_t decode_integer(uint64_t bits, const SignalDef &s) {
  return to_signed(bits, s) + int64_t(s.offset);
}

// Unsigned 64-bit from text, saturating: a negative value is 0
inline uint64_t parse_u64(const char *text, char **end) {
  const char *p = text;
  while (*p == ' ')
    p++;
  if (*p == '-') {
    std::strtoll(text, end, 10); // just to set end
    return 0;
  }
  return std::strtoull(text, end, 10);
}

// An integer into a narrower integer type, saturating (what a field's set() takes)
template <class T> T clamp_to(int64_t v) {
  using L = std::numeric_limits<T>;
  if (L::is_signed) {
    if (v < int64_t(L::min()))
      return L::min();
    if (v > int64_t(L::max()))
      return L::max();
    return T(v);
  }
  if (v < 0)
    return 0;
  if (sizeof(T) < 8 && uint64_t(v) > uint64_t(L::max()))
    return L::max();
  return T(v);
}

} // namespace detail

// A signal's bits in a frame, and the value they stand for: for tools that go by the
// tables (the logger, test vectors) rather than by the typed structs
inline double get_physical(const uint8_t *data, uint8_t len, const SignalDef &s) {
  return detail::decode_physical(detail::get_raw(data, len, s), s);
}

inline void set_physical(uint8_t *data, const SignalDef &s, double value) {
  detail::set_raw(data, s, detail::encode_physical(value, s));
}

// Two names the same (no <cstring>, for the boards)
constexpr bool same_name(const char *a, const char *b) {
  for (; *a && *a == *b; a++, b++) {
  }
  return *a == *b;
}

// The index of message M's signal by its DBC name, at compile time (SIZE_MAX if
// it has none): for code that goes by the tables, as generated code can
//   constexpr size_t i = signal_index<vcu_status>("vcu_power_limit_kw");
template <class M> constexpr size_t signal_index(const char *name) {
  for (size_t i = 0; i < M::kSignalCount; i++)
    if (same_name(M::kSignals[i].name, name))
      return i;
  return SIZE_MAX;
}

// Whether a signal is in the frame: always, or when the multiplexer says so
inline bool present(const MessageDef &m, const SignalDef &s, const uint8_t *data,
                    uint8_t len) {
  if (s.mux_id_count == 0 || m.multiplexer < 0)
    return true;
  const SignalDef &mux = m.signals[m.multiplexer];
  const int64_t value = int64_t(detail::get_raw(data, len, mux));
  for (uint8_t i = 0; i < s.mux_id_count; i++)
    if (s.mux_ids[i] == value)
      return true;
  return false;
}

} // namespace ksu::can
