// ksu_autonomy: the driverless stack. For now only its heartbeat: the transport, the
// recorder and replay come first (AUTONOMY.md, step 1); its stages come in later steps.
#include <spdlog/spdlog.h>

#include <chrono>
#include <iostream>
#include <thread>

#include "ksu/autonomy/v1/heartbeat.pb.h"
#include "ksu_autonomy/app.hpp"
#include "ksu_autonomy/clock.hpp"
#include "ksu_autonomy/transport.hpp"

#ifndef KSU_AUTONOMY_REV
#define KSU_AUTONOMY_REV "unknown"
#endif

namespace {

constexpr const char* kUsage = R"(Usage: ksu_autonomy [--pub ENDPOINT] [--for SEC]

  --pub ENDPOINT  where the stack publishes (binds), default ipc:///tmp/ksu_autonomy
  --for SEC       stop after SEC seconds
)";

}  // namespace

int main(int argc, char** argv) {
  using namespace ksu_autonomy;
  std::string endpoint;
  double duration = 0;
  try {
    Args args(argc, argv, {"pub", "for"}, {"help"});
    if (args.has("help") || !args.positional().empty()) {
      std::cerr << kUsage;
      return args.has("help") ? 0 : 1;
    }
    endpoint = args.get("pub", "ipc:///tmp/ksu_autonomy");
    duration = args.get_number("for", 0);
  } catch (const std::invalid_argument& e) {
    std::cerr << e.what() << "\n" << kUsage;
    return 1;
  }

  install_stop_handlers();
  zmq::context_t context;
  Publisher publisher(context, endpoint);
  spdlog::info("ksu_autonomy {} publishing on {}", KSU_AUTONOMY_REV, endpoint);

  ksu::autonomy::v1::Heartbeat heartbeat;
  heartbeat.set_node("stack");
  heartbeat.set_revision(KSU_AUTONOMY_REV);
  auto start = std::chrono::steady_clock::now();
  auto next = start;
  while (!g_stop) {
    if (duration > 0 && std::chrono::steady_clock::now() - start >= std::chrono::duration<double>(duration)) {
      break;
    }
    heartbeat.mutable_header()->set_stamp_ns(now_ns());
    publisher.publish("heartbeat", heartbeat);
    heartbeat.mutable_header()->set_seq(heartbeat.header().seq() + 1);
    next += std::chrono::milliseconds(100);
    std::this_thread::sleep_until(next);
  }
  return 0;
}
