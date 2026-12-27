// ksu_autonomy_record: everything on the given endpoints, into an MCAP file. A message of a
// type this build doesn't know is skipped (and said once), since its schema can't be written. The sim's
// clock (lockstep.hpp) isn't recorded; with --sim-clock, messages are stamped with its time.
#include <spdlog/spdlog.h>

#include <chrono>
#include <iostream>
#include <optional>
#include <set>

#include "ksu_autonomy/app.hpp"
#include "ksu_autonomy/clock.hpp"
#include "ksu_autonomy/liveliness.hpp"
#include "ksu_autonomy/lockstep.hpp"
#include "ksu_autonomy/mcap_log.hpp"
#include "ksu_autonomy/transport.hpp"

namespace {

constexpr const char* kUsage =
    R"(Usage: ksu_autonomy_record -o FILE [--topic T...] [--exclude T...] [--count N] [--for SEC] [--sim-clock]
                            [--run NAME] [--connect LOC] [--listen LOC] [--no-scout]

  -o, --out FILE  the MCAP file to write
  --topic T       only these topics; repeat for more (default: all)
  --exclude T     not these topics (nor what's under them); repeat for more (a LiDAR's points: 13 MB/s)
  --count N       stop after N messages
  --for SEC       stop after SEC seconds
  --sim-clock     stamp with the sim's clock (ksu/<run>/clock, in lockstep), not the wall clock
)";

}  // namespace

int main(int argc, char** argv) {
  using namespace ksu_autonomy;
  std::vector<std::string> topics;
  std::vector<std::string> exclude{"clock"};  // the sim's clock isn't recorded
  SessionOptions options;
  std::string out;
  double count = 0, duration = 0;
  bool sim_clock = false;
  try {
    // -o as a short form of --out
    std::vector<char*> argv2(argv, argv + argc);
    std::string out_flag = "--out";
    for (auto& a : argv2) {
      if (std::string(a) == "-o") a = out_flag.data();
    }
    Args args(static_cast<int>(argv2.size()), argv2.data(), {"out", "topic", "exclude", "count", "for"},
              {"help", "sim-clock"});
    if (args.has("help")) {
      std::cerr << kUsage << kSessionUsage;
      return 0;
    }
    options = session_options(args);
    topics = args.all("topic");
    for (const auto& t : args.all("exclude")) {
      validate_topic(t);
      exclude.push_back(t);
    }
    out = args.get("out");
    count = args.get_number("count", 0);
    duration = args.get_number("for", 0);
    sim_clock = args.has("sim-clock");
    if (out.empty() || !args.positional().empty()) {
      throw std::invalid_argument("needs -o FILE");
    }
  } catch (const std::invalid_argument& e) {
    std::cerr << e.what() << "\n" << kUsage << kSessionUsage;
    return 1;
  }

  install_stop_handlers();
  Session session(options);
  Alive alive(session, "recorder");  // ksu/<run>/@alive/recorder
  Subscriber subscriber(session, topics, exclude);
  McapRecorder recorder(out, {{"prefix", session.prefix()}});
  std::optional<lockstep::Follower> clock;
  if (sim_clock) {
    clock.emplace(session);
  }
  spdlog::info("recording {} to {}", session.prefix(), out);

  std::set<std::string> unknown;
  auto start = std::chrono::steady_clock::now();
  while (!g_stop) {
    if (count > 0 && recorder.written() >= count) break;
    if (duration > 0 && std::chrono::steady_clock::now() - start >= std::chrono::duration<double>(duration))
      break;
    auto envelope = subscriber.receive(std::chrono::milliseconds(100));
    if (!envelope) continue;
    const uint64_t stamp = clock && clock->t_ns() != 0 ? clock->t_ns() : now_ns();
    if (!recorder.write(*envelope, stamp) && unknown.insert(envelope->type).second) {
      spdlog::warn("not recording {} on {}: this build doesn't know the type", envelope->type,
                   envelope->topic);
    }
  }
  recorder.close();
  spdlog::info("wrote {} messages to {}", recorder.written(), out);
  return 0;
}
