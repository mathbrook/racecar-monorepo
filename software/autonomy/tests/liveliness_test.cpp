#include "ksu_autonomy/liveliness.hpp"

#include <gtest/gtest.h>
#include <unistd.h>

#include <chrono>
#include <thread>

#include "ksu/autonomy/v1/heartbeat.pb.h"

using namespace ksu_autonomy;
using namespace std::chrono_literals;

namespace {

// Two sessions of one run on loopback, one listening and one connecting (no multicast: it may
// not work in a sandbox)
struct Pair {
  SessionOptions a, b;
  explicit Pair(const std::string& name, int offset) {
    a.run = name + "-" + std::to_string(::getpid());
    a.scout = false;
    a.listen = {"tcp/127.0.0.1:" + std::to_string(30000 + (::getpid() * 11 + offset) % 20000)};
    b = a;
    b.listen.clear();
    b.connect = a.listen;
  }
};

template <typename F>
bool eventually(F&& f, std::chrono::milliseconds within = 5s) {
  const auto deadline = std::chrono::steady_clock::now() + within;
  while (std::chrono::steady_clock::now() < deadline) {
    if (f()) return true;
    std::this_thread::sleep_for(10ms);
  }
  return f();
}

}  // namespace

TEST(Liveliness, ANodeIsSeenWhileItLivesAndGoesWithItsSession) {
  Pair net("alive", 1);
  Session watcher_session(net.a);
  NodeWatch watch(watcher_session);
  {
    Session node_session(net.b);
    Alive driver(node_session, "driver");
    Alive os1(node_session, "perception/os1");
    ASSERT_TRUE(eventually([&] { return watch.alive().size() == 2; }));
    EXPECT_EQ(watch.count_under("perception"), 1u);
    EXPECT_EQ(watch.count_under("perc"), 0u);  // a whole name, not a prefix of one
    EXPECT_EQ(watch.count_under("driver"), 1u);
    // A sensor going away on its own (a fault) leaves the program running
    os1.withdraw();
    ASSERT_TRUE(eventually([&] { return watch.count_under("perception") == 0; }));
    EXPECT_EQ(watch.count_under("driver"), 1u);
    os1.restore();
    ASSERT_TRUE(eventually([&] { return watch.count_under("perception") == 1; }));
  }
  // The session closed: the tokens go at once, with no timeout
  EXPECT_TRUE(eventually([&] { return watch.alive().empty(); }));
}

TEST(Liveliness, TheKeyNamesTheNodeAndItsSession) {
  const auto k = parse_alive_key("ksu/r", "ksu/r/@alive/perception/os1/abc123");
  ASSERT_TRUE(k);
  EXPECT_EQ(k->node, "perception/os1");
  EXPECT_EQ(k->zid, "abc123");
  EXPECT_EQ(parse_alive_key("ksu/r", "ksu/r/@alive/driver/ff")->node, "driver");
  EXPECT_FALSE(parse_alive_key("ksu/r", "ksu/other/@alive/driver/ff"));
  EXPECT_FALSE(parse_alive_key("ksu/r", "ksu/r/@alive/driver"));  // no session
  EXPECT_FALSE(parse_alive_key("ksu/r", "ksu/r/clock/member/vcu"));
}

TEST(Liveliness, TokensCarryTheSessionsId) {
  Pair net("zid", 5);
  Session watcher_session(net.a), node_session(net.b);
  NodeWatch watch(watcher_session);
  Alive driver(node_session, "driver");
  ASSERT_TRUE(eventually([&] { return watch.tokens().size() == 1; }));
  EXPECT_EQ(watch.tokens()[0].node, "driver");
  EXPECT_EQ(watch.tokens()[0].zid, node_session.zenoh().get_zid().to_string());
}

TEST(Liveliness, AWatcherJoiningLateSeesTheNodesAlreadyThere) {
  Pair net("late", 2);
  Session node_session(net.a);
  Alive recorder(node_session, "recorder");
  Session watcher_session(net.b);
  NodeWatch watch(watcher_session);
  EXPECT_TRUE(eventually([&] { return watch.count_under("recorder") == 1; }));
}

TEST(Liveliness, RunsAreKeptApart) {
  Pair net("apart", 3);
  Session a(net.a);
  SessionOptions other = net.b;
  other.run += "-other";
  Session b(other);
  NodeWatch watch(a);
  Alive node(b, "driver");
  std::this_thread::sleep_for(300ms);
  EXPECT_TRUE(watch.alive().empty());
}

// The admin space lists what a session declared: a publisher and a subscriber, with the session
// that declared them (graph.hpp)
TEST(Liveliness, TheAdminSpaceListsTokensPublishersAndSubscribers) {
  Pair net("admin", 4);
  Session a(net.a), b(net.b);
  Alive node(b, "driver");
  Publisher publisher(b);
  publisher.publish("state/estimate", ksu::autonomy::v1::Heartbeat());
  Subscriber subscriber(b, {"perception/os1/cones"});
  std::this_thread::sleep_for(500ms);
  std::vector<std::string> keys;
  auto options = zenoh::Session::GetOptions::create_default();
  a.zenoh().get(
      zenoh::KeyExpr("@/*/*/*/" + a.prefix() + "/**"), "",
      [&](zenoh::Reply& reply) {
        if (reply.is_ok()) keys.push_back(std::string(reply.get_ok().get_keyexpr().as_string_view()));
      },
      [] {}, std::move(options));
  std::this_thread::sleep_for(1s);
  const auto has = [&](const std::string& kind, const std::string& tail) {
    for (const auto& k : keys) {
      if (k.find("/" + kind + "/") != std::string::npos && k.size() >= tail.size() &&
          k.compare(k.size() - tail.size(), tail.size(), tail) == 0) {
        return true;
      }
    }
    return false;
  };
  EXPECT_TRUE(has("publisher", "/state/estimate")) << keys.size();
  EXPECT_TRUE(has("subscriber", "/perception/os1/cones"));
}
