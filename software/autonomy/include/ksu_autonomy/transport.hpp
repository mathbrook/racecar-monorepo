#pragma once

// The stack's transport: ZeroMQ PUB/SUB, each message three frames, [topic, type, bytes]:
// the topic it's on, its protobuf type's full name, and its serialized bytes. The topic
// comes first so a subscriber's filter can pick topics; the type tells a receiver (the
// recorder, replay, Foxglove) how to read the bytes without knowing them beforehand.
//
// Endpoints come from configuration: ipc:// on one machine, tcp:// between machines.

#include <google/protobuf/message.h>

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <zmq.hpp>

namespace ksu_autonomy {

struct Envelope {
  std::string topic;
  std::string type;   // the protobuf type's full name: "ksu.autonomy.v1.Heartbeat"
  std::string bytes;  // the message, serialized
};

// Whether a socket binds its endpoint (it owns the address) or connects to one.
enum class Role { kBind, kConnect };

class Publisher {
 public:
  // Publishers usually bind: they're the stream's source.
  Publisher(zmq::context_t& context, const std::string& endpoint, Role role = Role::kBind);

  void publish(std::string_view topic, const google::protobuf::Message& message);
  void publish(const Envelope& envelope);

 private:
  zmq::socket_t socket_;
};

class Subscriber {
 public:
  // Subscribers usually connect, to every endpoint given. With no topics, every topic.
  Subscriber(zmq::context_t& context, const std::vector<std::string>& endpoints,
             const std::vector<std::string>& topics = {}, Role role = Role::kConnect);

  // The next message, or nothing after the timeout (negative: wait for ever).
  std::optional<Envelope> receive(std::chrono::milliseconds timeout);

  // Waits up to the timeout for a message, then takes everything already queued and keeps
  // only the newest per topic: a late camera frame is worth less than the next one.
  // (ZMQ_CONFLATE would do this, but it doesn't work with multipart messages.)
  std::vector<Envelope> receive_latest(std::chrono::milliseconds timeout);

 private:
  std::optional<Envelope> receive_now();  // without waiting
  bool wanted(const std::string& topic) const;

  zmq::socket_t socket_;
  std::vector<std::string> topics_;
};

// The message an envelope holds, if its type is one this program was built with.
std::unique_ptr<google::protobuf::Message> decode(const Envelope& envelope);

}  // namespace ksu_autonomy
