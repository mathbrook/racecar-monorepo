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
  if (!s.is_signed)
    return 0;
  // 1 << 63 overflows an int64_t
  return s.length >= 64 ? INT64_MIN : -(int64_t(1) << (s.length - 1));
}
inline int64_t raw_max(const SignalDef &s) {
  if (s.is_signed)
    return s.length >= 64 ? INT64_MAX : (int64_t(1) << (s.length - 1)) - 1;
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


// --- The runtime: protection, freshness, schedules (protocols/DESIGN.md step 3) --------
//
// What the spec says about a message beyond its bits (messages.yaml's every, stale_after,
// protect), as each message struct's kEveryMs, kStaleAfterMs, kCrcSignal and kCounterSignal.

// CRC-8 SAE J1850 (AUTOSAR's CRC8): poly 0x1D, init 0xFF, final xor 0xFF
constexpr uint8_t crc8_j1850_update(uint8_t crc, uint8_t byte) {
  crc ^= byte;
  for (int i = 0; i < 8; i++)
    crc = uint8_t(crc & 0x80 ? (crc << 1) ^ 0x1D : crc << 1);
  return crc;
}

namespace detail {

// Whether frame byte b holds any of signal s's bits
inline bool in_signal(uint16_t b, const SignalDef &s) {
  for (uint8_t i = 0; i < s.length; i++)
    if (position(s, i).byte == b)
      return true;
  return false;
}

} // namespace detail

// A protected message's CRC: over its ID (2 bytes, little-endian, so a frame can't pass
// under another ID) and every byte of the frame but the CRC's own
template <class M> uint8_t frame_crc(const uint8_t *data) {
  static_assert(M::kCrcSignal >= 0, "only a protected message has a CRC");
  const SignalDef &crc = M::kSignals[M::kCrcSignal];
  uint8_t c = 0xFF;
  c = crc8_j1850_update(c, uint8_t(M::kId));
  c = crc8_j1850_update(c, uint8_t(M::kId >> 8));
  for (uint16_t b = 0; b < M::kLength; b++)
    if (!detail::in_signal(b, crc))
      c = crc8_j1850_update(c, data[b]);
  return uint8_t(c ^ 0xFF);
}

// Fill in an encoded protected frame's counter, then its CRC
template <class M> void seal(uint8_t *data, uint8_t counter) {
  static_assert(M::kCrcSignal >= 0 && M::kCounterSignal >= 0, "only a protected message is sealed");
  const SignalDef &n = M::kSignals[M::kCounterSignal];
  detail::set_raw(data, n, counter & detail::mask(n.length));
  detail::set_raw(data, M::kSignals[M::kCrcSignal], frame_crc<M>(data));
}

template <class M> bool crc_ok(const uint8_t *data, uint8_t len) {
  return len >= M::kLength &&
         detail::get_raw(data, len, M::kSignals[M::kCrcSignal]) == frame_crc<M>(data);
}

template <class M> uint8_t counter_of(const uint8_t *data, uint8_t len) {
  return uint8_t(detail::get_raw(data, len, M::kSignals[M::kCounterSignal]));
}

// Every bit of the frame outside its signals is 0: the signals that are in it (for a
// multiplexed message, those of the multiplexer's value in this frame)
template <class M> bool unused_bits_clear(const uint8_t *data, uint8_t len) {
  if (len < M::kLength)
    return false;
  int mux = -1;
  for (size_t s = 0; s < M::kSignalCount; s++)
    if (M::kSignals[s].multiplexer)
      mux = int(s);
  const int64_t mux_value = mux >= 0 ? int64_t(detail::get_raw(data, len, M::kSignals[mux])) : 0;
  uint8_t used[M::kLength > 0 ? M::kLength : 1] = {};
  for (size_t s = 0; s < M::kSignalCount; s++) {
    const SignalDef &sig = M::kSignals[s];
    bool present = sig.mux_id_count == 0 || mux < 0;
    for (uint8_t k = 0; k < sig.mux_id_count && !present; k++)
      present = sig.mux_ids[k] == mux_value;
    if (!present)
      continue;
    for (uint8_t i = 0; i < sig.length; i++) {
      const detail::BitPos p = detail::position(sig, i);
      used[p.byte] = uint8_t(used[p.byte] | (1u << p.bit));
    }
  }
  for (uint8_t b = 0; b < M::kLength; b++)
    if (data[b] & uint8_t(~used[b]))
      return false;
  return true;
}

// Sending message M: its schedule (kEveryMs) and, if protected, its counter
template <class M> class Tx {
public:
  M msg; // set its fields; encode() sends what's here

  // Whether one is due at now_ms. Each one is due a period after the last was due, not after
  // it was sent, so the rate doesn't drift; after a long gap it starts again from now
  bool due(uint32_t now_ms) {
    static_assert(M::kEveryMs > 0, "a message without `every` isn't on a schedule");
    if (!started_) {
      started_ = true;
      next_ms_ = now_ms;
    }
    if (int32_t(now_ms - next_ms_) < 0)
      return false;
    next_ms_ += M::kEveryMs;
    if (int32_t(now_ms - next_ms_) >= 0)
      next_ms_ = now_ms + M::kEveryMs;
    return true;
  }

  // The frame, sealed if the message is protected (the counter moving on each time). Returns
  // its length
  uint8_t encode(uint8_t *data) {
    const uint8_t n = msg.encode(data);
    if constexpr (M::kCrcSignal >= 0 && M::kCounterSignal >= 0) {
      seal<M>(data, counter_);
      counter_ = uint8_t((counter_ + 1) & detail::mask(M::kSignals[M::kCounterSignal].length));
    }
    return n;
  }

  // The next frame's counter: a sender that restarts starts it where it likes
  void set_counter(uint8_t c) { counter_ = c; }

private:
  bool started_ = false;
  uint32_t next_ms_ = 0;
  uint8_t counter_ = 0;
};

// Receiving message M: the last good one, and whether it can be trusted.
//
// Two questions, kept apart:
// - fresh(): a good frame within kStaleAfterMs, so msg is recent enough to use.
// - valid(): the stream can be trusted. For a protected message (protect in the spec),
//   kConfirm good frames in sequence after the first, with no bad frame and no silence
//   since; for an unprotected one, the same as fresh().
//
// A protected message's frame is good when it's exactly kLength bytes, its CRC matches,
// every bit outside its signals is 0, and its counter is 1 to kMaxLost + 1 on from the last
// good one's. Anything else is a fault: the run breaks (valid() is false until it's earned
// again), and the fault is latched until take_fault() reads it, so a bad frame with a good
// one right behind it is never missed.
//
// After a silence (longer than kStaleAfterMs) or a counter that jumped, the next good frame
// starts the sequence afresh rather than being judged against the old one: a sender that
// restarted counts from anywhere. Settling again before valid() is what keeps a stuck sender
// out: a frozen frame repeated past stale_after starts afresh every time and never settles,
// and repeated within it, its counter doesn't move.
template <class M> class Rx {
public:
  enum Status : uint8_t {
    OK,
    BAD_LENGTH,  // shorter than kLength (or, protected, not exactly kLength)
    BAD_CRC,     // protected, and the CRC doesn't match
    BAD_COUNTER, // protected, and the counter didn't move on by 1 to kMaxLost + 1
    BAD_LAYOUT,  // protected, and a bit outside its signals is set
  };
  static constexpr bool kProtected = M::kCrcSignal >= 0 && M::kCounterSignal >= 0;

  M msg;            // the last good one
  Status last = OK; // what the last frame was

  // A frame of M's ID. On anything but OK, msg stays as it was
  Status on_frame(const uint8_t *data, uint8_t len, uint32_t now_ms) {
    if (len < M::kLength || (kProtected && len != M::kLength))
      return fault(BAD_LENGTH);
    if constexpr (kProtected) {
      if (!crc_ok<M>(data, len))
        return fault(BAD_CRC);
      if (!unused_bits_clear<M>(data, len))
        return fault(BAD_LAYOUT);
      if (!fresh(now_ms))
        in_sequence_ = false; // a silence: start afresh
      const uint8_t c = counter_of<M>(data, len);
      if (in_sequence_) {
        const uint8_t mask = uint8_t(detail::mask(M::kSignals[M::kCounterSignal].length));
        const uint8_t ahead = uint8_t((c - counter_) & mask);
        if (ahead < 1 || ahead > M::kMaxLost + 1) {
          in_sequence_ = false; // the next good frame starts afresh; this one isn't adopted
          return fault(BAD_COUNTER);
        }
      } else {
        run_ = 0;
      }
      in_sequence_ = true;
      counter_ = c;
      if (run_ <= M::kConfirm && ++run_ > M::kConfirm)
        valid_since_ms_ = now_ms;
    }
    if constexpr (!kProtected)
      if (!fresh(now_ms))
        valid_since_ms_ = now_ms; // valid again from here
    msg.decode(data, len);
    heard_ = true;
    heard_ms_ = now_ms;
    return last = OK;
  }

  bool heard() const { return heard_; }
  uint32_t heard_ms() const { return heard_ms_; }
  // A good one within kStaleAfterMs (any good one, for a message without stale_after)
  bool fresh(uint32_t now_ms) const {
    return heard_ && (M::kStaleAfterMs == 0 || now_ms - heard_ms_ <= M::kStaleAfterMs);
  }
  // Fresh, and (protected) settled, with no fault since
  bool valid(uint32_t now_ms) const {
    if constexpr (kProtected)
      return fresh(now_ms) && run_ > M::kConfirm;
    return fresh(now_ms);
  }
  // When it last became valid (meaningful while valid())
  uint32_t valid_since_ms() const { return valid_since_ms_; }
  // The first fault since the last call (OK if none), clearing it
  Status take_fault() {
    const Status f = fault_;
    fault_ = OK;
    return f;
  }
  // Bad frames ever, saturating
  uint8_t bad_frames() const { return bad_; }

private:
  Status fault(Status s) {
    run_ = 0;
    if (fault_ == OK)
      fault_ = s;
    if (bad_ < 255)
      bad_++;
    return last = s;
  }

  bool heard_ = false;
  uint32_t heard_ms_ = 0;
  uint32_t valid_since_ms_ = 0;
  bool in_sequence_ = false; // counter_ is a good frame's, to judge the next against
  uint8_t counter_ = 0;
  uint8_t run_ = 0; // good frames in sequence, up to kConfirm + 1
  Status fault_ = OK;
  uint8_t bad_ = 0;
};

} // namespace ksu::can
