// ksu_autonomy_replay: an MCAP recording back onto an endpoint, at the pace it was recorded,
// as the sim or the car would send it. Its types needn't be ones this build knows.
#include <spdlog/spdlog.h>

#include <chrono>
#include <iostream>
#include <thread>

#include "ksu_autonomy/app.hpp"
#include "ksu_autonomy/mcap_log.hpp"
#include "ksu_autonomy/transport.hpp"

namespace {

constexpr const char* kUsage =
    R"(Usage: ksu_autonomy_replay FILE [--rate R] [--wait SEC] [--run NAME] [--connect LOC] [--listen LOC]
                           [--no-scout]

  --rate R       R times as fast as recorded (default 1); 0 as fast as possible,
                  when a slow subscriber may miss some
  --wait SEC      wait this long before the first message, so subscribers can connect
                  (default 0.5)
)";

}  // namespace

int main(int argc, char** argv) {
  using namespace ksu_autonomy;
  std::string file;
  SessionOptions options;
  double rate = 1, wait = 0.5;
  try {
    Args args(argc, argv, {"rate", "wait"}, {"help"});
    if (args.has("help")) {
      std::cerr << kUsage << kSessionUsage;
      return 0;
    }
    if (args.positional().size() != 1) throw std::invalid_argument("needs one FILE");
    file = args.positional()[0];
    options = session_options(args);
    rate = args.get_number("rate", 1);
    wait = args.get_number("wait", 0.5);
    if (rate < 0 || wait < 0) throw std::invalid_argument("--rate and --wait can't be negative");
  } catch (const std::invalid_argument& e) {
    std::cerr << e.what() << "\n" << kUsage << kSessionUsage;
    return 1;
  }

  install_stop_handlers();
  Session session(options);
  Publisher publisher(session);
  spdlog::info("replaying {} under {}", file, session.prefix());
  std::this_thread::sleep_for(std::chrono::duration<double>(wait));

  uint64_t sent = 0, first_ns = 0;
  auto start = std::chrono::steady_clock::now();
  try {
    read_mcap(file, [&](const RecordedMessage& recorded) {
      if (g_stop) return false;
      if (sent == 0) first_ns = recorded.log_ns;
      if (rate > 0) {
        auto offset = std::chrono::nanoseconds(static_cast<int64_t>((recorded.log_ns - first_ns) / rate));
        std::this_thread::sleep_until(start + offset);
      }
      publisher.publish(recorded.envelope);
      ++sent;
      return true;
    });
  } catch (const std::runtime_error& e) {
    spdlog::error("{}", e.what());
    return 1;
  }
  spdlog::info("replayed {} messages", sent);
  // Let the last messages leave before the socket closes
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  return 0;
}
