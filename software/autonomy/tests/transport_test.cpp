#include "ksu_autonomy/transport.hpp"

#include <gtest/gtest.h>
#include <unistd.h>

#include <chrono>
#include <thread>

#include "ksu/autonomy/v1/cones.pb.h"
#include "ksu/autonomy/v1/heartbeat.pb.h"

using namespace ksu_autonomy;
using namespace std::chrono_literals;

namespace {

ksu::autonomy::v1::Heartbeat heartbeat(uint32_t seq) {
  ksu::autonomy::v1::Heartbeat h;
  h.set_node("test");
  h.mutable_header()->set_seq(seq);
  return h;
}

// No multicast (the sandbox may have none), and a run name of its own: tests never meet
SessionOptions isolated(const std::string& name) {
  SessionOptions options;
  options.run = name + "-" + std::to_string(::getpid());
  options.scout = false;
  return options;
}

// A subscription takes a moment to reach the publisher: send until one gets through
template <typename Send>
std::optional<Envelope> first_through(Subscriber& sub, Send send) {
  for (int i = 0; i < 50; ++i) {
    send();
    if (auto got = sub.receive(20ms)) return got;
  }
  return std::nullopt;
}

}  // namespace

TEST(Transport, RoundTripsAMessageWithItsTopicAndType) {
  Session session(isolated("round-trip"));
  Publisher pub(session);
  Subscriber sub(session);
  auto got = first_through(sub, [&] { pub.publish("heartbeat", heartbeat(7)); });
  ASSERT_TRUE(got);
  EXPECT_EQ(got->topic, "heartbeat");
  EXPECT_EQ(got->type, "ksu.autonomy.v1.Heartbeat");
  auto message = decode(*got);
  ASSERT_TRUE(message);
  auto* h = dynamic_cast<ksu::autonomy::v1::Heartbeat*>(message.get());
  ASSERT_NE(h, nullptr);
  EXPECT_EQ(h->header().seq(), 7u);
  EXPECT_EQ(h->node(), "test");
}

TEST(Transport, TwoPeersOverTcpAndOnlyTheirOwnRun) {
  // The cross-machine shape: one listens, the other connects, on explicit locators
  auto listening = isolated("peers");
  listening.listen = {"tcp/127.0.0.1:" + std::to_string(30000 + ::getpid() % 20000)};
  auto connecting = isolated("peers");
  connecting.connect = listening.listen;
  auto stranger = connecting;
  stranger.run = "another-run";

  Session a(listening);
  Session b(connecting);
  Session c(stranger);
  Publisher pub(a);
  Subscriber sub(b), outsider(c);
  auto got = first_through(sub, [&] { pub.publish("heartbeat", heartbeat(3)); });
  ASSERT_TRUE(got);
  EXPECT_EQ(got->type, "ksu.autonomy.v1.Heartbeat");
  EXPECT_FALSE(outsider.receive(100ms));
}

TEST(Transport, TopicsMatchExactlyNotByPrefix) {
  Session session(isolated("topics"));
  Publisher pub(session);
  Subscriber sub(session, {"cones"});
  ksu::autonomy::v1::ConeArray cones;
  auto got = first_through(sub, [&] {
    pub.publish("cones_truth", cones);
    pub.publish("cones", cones);
  });
  ASSERT_TRUE(got);
  EXPECT_EQ(got->topic, "cones");
  while (auto more = sub.receive(50ms)) {
    EXPECT_EQ(more->topic, "cones");
  }
}

TEST(Transport, TopicsWithSlashesComeThrough) {
  Session session(isolated("slashes"));
  Publisher pub(session);
  Subscriber sub(session, {"perception/front/cones"});
  ksu::autonomy::v1::ConeArray cones;
  auto got = first_through(sub, [&] { pub.publish("perception/front/cones", cones); });
  ASSERT_TRUE(got);
  EXPECT_EQ(got->topic, "perception/front/cones");
  EXPECT_EQ(got->type, "ksu.autonomy.v1.ConeArray");
}

TEST(Transport, ReceiveLatestKeepsTheNewestPerTopic) {
  Session session(isolated("latest"));
  Publisher pub(session);
  Subscriber sub(session);
  ASSERT_TRUE(first_through(sub, [&] { pub.publish("warmup", heartbeat(0)); }));
  while (sub.receive(20ms)) {
  }

  for (uint32_t i = 1; i <= 5; ++i) {
    pub.publish("a", heartbeat(i));
    pub.publish("b", heartbeat(100 + i));
  }
  std::this_thread::sleep_for(50ms);
  auto latest = sub.receive_latest(500ms);
  ASSERT_EQ(latest.size(), 2u);
  for (const auto& envelope : latest) {
    auto message = decode(envelope);
    ASSERT_TRUE(message);
    auto seq = dynamic_cast<ksu::autonomy::v1::Heartbeat&>(*message).header().seq();
    EXPECT_EQ(seq, envelope.topic == "a" ? 5u : 105u) << envelope.topic;
  }
}

TEST(Transport, ReceiveTimesOut) {
  Session session(isolated("timeout"));
  Subscriber sub(session);
  auto start = std::chrono::steady_clock::now();
  EXPECT_FALSE(sub.receive(50ms));
  EXPECT_GE(std::chrono::steady_clock::now() - start, 45ms);
  EXPECT_TRUE(sub.receive_latest(10ms).empty());
}

TEST(Transport, DecodeRefusesUnknownTypesAndBadBytes) {
  EXPECT_FALSE(decode(Envelope{"t", "no.such.Type", ""}));
  EXPECT_FALSE(decode(Envelope{"t", "ksu.autonomy.v1.Heartbeat", "\xff\xff\xff"}));
}

TEST(Transport, TheDefaultRunAndANamedRunNeverSeeEachOther) {
  // Two peers joined by a link, so only the prefix keeps them apart
  SessionOptions named_options;
  named_options.run = "named-" + std::to_string(::getpid());
  named_options.scout = false;
  named_options.listen = {"tcp/127.0.0.1:" + std::to_string(30000 + ::getpid() % 20000 + 1)};
  auto default_options = named_options;
  default_options.listen.clear();
  default_options.connect = named_options.listen;
  default_options.run = "default";
  Session named(named_options);
  Session standard(default_options);
  Publisher named_pub(named), default_pub(standard);
  Subscriber named_sub(named), default_sub(standard);

  auto got = first_through(default_sub, [&] { default_pub.publish("heartbeat", heartbeat(1)); });
  ASSERT_TRUE(got);
  EXPECT_EQ(got->topic, "heartbeat");
  std::optional<Envelope> mine;
  for (int i = 0; i < 50 && !mine; ++i) {
    named_pub.publish("heartbeat", heartbeat(2));
    mine = named_sub.receive(20ms);
  }
  ASSERT_TRUE(mine);
  EXPECT_EQ(dynamic_cast<ksu::autonomy::v1::Heartbeat&>(*decode(*mine)).header().seq(), 2u);
  // The default run's reader has only its own traffic (seq 1), never the named run's
  while (auto more = default_sub.receive(100ms)) {
    EXPECT_EQ(more->topic, "heartbeat");
    EXPECT_EQ(dynamic_cast<ksu::autonomy::v1::Heartbeat&>(*decode(*more)).header().seq(), 1u);
  }
  // And the named run's reader never has the default's
  while (auto more = named_sub.receive(100ms)) {
    EXPECT_EQ(dynamic_cast<ksu::autonomy::v1::Heartbeat&>(*decode(*more)).header().seq(), 2u);
  }
}

TEST(Transport, RefusesBadRunNamesAndTopics) {
  for (const char* run : {"", "a/b", "/a", "a/", "a*", "a$b", "a?", "a#"}) {
    SessionOptions options;
    options.run = run;
    options.scout = false;
    EXPECT_THROW(Session{options}, std::invalid_argument) << run;
  }
  Session session(isolated("valid"));
  Publisher pub(session);
  for (const char* topic : {"", "/a", "a/", "a//b", "a/*", "**", "a$", "a?", "a#"}) {
    EXPECT_THROW(pub.publish(topic, heartbeat(0)), std::invalid_argument) << topic;
    EXPECT_THROW(Subscriber(session, {topic}), std::invalid_argument) << topic;
  }
}

TEST(Transport, ASubscriberIsWaitedFor) {
  Session session(isolated("wait"));
  Publisher pub(session);
  EXPECT_FALSE(pub.wait_for_subscriber("heartbeat", 50ms));
  Subscriber sub(session, {"heartbeat"});
  EXPECT_TRUE(pub.wait_for_subscriber("heartbeat", 2000ms));
}

TEST(Transport, ExcludedTopicsArentQueued) {
  // The recorder's: the sim's clock (clock, clock/ack/...) never takes a place in its queue
  Session session(isolated("exclude"));
  Publisher pub(session);
  Subscriber sub(session, {}, {"clock"});
  ksu::autonomy::v1::ConeArray cones;
  auto got = first_through(sub, [&] {
    pub.publish("clock", cones);
    pub.publish("clock/ack/vcu", cones);
    pub.publish("clockwork", cones);
  });
  ASSERT_TRUE(got);
  EXPECT_EQ(got->topic, "clockwork");
  while (auto more = sub.receive(50ms)) {
    EXPECT_EQ(more->topic, "clockwork");
  }
}
