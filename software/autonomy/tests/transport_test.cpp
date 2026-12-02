#include "ksu_autonomy/transport.hpp"

#include <gtest/gtest.h>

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

// PUB drops what it sends before a subscriber has joined; send until one gets through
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
  zmq::context_t context;
  Publisher pub(context, "inproc://round-trip");
  Subscriber sub(context, {"inproc://round-trip"});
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

TEST(Transport, TopicsMatchExactlyNotByPrefix) {
  zmq::context_t context;
  Publisher pub(context, "inproc://topics");
  Subscriber sub(context, {"inproc://topics"}, {"cones"});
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

TEST(Transport, ReceiveLatestKeepsTheNewestPerTopic) {
  zmq::context_t context;
  Publisher pub(context, "inproc://latest");
  Subscriber sub(context, {"inproc://latest"});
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
  zmq::context_t context;
  Subscriber sub(context, {"inproc://nobody"}, {}, Role::kBind);
  auto start = std::chrono::steady_clock::now();
  EXPECT_FALSE(sub.receive(50ms));
  EXPECT_GE(std::chrono::steady_clock::now() - start, 45ms);
  EXPECT_TRUE(sub.receive_latest(10ms).empty());
}

TEST(Transport, DecodeRefusesUnknownTypesAndBadBytes) {
  EXPECT_FALSE(decode(Envelope{"t", "no.such.Type", ""}));
  EXPECT_FALSE(decode(Envelope{"t", "ksu.autonomy.v1.Heartbeat", "\xff\xff\xff"}));
}
