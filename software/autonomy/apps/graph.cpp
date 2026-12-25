// ksu_autonomy_graph: the live node graph of a run, from Zenoh's admin space and liveliness
// tokens (graph.hpp; sim/AUTONOMY.md "Beyond pub/sub"). Text by default, --json for a page.
#include "ksu_autonomy/graph.hpp"

#include <spdlog/spdlog.h>

#include <chrono>
#include <condition_variable>
#include <iostream>
#include <mutex>
#include <thread>

#include "ksu_autonomy/app.hpp"
#include "ksu_autonomy/liveliness.hpp"
#include "ksu_autonomy/transport.hpp"

namespace {

constexpr const char* kUsage = R"(Usage: ksu_autonomy_graph [--json] [--clock] [--wait SEC] [--watch SEC]
                           [--run NAME] [--connect LOC] [--listen LOC] [--no-scout]

Prints the programs of a run (their liveliness tokens, ksu/RUN/@alive/NODE), and the topics each
publishes and subscribes, read from Zenoh's admin space.

  --json        JSON, not text
  --clock       include the sim's clock keys (clock, clock/ack/*)
  --raw         also print every admin-space reply to stderr
  --wait SEC    wait this long to find the run's programs before asking (default 1.5)
  --watch SEC   print again every SEC seconds, until stopped
)";

// Asks the admin space for one kind of thing under the run, and gathers the replies
bool g_raw = false;

void ask(ksu_autonomy::Session& session, const std::string& kind, const std::string& key,
         std::vector<ksu_autonomy::AdminEntry>& out) {
  std::mutex mutex;
  std::condition_variable done;
  bool finished = false;
  auto options = zenoh::Session::GetOptions::create_default();
  options.timeout_ms = 5000;
  session.zenoh().get(
      zenoh::KeyExpr("@/*/*/" + kind + "/" + key), "",
      [&](zenoh::Reply& reply) {
        if (!reply.is_ok()) {
          return;
        }
        const auto& sample = reply.get_ok();
        if (g_raw) {
          std::cerr << sample.get_keyexpr().as_string_view() << "  " << sample.get_payload().as_string()
                    << "\n";
        }
        if (auto entry = ksu_autonomy::parse_admin_reply(std::string(sample.get_keyexpr().as_string_view()),
                                                         sample.get_payload().as_string())) {
          std::lock_guard lock(mutex);
          out.push_back(std::move(*entry));
        }
      },
      [&] {
        std::lock_guard lock(mutex);
        finished = true;
        done.notify_all();
      },
      std::move(options));
  std::unique_lock lock(mutex);
  done.wait_for(lock, std::chrono::seconds(6), [&] { return finished; });
}

}  // namespace

int main(int argc, char** argv) {
  using namespace ksu_autonomy;
  SessionOptions options;
  bool json = false, with_clock = false;
  double wait_s = 1.5, watch_s = 0;
  try {
    Args args(argc, argv, {"wait", "watch"}, {"help", "json", "clock", "raw"});
    if (args.has("help") || !args.positional().empty()) {
      std::cerr << kUsage << kSessionUsage;
      return args.has("help") ? 0 : 1;
    }
    options = session_options(args);
    json = args.has("json");
    with_clock = args.has("clock");
    g_raw = args.has("raw");
    wait_s = args.get_number("wait", wait_s);
    watch_s = args.get_number("watch", 0);
  } catch (const std::invalid_argument& e) {
    std::cerr << e.what() << "\n" << kUsage << kSessionUsage;
    return 1;
  }

  install_stop_handlers();
  Session session(options);
  const std::string prefix = session.prefix();
  NodeWatch watch(session);
  std::this_thread::sleep_for(std::chrono::duration<double>(wait_s));
  do {
    std::vector<AdminEntry> entries;
    // The nodes: their tokens name the session that holds each (liveliness.hpp). The admin space
    // doesn't list tokens a session learned of from a liveliness subscriber
    for (const auto& token : watch.tokens()) {
      entries.push_back({"token", prefix + "/" + kAliveTopic + "/" + token.node, {token.zid}});
    }
    ask(session, "publisher", prefix + "/**", entries);
    ask(session, "subscriber", prefix + "/**", entries);
    const Graph graph = build_graph(prefix, entries, with_clock);
    std::cout << (json ? to_json(graph) : to_text(graph)) << std::flush;
    if (watch_s > 0 && !g_stop) {
      std::this_thread::sleep_for(std::chrono::duration<double>(watch_s));
      if (!json) {
        std::cout << "\n";
      }
    }
  } while (watch_s > 0 && !g_stop);
  return 0;
}
