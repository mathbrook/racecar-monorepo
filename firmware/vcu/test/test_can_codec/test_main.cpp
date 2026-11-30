// The CAN codec (protocols/can) as the VCU's build compiles it, against the
// car's test vectors: values to bytes and bytes to values, as cantools has
// them, the codec's rounding and saturation, and sealed protected frames
// (protocols/can/gen_tool/vectors.py). protocols/can replays them too;
// this is the VCU's flags and compiler agreeing.
#include <sim_test_main.hpp>

#include <cmath>
#include <cstdlib>
#include <fstream>
#include <ksu_can.hpp>
#include <sstream>
#include <string>
#include <vector>

namespace {

std::string hex(const uint8_t *d, size_t n) {
  static const char *digits = "0123456789abcdef";
  std::string s;
  for (size_t i = 0; i < n; i++) {
    s += digits[d[i] >> 4];
    s += digits[d[i] & 15];
  }
  return s;
}

int index_of(const ksu::can::SignalDef *sigs, size_t n, const std::string &name) {
  for (size_t i = 0; i < n; i++)
    if (name == sigs[i].name)
      return int(i);
  return -1;
}

} // namespace

TEST_CASE("the codec encodes and decodes the car's vectors as cantools does") {
  std::ifstream in(KSU_CAN_VECTORS);
  REQUIRE(in.good());
  std::string line;
  size_t vectors = 0;
  while (std::getline(in, line)) {
    // Q: a receiver's sequences, replayed by protocols/can's and daq's builds
    if (line.empty() || line[0] == '#' || line[0] == 'Q')
      continue;
    std::istringstream words(line);
    std::string kind, name, want, pair;
    words >> kind >> name >> want;
    unsigned counter = 0; // S: sealed with this counter (a protected message)
    if (kind == "S")
      words >> counter;
    std::vector<std::pair<std::string, std::string>> values;
    while (words >> pair) {
      const size_t eq = pair.find('=');
      values.emplace_back(pair.substr(0, eq), pair.substr(eq + 1));
    }
    CAPTURE(line);
    const bool known = ksu::can::by_name(name.c_str(), [&](auto msg) {
      using M = decltype(msg);
      for (const auto &[sig, text] : values) {
        const int i = index_of(M::kSignals, M::kSignalCount, sig);
        REQUIRE(i >= 0);
        REQUIRE(msg.set(size_t(i), text.c_str()));
      }
      uint8_t data[64] = {}; // CAN FD's longest frame
      const uint8_t n = msg.encode(data);
      if constexpr (M::kCrcSignal >= 0 && M::kCounterSignal >= 0)
        if (kind == "S")
          ksu::can::seal<M>(data, uint8_t(counter));
      CHECK(hex(data, n) == want);
      if (kind != "R")
        return;
      M back;
      REQUIRE(back.decode(data, n));
      for (const auto &[sig, text] : values) {
        const size_t i = size_t(index_of(M::kSignals, M::kSignalCount, sig));
        if (M::exact(i)) {
          M expect;
          expect.set(i, text.c_str());
          CHECK(back.get_bits(i) == expect.get_bits(i));
        } else {
          CHECK(std::fabs(back.get(i) - std::strtod(text.c_str(), nullptr)) <=
                std::fabs(M::kSignals[i].scale) * 1e-6 + 1e-12);
        }
      }
    });
    CHECK(known);
    vectors++;
  }
  CHECK(vectors > 500);
}
