// ksu_autonomy: the driverless stack. For now only its heartbeat: the transport, the
// recorder and replay come first (AUTONOMY.md, step 1); its stages come in later steps.
#include <spdlog/spdlog.h>

#include <chrono>
#include <iostream>
#include <thread>

#include "ksu/autonomy/v1/heartbeat.pb.h"
#include "ksu_autonomy/app.hpp"
#include "ksu_autonomy/clock.hpp"
#include "ksu_autonomy/liveliness.hpp"
#include "ksu_autonomy/transport.hpp"

#ifndef KSU_AUTONOMY_REV
#define KSU_AUTONOMY_REV "unknown"
#endif

namespace {

constexpr const char* kUsage =
    R"(Usage: ksu_autonomy [--for SEC] [--run NAME] [--connect LOC] [--listen LOC] [--no-scout]

  --for SEC       stop after SEC seconds
)";

}  // namespace

int main(int argc, char** argv) {
  using namespace ksu_autonomy;
  SessionOptions options;
  double duration = 0;
  try {
    Args args(argc, argv, {"for"}, {"help"});
    if (args.has("help") || !args.positional().empty()) {
      std::cerr << kUsage << kSessionUsage;
      return args.has("help") ? 0 : 1;
    }
    options = session_options(args);
    duration = args.get_number("for", 0);
  } catch (const std::invalid_argument& e) {
    std::cerr << e.what() << "\n" << kUsage << kSessionUsage;
    return 1;
  }

  install_stop_handlers();
  Session session(options);
  Alive alive(session, "stack");  // ksu/<run>/@alive/stack
  Publisher publisher(session);
  spdlog::info("ksu_autonomy {} publishing under {}", KSU_AUTONOMY_REV, session.prefix());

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
