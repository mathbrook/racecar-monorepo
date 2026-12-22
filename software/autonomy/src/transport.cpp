#include "ksu_autonomy/transport.hpp"

#include <google/protobuf/descriptor.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <zmq_addon.hpp>

namespace ksu_autonomy {

namespace {

void attach(zmq::socket_t& socket, const std::string& endpoint, Role role) {
  if (role == Role::kBind) {
    socket.bind(endpoint);
  } else {
    socket.connect(endpoint);
  }
}

}  // namespace

Publisher::Publisher(zmq::context_t& context, const std::string& endpoint, Role role)
    : socket_(context, zmq::socket_type::pub) {
  // Don't let a slow subscriber queue without bound: past this, PUB drops for it
  socket_.set(zmq::sockopt::sndhwm, 100);
  socket_.set(zmq::sockopt::linger, 0);
  attach(socket_, endpoint, role);
}

void Publisher::publish(std::string_view topic, const google::protobuf::Message& message) {
  publish(Envelope{std::string(topic), std::string(message.GetDescriptor()->full_name()),
                   message.SerializeAsString()});
}

void Publisher::publish(const Envelope& envelope) {
  std::array<zmq::const_buffer, 3> parts{zmq::buffer(envelope.topic), zmq::buffer(envelope.type),
                                         zmq::buffer(envelope.bytes)};
  zmq::send_multipart(socket_, parts, zmq::send_flags::dontwait);
}

Subscriber::Subscriber(zmq::context_t& context, const std::vector<std::string>& endpoints,
                       const std::vector<std::string>& topics, Role role)
    : socket_(context, zmq::socket_type::sub), topics_(topics) {
  socket_.set(zmq::sockopt::rcvhwm, 100);
  socket_.set(zmq::sockopt::linger, 0);
  if (topics.empty()) {
    socket_.set(zmq::sockopt::subscribe, "");
  }
  // ZeroMQ filters by prefix: "cones" lets "cones_truth" through too, so wanted() checks
  for (const auto& topic : topics) {
    socket_.set(zmq::sockopt::subscribe, topic);
  }
  for (const auto& endpoint : endpoints) {
    attach(socket_, endpoint, role);
  }
}

bool Subscriber::wanted(const std::string& topic) const {
  return topics_.empty() || std::find(topics_.begin(), topics_.end(), topic) != topics_.end();
}

std::optional<Envelope> Subscriber::receive_now() {
  while (true) {
    std::vector<zmq::message_t> parts;
    auto got = zmq::recv_multipart(socket_, std::back_inserter(parts), zmq::recv_flags::dontwait);
    if (!got) {
      return std::nullopt;
    }
    if (parts.size() != 3) {
      spdlog::warn("dropped a message of {} frames, not [topic, type, bytes]", parts.size());
      continue;
    }
    Envelope envelope{parts[0].to_string(), parts[1].to_string(), parts[2].to_string()};
    if (wanted(envelope.topic)) {
      return envelope;
    }
  }
}

std::optional<Envelope> Subscriber::receive(std::chrono::milliseconds timeout) {
  zmq::pollitem_t item{socket_.handle(), 0, ZMQ_POLLIN, 0};
  auto deadline = std::chrono::steady_clock::now() + timeout;
  while (true) {
    auto left = timeout.count() < 0 ? std::chrono::milliseconds(-1)
                                    : std::max(std::chrono::milliseconds(0),
                                               std::chrono::duration_cast<std::chrono::milliseconds>(
                                                   deadline - std::chrono::steady_clock::now()));
    int ready = 0;
    try {
      ready = zmq::poll(&item, 1, left);
    } catch (const zmq::error_t& e) {
      // A signal (Ctrl-C, SIGTERM) interrupted the wait: the caller's loop sees its stop flag
      if (e.num() == EINTR) {
        return std::nullopt;
      }
      throw;
    }
    if (ready == 0) {
      return std::nullopt;
    }
    // Something arrived, but maybe only topics the prefix filter let past
    if (auto envelope = receive_now()) {
      return envelope;
    }
    if (left.count() == 0) {
      return std::nullopt;
    }
  }
}

std::vector<Envelope> Subscriber::receive_latest(std::chrono::milliseconds timeout) {
  std::vector<Envelope> latest;
  auto keep = [&](Envelope&& envelope) {
    auto same = std::find_if(latest.begin(), latest.end(),
                             [&](const Envelope& e) { return e.topic == envelope.topic; });
    if (same != latest.end()) {
      *same = std::move(envelope);
    } else {
      latest.push_back(std::move(envelope));
    }
  };
  auto first = receive(timeout);
  if (!first) {
    return latest;
  }
  keep(std::move(*first));
  while (auto more = receive_now()) {
    keep(std::move(*more));
  }
  return latest;
}

std::unique_ptr<google::protobuf::Message> decode(const Envelope& envelope) {
  const auto* descriptor =
      google::protobuf::DescriptorPool::generated_pool()->FindMessageTypeByName(envelope.type);
  if (descriptor == nullptr) {
    return nullptr;
  }
  const auto* prototype = google::protobuf::MessageFactory::generated_factory()->GetPrototype(descriptor);
  std::unique_ptr<google::protobuf::Message> message(prototype->New());
  if (!message->ParseFromString(envelope.bytes)) {
    return nullptr;
  }
  return message;
}

}  // namespace ksu_autonomy
