// The C++ codec against the test vectors (gen_tool/vectors.py: cantools' bytes for given
// values, the codec's rounding and saturation, and sealed protected frames), and the core's
// own rules. Built once per car with that car's ksu_can.hpp:
//
//   test_codec <vectors.txt>
//
// Any implementation of the protocol replays the same file (the VCU's and daq's builds of
// this codec do).

#include "ksu_can.hpp"

#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace ksu::can;

static int failures = 0;

#define CHECK(cond, ...)                                                       \
  do {                                                                         \
    if (!(cond)) {                                                             \
      failures++;                                                              \
      std::fprintf(stderr, "FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond);     \
      std::fprintf(stderr, __VA_ARGS__);                                       \
      std::fprintf(stderr, "\n");                                              \
    }                                                                          \
  } while (0)

static std::string hex(const uint8_t *d, size_t n) {
  static const char *digits = "0123456789abcdef";
  std::string s;
  for (size_t i = 0; i < n; i++) {
    s += digits[d[i] >> 4];
    s += digits[d[i] & 15];
  }
  return s;
}

static std::vector<uint8_t> unhex(const std::string &s) {
  std::vector<uint8_t> out;
  for (size_t i = 0; i + 1 < s.size(); i += 2)
    out.push_back(uint8_t(std::strtoul(s.substr(i, 2).c_str(), nullptr, 16)));
  return out;
}

static int signal_index(const SignalDef *sigs, size_t n, const std::string &name) {
  for (size_t i = 0; i < n; i++)
    if (name == sigs[i].name)
      return int(i);
  return -1;
}

// A receiver's sequence (Q lines, one scenario's, in order) through a new Rx
static void replay_sequence(const std::vector<std::string> &steps) {
  std::string kind, name;
  std::istringstream(steps.front()) >> kind >> name;
  const bool known = by_name(name.c_str(), [&](auto msg) {
    using M = decltype(msg);
    static const char *const names[] = {"OK", "BAD_LENGTH", "BAD_CRC", "BAD_COUNTER",
                                        "BAD_LAYOUT"};
    Rx<M> rx;
    for (const std::string &step : steps) {
      std::istringstream w(step);
      std::string k, n, scenario, frame, status, fault;
      uint32_t now = 0;
      int fresh = 0, valid = 0;
      w >> k >> n >> scenario >> now >> frame >> status >> fresh >> valid >> fault;
      if (frame != "-") {
        std::vector<uint8_t> d = unhex(frame);
        const uint8_t len = uint8_t(d.size());
        d.resize(d.size() + 1); // never empty, for data()
        const auto got = rx.on_frame(d.data(), len, now);
        CHECK(status == names[got], "%s: on_frame %s", step.c_str(), names[got]);
      }
      CHECK(rx.fresh(now) == (fresh != 0), "%s: fresh() %d", step.c_str(), int(rx.fresh(now)));
      CHECK(rx.valid(now) == (valid != 0), "%s: valid() %d", step.c_str(), int(rx.valid(now)));
      if (fault != "-") {
        const auto f = rx.take_fault();
        CHECK(fault == names[f], "%s: take_fault() %s", step.c_str(), names[f]);
      }
    }
  });
  CHECK(known, "no message %s", name.c_str());
}

static void replay(const std::string &path) {
  std::ifstream in(path);
  CHECK(in.good(), "can't read %s", path.c_str());
  std::string line;
  size_t lines = 0;
  std::vector<std::string> sequence; // the Q lines of one scenario, so far
  std::string sequence_key;
  while (std::getline(in, line)) {
    if (line.empty() || line[0] == '#')
      continue;
    lines++;
    if (line[0] == 'Q') {
      std::string k, n, scenario;
      std::istringstream(line) >> k >> n >> scenario;
      if (!sequence.empty() && n + " " + scenario != sequence_key) {
        replay_sequence(sequence);
        sequence.clear();
      }
      sequence_key = n + " " + scenario;
      sequence.push_back(line);
      continue;
    }
    std::istringstream words(line);
    std::string kind, name, data_hex, pair;
    words >> kind >> name >> data_hex;
    unsigned counter = 0; // S: the counter it's sealed with
    if (kind == "S")
      words >> counter;
    std::vector<std::pair<std::string, std::string>> values;
    while (words >> pair) {
      const size_t eq = pair.find('=');
      values.emplace_back(pair.substr(0, eq), pair.substr(eq + 1));
    }
    const std::vector<uint8_t> want = unhex(data_hex);

    const bool known = by_name(name.c_str(), [&](auto msg) {
      using M = decltype(msg);
      for (const auto &[sig, text] : values) {
        const int i = signal_index(M::kSignals, M::kSignalCount, sig);
        CHECK(i >= 0, "%s: no signal %s", name.c_str(), sig.c_str());
        if (i >= 0)
          CHECK(msg.set(size_t(i), text.c_str()), "%s.%s = %s", name.c_str(),
                sig.c_str(), text.c_str());
      }
      uint8_t got[64] = {}; // CAN FD's longest frame
      const uint8_t n = msg.encode(got);
      if (kind == "S") {
        // Sealed: the counter and CRC in place, and any one bit changed fails the CRC
        if constexpr (M::kCrcSignal >= 0 && M::kCounterSignal >= 0) {
          seal<M>(got, uint8_t(counter));
          CHECK(crc_ok<M>(got, n), "%s: its own seal fails", name.c_str());
          for (uint8_t b = 0; b < n; b++) {
            got[b] ^= 0x10;
            CHECK(!crc_ok<M>(got, n), "%s: byte %u changed, CRC still ok", name.c_str(), b);
            got[b] ^= 0x10;
          }
        } else {
          CHECK(false, "%s: S vector for an unprotected message", name.c_str());
        }
      }
      CHECK(n == want.size() && hex(got, n) == data_hex, "%s: encode %s, want %s (%s)",
            name.c_str(), hex(got, n).c_str(), data_hex.c_str(), line.c_str());
      if (kind != "R")
        return;
      M back;
      CHECK(back.decode(want.data(), uint8_t(want.size())), "%s: decode", name.c_str());
      for (const auto &[sig, text] : values) {
        const int i = signal_index(M::kSignals, M::kSignalCount, sig);
        if (i < 0)
          continue;
        if (M::exact(size_t(i))) {
          M expect;
          expect.set(size_t(i), text.c_str());
          CHECK(back.get_bits(size_t(i)) == expect.get_bits(size_t(i)),
                "%s.%s: decode %llu, want %s", name.c_str(), sig.c_str(),
                (unsigned long long)back.get_bits(size_t(i)), text.c_str());
        } else {
          const double want_v = std::strtod(text.c_str(), nullptr);
          const double tol = std::fabs(M::kSignals[i].scale) * 1e-6 + 1e-12;
          CHECK(std::fabs(back.get(size_t(i)) - want_v) <= tol, "%s.%s: decode %.17g, want %s",
                name.c_str(), sig.c_str(), back.get(size_t(i)), text.c_str());
        }
      }
    });
    CHECK(known, "no message %s", name.c_str());
  }
  if (!sequence.empty())
    replay_sequence(sequence);
  CHECK(lines > 0, "no vectors in %s", path.c_str());
  std::printf("%s (%s): %zu vectors\n", path.c_str(), kCar, lines);
}

// A hand-made multiplexed message whose groups differ (no car has one yet)
inline constexpr int32_t kGroup0[] = {0}, kGroup1[] = {1};
inline constexpr SignalDef kMuxedSignals[] = {
    {"g", 0, 8, false, false, 1.0, 0.0, 0, 255, true, nullptr, 0},
    {"a", 8, 16, false, false, 1.0, 0.0, 0, 65535, false, kGroup0, 1},
    {"b", 8, 8, false, false, 1.0, 0.0, 0, 255, false, kGroup1, 1},
};
struct Muxed {
  static constexpr uint8_t kLength = 8;
  static constexpr size_t kSignalCount = 3;
  static constexpr const SignalDef *kSignals = kMuxedSignals;
};

// The core's rules, on hand-made signals
static void core() {
  // Little-endian 12 bits from bit 4, unsigned, scale 0.5
  const SignalDef le{"le", 4, 12, false, false, 0.5, 0.0, 0, 0, false, nullptr, 0};
  uint8_t d[8] = {};
  set_physical(d, le, 100.0); // raw 200 = 0x0C8 -> bits 4..15
  CHECK(d[0] == 0x80 && d[1] == 0x0C, "le placement %s", hex(d, 2).c_str());
  CHECK(get_physical(d, 8, le) == 100.0, "le back");

  // Big-endian (Motorola) 16 bits, MSB at bit 7 of byte 0: bytes 0-1, MSB first
  const SignalDef be{"be", 7, 16, true, false, 1.0, 0.0, 0, 0, false, nullptr, 0};
  uint8_t e[8] = {};
  set_physical(e, be, 0x1234);
  CHECK(e[0] == 0x12 && e[1] == 0x34, "be placement %s", hex(e, 2).c_str());

  // Signed: sign extension, and saturation at both ends
  const SignalDef s8{"s8", 0, 8, false, true, 1.0, 0.0, 0, 0, false, nullptr, 0};
  uint8_t f[8] = {};
  set_physical(f, s8, -1);
  CHECK(f[0] == 0xFF && get_physical(f, 8, s8) == -1.0, "signed -1");
  set_physical(f, s8, 1000);
  CHECK(f[0] == 0x7F, "saturates high: %02x", f[0]);
  set_physical(f, s8, -1000);
  CHECK(f[0] == 0x80, "saturates low: %02x", f[0]);

  // Rounding to nearest, halves away from zero; NaN as 0
  const SignalDef r{"r", 0, 8, false, false, 0.1, 0.0, 0, 0, false, nullptr, 0};
  uint8_t g[8] = {};
  set_physical(g, r, 0.25);
  CHECK(g[0] == 3, "0.25 / 0.1 rounds to 3: %u", g[0]);
  set_physical(g, r, NAN);
  CHECK(g[0] == 0, "NaN encodes as 0");

  // 64-bit raw: every bit through the integer path
  const SignalDef w{"w", 0, 64, false, false, 1.0, 0.0, 0, 0, false, nullptr, 0};
  uint8_t h[8] = {};
  detail::set_raw(h, w, detail::encode_unsigned64(0xFEDCBA9876543210ull, w));
  CHECK(detail::get_raw(h, 8, w) == 0xFEDCBA9876543210ull, "64-bit raw");

  // Signed 64-bit: the whole range, and saturation at it (no shift overflow)
  const SignalDef s64{"s64", 0, 64, false, true, 1.0, 0.0, 0, 0, false, nullptr, 0};
  CHECK(detail::raw_min(s64) == INT64_MIN && detail::raw_max(s64) == INT64_MAX, "s64 range");
  CHECK(detail::encode_physical(-1e300, s64) == uint64_t(INT64_MIN), "s64 saturates low");

  // A wide integer field with an offset (int64_t in generated code): offset applied, saturated
  const SignalDef u40{"u40", 0, 40, false, false, 1.0, 100.0, 0, 0, false, nullptr, 0};
  CHECK(detail::encode_integer(100, u40) == 0, "u40 offset");
  CHECK(detail::encode_integer(int64_t(1) << 50, u40) == detail::mask(40), "u40 saturates");
  CHECK(detail::decode_integer(5, u40) == 105, "u40 decodes with its offset");

  // Unused bits follow the multiplexer: group 0 uses bytes 1-2, group 1 only byte 1
  CHECK(unused_bits_clear<Muxed>(std::array<uint8_t, 8>{0, 0x34, 0x12}.data(), 8), "group 0");
  CHECK(!unused_bits_clear<Muxed>(std::array<uint8_t, 8>{1, 0x34, 0x12}.data(), 8), "group 1, byte 2");
  CHECK(unused_bits_clear<Muxed>(std::array<uint8_t, 8>{1, 0x34}.data(), 8), "group 1");
}

// The runtime, on the Pi's torque command (every car has it): protected, 10 ms, stale at 30
static void runtime() {
  using M = pi_torque_command;
  static_assert(M::kEveryMs == 10 && M::kStaleAfterMs == 30, "the spec's timing");
  static_assert(M::kCrcSignal >= 0 && M::kCounterSignal >= 0, "protected");

  // CRC-8 SAE J1850's check value: "123456789" -> 0x4B
  uint8_t c = 0xFF;
  for (const char ch : std::string("123456789"))
    c = crc8_j1850_update(c, uint8_t(ch));
  CHECK(uint8_t(c ^ 0xFF) == 0x4B, "check value %02x", c ^ 0xFF);

  // Sealed: counter in place, CRC over the ID and bytes 0-6 (byte 7 is the CRC)
  Tx<M> tx;
  tx.msg.pi_torque_ceiling = 123.4;
  tx.msg.pi_engage = true;
  tx.set_counter(9);
  uint8_t d[8] = {};
  CHECK(tx.encode(d) == 8, "length");
  CHECK(d[0] == 0xD2 && d[1] == 0x04 && d[2] == 1 && d[6] == 9, "%s", hex(d, 8).c_str());
  uint8_t want = 0xFF;
  want = crc8_j1850_update(want, uint8_t(M::kId));
  want = crc8_j1850_update(want, uint8_t(M::kId >> 8));
  for (int i = 0; i < 7; i++)
    want = crc8_j1850_update(want, d[i]);
  CHECK(d[7] == uint8_t(want ^ 0xFF), "crc %02x, want %02x", d[7], want ^ 0xFF);
  CHECK(unused_bits_clear<M>(d, 8), "unused bits");
  uint8_t spare[8];
  for (int i = 0; i < 8; i++)
    spare[i] = d[i];
  spare[3] = 0x01; // bytes 3-5 are no signal's
  CHECK(!unused_bits_clear<M>(spare, 8), "a set unused bit");

  // Received: the Tx's frames through an Rx (each fault and the settling are the Q
  // vectors' scenarios)
  static_assert(M::kMaxLost == 2 && M::kConfirm == 1, "the spec's defaults");
  Rx<M> rx;
  CHECK(rx.on_frame(d, 8, 1000) == Rx<M>::OK && rx.msg.pi_torque_ceiling > 123.3, "first");
  CHECK(rx.fresh(1000) && !rx.valid(1000), "fresh, not yet valid");
  tx.encode(d);
  CHECK(rx.on_frame(d, 8, 1010) == Rx<M>::OK && rx.valid(1010), "the next: valid");
  CHECK(rx.valid_since_ms() == 1010 && rx.take_fault() == Rx<M>::OK, "since then, no fault");

  // Scheduled every 10 ms from when each was due
  Tx<M> sched;
  int sent = 0;
  for (uint32_t t = 0; t < 100; t++)
    sent += sched.due(t);
  CHECK(sent == 10, "10 in 100 ms, got %d", sent);
}

int main(int argc, char **argv) {
  core();
  runtime();
  for (int i = 1; i < argc; i++)
    replay(argv[i]);
  if (failures) {
    std::fprintf(stderr, "%d failures\n", failures);
    return 1;
  }
  std::printf("ok\n");
  return 0;
}
