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
  std::string run = "ksu";           // the key prefix is ksu/<run>; plain "ksu" for the default
  std::vector<std::string> connect;  // locators to connect to: "tcp/192.168.1.5:7447"
  std::vector<std::string> listen;   // locators to listen on: "tcp/0.0.0.0:7447"
  bool scout = true;                 // multicast scouting; off for isolated runs and sandboxes
};

class Session {
 public:
  explicit Session(const SessionOptions& options = {});

  const std::string& prefix() const { return prefix_; }
  const zenoh::Session& zenoh() const { return session_; }
  // The key a topic goes on
  std::string key(std::string_view topic) const;

 private:
  zenoh::Session session_;
  std::string prefix_;
};

class Publisher {
 public:
  explicit Publisher(const Session& session) : session_(session) {}

  void publish(std::string_view topic, const google::protobuf::Message& message);
  void publish(const Envelope& envelope);

 private:
  const Session& session_;
};

class Subscriber {
 public:
  // With no topics, every topic under the prefix.
  explicit Subscriber(const Session& session, const std::vector<std::string>& topics = {});
  ~Subscriber();
  Subscriber(const Subscriber&) = delete;
  Subscriber& operator=(const Subscriber&) = delete;

  // The next message, or nothing after the timeout (negative: wait for ever).
  std::optional<Envelope> receive(std::chrono::milliseconds timeout);

  // Waits up to the timeout for a message, then takes everything already queued and keeps
  // only the newest per topic: a late camera frame is worth less than the next one.
  std::vector<Envelope> receive_latest(std::chrono::milliseconds timeout);

 private:
  struct Queue {
    std::mutex mutex;
    std::condition_variable ready;
    std::deque<Envelope> messages;  // short: past a hundred the oldest goes
  };
  std::optional<Envelope> receive_now();  // without waiting

  std::unique_ptr<Queue> queue_;
  std::vector<zenoh::Subscriber<void>> subscribers_;  // after queue_: gone before it
};

// The message an envelope holds, if its type is one this program was built with.
std::unique_ptr<google::protobuf::Message> decode(const Envelope& envelope);

}  // namespace ksu_autonomy
