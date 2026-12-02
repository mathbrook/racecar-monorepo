// ksu_autonomy_record: everything on the given endpoints, into an MCAP file. A message of a
// type this build doesn't know is skipped (and said once), since its schema can't be written.
#include <spdlog/spdlog.h>

#include <chrono>
#include <iostream>
#include <set>

#include "ksu_autonomy/app.hpp"
#include "ksu_autonomy/clock.hpp"
#include "ksu_autonomy/mcap_log.hpp"
#include "ksu_autonomy/transport.hpp"

namespace {

constexpr const char* kUsage =
    R"(Usage: ksu_autonomy_record -o FILE --sub ENDPOINT... [--topic T...] [--count N] [--for SEC]

  -o, --out FILE  the MCAP file to write
  --sub ENDPOINT  an endpoint to record (connects); repeat for more
  --topic T       only these topics; repeat for more (default: all)
  --count N       stop after N messages
  --for SEC       stop after SEC seconds
)";

}  // namespace

int main(int argc, char** argv) {
  using namespace ksu_autonomy;
  std::vector<std::string> endpoints, topics;
  std::string out;
  double count = 0, duration = 0;
  try {
    // -o as a short form of --out
    std::vector<char*> argv2(argv, argv + argc);
    std::string out_flag = "--out";
    for (auto& a : argv2) {
      if (std::string(a) == "-o") a = out_flag.data();
    }
    Args args(static_cast<int>(argv2.size()), argv2.data(), {"out", "sub", "topic", "count", "for"},
              {"help"});
    if (args.has("help")) {
      std::cerr << kUsage;
      return 0;
    }
    endpoints = args.all("sub");
    topics = args.all("topic");
    out = args.get("out");
    count = args.get_number("count", 0);
    duration = args.get_number("for", 0);
    if (out.empty() || endpoints.empty() || !args.positional().empty()) {
      throw std::invalid_argument("needs -o FILE and at least one --sub ENDPOINT");
    }
  } catch (const std::invalid_argument& e) {
    std::cerr << e.what() << "\n" << kUsage;
    return 1;
  }

  install_stop_handlers();
  zmq::context_t context;
  Subscriber subscriber(context, endpoints, topics);
  McapRecorder recorder(out, {{"endpoints", [&] {
                                 std::string all;
                                 for (const auto& e : endpoints) all += (all.empty() ? "" : " ") + e;
                                 return all;
                               }()}});
  spdlog::info("recording {} endpoint(s) to {}", endpoints.size(), out);

  std::set<std::string> unknown;
  auto start = std::chrono::steady_clock::now();
  while (!g_stop) {
    if (count > 0 && recorder.written() >= count) break;
    if (duration > 0 && std::chrono::steady_clock::now() - start >= std::chrono::duration<double>(duration))
      break;
    auto envelope = subscriber.receive(std::chrono::milliseconds(100));
    if (!envelope) continue;
    if (!recorder.write(*envelope, now_ns()) && unknown.insert(envelope->type).second) {
      spdlog::warn("not recording {} on {}: this build doesn't know the type", envelope->type,
                   envelope->topic);
    }
  }
  recorder.close();
  spdlog::info("wrote {} messages to {}", recorder.written(), out);
  return 0;
}
