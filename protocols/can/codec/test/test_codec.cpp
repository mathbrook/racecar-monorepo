// The C++ codec against the test vectors (gen_tool/vectors.py: cantools' bytes for given
// values), and the core's own rules. Built once per car with that car's ksu_can.hpp:
//
//   test_codec <vectors.txt>
//
// Any implementation of the protocol replays the same file (the VCU's and daq's builds of
// this codec do).

#include "ksu_can.hpp"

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

static void replay(const std::string &path) {
  std::ifstream in(path);
  CHECK(in.good(), "can't read %s", path.c_str());
  std::string line;
  size_t lines = 0;
  while (std::getline(in, line)) {
    if (line.empty() || line[0] == '#')
      continue;
    lines++;
    std::istringstream words(line);
    std::string kind, name, data_hex, pair;
    words >> kind >> name >> data_hex;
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
      uint8_t got[8] = {};
      const uint8_t n = msg.encode(got);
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
  CHECK(lines > 0, "no vectors in %s", path.c_str());
  std::printf("%s (%s): %zu vectors\n", path.c_str(), kCar, lines);
}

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

}

int main(int argc, char **argv) {
  core();
  for (int i = 1; i < argc; i++)
    replay(argv[i]);
  if (failures) {
    std::fprintf(stderr, "%d failures\n", failures);
    return 1;
  }
  std::printf("ok\n");
  return 0;
}
