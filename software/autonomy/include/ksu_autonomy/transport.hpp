#pragma once

// The stack's transport: Zenoh pub/sub. A message is a sample on the key expression
// `<prefix>/<topic>`, with its protobuf type's full name in the sample's encoding
// (`application/protobuf;ksu.autonomy.v1.Heartbeat`) and its serialized bytes as the payload.
// That's drivebrain's [topic, type, bytes] frame as key, encoding and payload: the topic picks
// the stream, the type tells a receiver (the recorder, replay, Foxglove) how to read the bytes
// without knowing them beforehand.
//
// A Session is one Zenoh peer. Programs on a machine find each other by multicast scouting; give
// explicit locators (`tcp/host:port`) to cross machines, or where multicast doesn't work. The
// prefix (`ksu/<run>`) keeps runs apart: peers that see each other still only exchange samples
// under the same prefix.

#include <google/protobuf/message.h>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <zenoh.hxx>

namespace ksu_autonomy {

struct Envelope {
  std::string topic;
  std::string type;   // the protobuf type's full name: "ksu.autonomy.v1.Heartbeat"
  std::string bytes;  // the message, serialized
};

struct SessionOptions {
  std::string run = "default";       // the key prefix is ksu/<run>: runs never nest
  std::vector<std::string> connect;  // locators to connect to: "tcp/192.168.1.5:7447"
  std::vector<std::string> listen;   // locators to listen on: "tcp/0.0.0.0:7447"
  bool scout = true;                 // multicast scouting; off for isolated runs and sandboxes
  // Publish with congestion control Block: nothing is dropped, a publish may wait. For the sim's
  // clock in lockstep (lockstep.hpp), where a lost message is a different run
  bool lossless = false;
};

// Throws std::invalid_argument if a run name or a topic is not a plain key: no empty or leading,
// trailing or doubled "/", none of * $ ? # (run names: no "/" either).
void validate_run(const std::string& run);
void validate_topic(std::string_view topic);

class Session {
 public:
  explicit Session(const SessionOptions& options = {});

  const std::string& prefix() const { return prefix_; }
  const zenoh::Session& zenoh() const { return session_; }
  zenoh::Session& zenoh() { return session_; }  // a liveliness token needs it
  // The key a topic goes on: ksu/<run>/<topic>
  std::string key(std::string_view topic) const;

 private:
  zenoh::Session session_;
  std::string prefix_;
  bool lossless_ = false;

 public:
  bool lossless() const { return lossless_; }
};

class Publisher {
 public:
  explicit Publisher(const Session& session) : session_(session) {}

  void publish(std::string_view topic, const google::protobuf::Message& message);
  void publish(const Envelope& envelope);

  // Waits until a subscriber matches the topic, up to the timeout: true if one does. For a
  // publisher that must not send before its readers have joined (a replay).
  bool wait_for_subscriber(std::string_view topic, std::chrono::milliseconds timeout);

 private:
  // The Zenoh publisher for a topic, declared on first use. A declared publisher is what the
  // admin space lists (ksu_autonomy_graph: who publishes what); a bare put isn't there
  zenoh::Publisher& declared(std::string_view topic);

  const Session& session_;
  std::mutex mutex_;
  std::map<std::string, zenoh::Publisher, std::less<>> publishers_;
};

class Subscriber {
 public:
  // With no topics, every topic under the prefix. Topics in `exclude`, and everything under them,
  // are never queued (the recorder's: the sim's clock, a few messages a millisecond).
  explicit Subscriber(const Session& session, const std::vector<std::string>& topics = {},
                      const std::vector<std::string>& exclude = {});
  ~Subscriber();
  Subscriber(const Subscriber&) = delete;
  Subscriber& operator=(const Subscriber&) = delete;

  // The next message, or nothing after the timeout (negative: wait for ever).
  std::optional<Envelope> receive(std::chrono::milliseconds timeout);

  // Waits up to the timeout for a message, then takes everything already queued and keeps
  // only the newest per topic: a late camera frame is worth less than the next one.
  std::vector<Envelope> receive_latest(std::chrono::milliseconds timeout);

  // How many messages have arrived on a topic in all, those since dropped from the queue too; and a
  // wait, up to the timeout, until n have (whether they have). In lockstep a reader waits for the messages
  // the clock's counts say were sent before the step (lockstep.hpp), whatever link they came by.
  uint64_t received(const std::string& topic) const;
  bool wait_received(const std::string& topic, uint64_t n, std::chrono::milliseconds timeout);

 private:
  struct Queue {
    std::mutex mutex;
    std::condition_variable ready;
    std::deque<Envelope> messages;             // short: past a hundred the oldest goes
    std::map<std::string, uint64_t> received;  // every message queued on each topic, ever
  };
  std::optional<Envelope> receive_now();  // without waiting

  std::shared_ptr<Queue> queue_;  // shared with the callbacks, which may outlive an undeclare
  std::vector<zenoh::Subscriber<void>> subscribers_;  // after queue_: gone before it
};

// The message an envelope holds, if its type is one this program was built with.
std::unique_ptr<google::protobuf::Message> decode(const Envelope& envelope);

}  // namespace ksu_autonomy
