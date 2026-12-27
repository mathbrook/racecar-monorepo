#include "ksu_autonomy/transport.hpp"

#include <google/protobuf/descriptor.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <stdexcept>
#include <thread>

namespace ksu_autonomy {

namespace {

constexpr size_t kDepth = 100;  // past this, a slow reader loses the oldest
constexpr std::string_view kEncodingPrefix = "application/protobuf;";

std::string json_list(const std::vector<std::string>& items) {
  std::string out = "[";
  for (size_t i = 0; i < items.size(); ++i) {
    out += (i ? ",\"" : "\"") + items[i] + "\"";
  }
  return out + "]";
}

std::string type_of(const std::string& encoding) {
  if (encoding.compare(0, kEncodingPrefix.size(), kEncodingPrefix) == 0) {
    return encoding.substr(kEncodingPrefix.size());
  }
  return {};
}

zenoh::Session open_session(const SessionOptions& options) {
  static const bool logging = (zenoh::init_log_from_env_or("error"), true);
  (void)logging;
  auto config = zenoh::Config::create_default();
  if (!options.connect.empty()) {
    config.insert_json5("connect/endpoints", json_list(options.connect));
  }
  // Loopback only unless told otherwise: no port open to the network by default. (Zenoh's own
  // default, tcp/[::]:0, listens on every interface, and fails where there's no IPv6.)
  config.insert_json5(
      "listen/endpoints",
      json_list(options.listen.empty() ? std::vector<std::string>{"tcp/127.0.0.1:0"} : options.listen));
  // The admin space answers for this program (what ksu_autonomy_graph reads), but only while it is
  // reachable from this machine alone: a session listening on another address (the car) has it off
  const bool loopback_only =
      std::all_of(options.listen.begin(), options.listen.end(), [](const std::string& l) {
        return l.find("127.0.0.1") != std::string::npos || l.find("[::1]") != std::string::npos ||
               l.find("localhost") != std::string::npos;
      });
  config.insert_json5("adminspace/enabled", loopback_only ? "true" : "false");
  if (!options.scout) {
    config.insert_json5("scouting/multicast/enabled", "false");
  }
  return zenoh::Session::open(std::move(config));
}

void validate_key(const std::string& what, std::string_view key, bool allow_slash) {
  auto bad = [&](const std::string& why) {
    throw std::invalid_argument(what + " \"" + std::string(key) + "\": " + why);
  };
  if (key.empty()) bad("empty");
  if (key.front() == '/' || key.back() == '/') bad("starts or ends with /");
  if (key.find("//") != std::string_view::npos) bad("has an empty part (//)");
  if (!allow_slash && key.find('/') != std::string_view::npos) bad("must not contain /");
  if (key.find_first_of("*$?#") != std::string_view::npos) bad("must not contain any of * $ ? #");
}

}  // namespace

void validate_run(const std::string& run) { validate_key("run name", run, false); }
void validate_topic(std::string_view topic) { validate_key("topic", topic, true); }

Session::Session(const SessionOptions& options)
    : session_((validate_run(options.run), open_session(options))),
      prefix_("ksu/" + options.run),
      lossless_(options.lossless) {}

std::string Session::key(std::string_view topic) const {
  validate_topic(topic);
  return prefix_ + "/" + std::string(topic);
}

void Publisher::publish(std::string_view topic, const google::protobuf::Message& message) {
  publish(Envelope{std::string(topic), std::string(message.GetDescriptor()->full_name()),
                   message.SerializeAsString()});
}

zenoh::Publisher& Publisher::declared(std::string_view topic) {
  std::lock_guard lock(mutex_);
  auto it = publishers_.find(topic);
  if (it == publishers_.end()) {
    auto options = zenoh::Session::PublisherOptions::create_default();
    if (session_.lossless()) {
      options.congestion_control = Z_CONGESTION_CONTROL_BLOCK;
    }
    it = publishers_
             .emplace(std::string(topic), session_.zenoh().declare_publisher(
                                              zenoh::KeyExpr(session_.key(topic)), std::move(options)))
             .first;
  }
  return it->second;
}

void Publisher::publish(const Envelope& envelope) {
  zenoh::Publisher::PutOptions options;
  options.encoding = zenoh::Encoding(std::string(kEncodingPrefix) + envelope.type);
  declared(envelope.topic).put(zenoh::Bytes(envelope.bytes), std::move(options));
}

bool Publisher::wait_for_subscriber(std::string_view topic, std::chrono::milliseconds timeout) {
  auto& publisher = declared(topic);
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  while (!publisher.get_matching_status().matching) {
    if (std::chrono::steady_clock::now() >= deadline) {
      return false;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  return true;
}

Subscriber::Subscriber(const Session& session, const std::vector<std::string>& topics,
                       const std::vector<std::string>& exclude)
    : queue_(std::make_shared<Queue>()) {
  const std::string strip = session.prefix() + "/";
  auto on_sample = [queue = queue_, strip, exclude](const zenoh::Sample& sample) {
    std::string key(sample.get_keyexpr().as_string_view());
    if (key.compare(0, strip.size(), strip) != 0) {
      return;
    }
    for (const auto& topic : exclude) {
      if (key.compare(strip.size(), std::string::npos, topic) == 0 ||
          key.compare(strip.size(), topic.size() + 1, topic + "/") == 0) {
        return;
      }
    }
    Envelope envelope{key.substr(strip.size()), type_of(sample.get_encoding().as_string()),
                      sample.get_payload().as_string()};
    {
      std::lock_guard lock(queue->mutex);
      ++queue->received[envelope.topic];
      queue->messages.push_back(std::move(envelope));
      if (queue->messages.size() > kDepth) {
        queue->messages.pop_front();
      }
    }
    queue->ready.notify_all();  // a receive and a wait_received may both be waiting
  };
  // One subscriber per topic, each an exact key
  std::vector<std::string> keys;
  for (const auto& topic : topics) {
    keys.push_back(session.key(topic));
  }
  if (keys.empty()) {
    keys.push_back(session.prefix() + "/**");
  }
  for (const auto& key : keys) {
    subscribers_.push_back(
        session.zenoh().declare_subscriber(zenoh::KeyExpr(key), on_sample, zenoh::closures::none));
  }
}

Subscriber::~Subscriber() {
  subscribers_.clear();  // undeclared first: no callback runs once they're gone
}

uint64_t Subscriber::received(const std::string& topic) const {
  std::lock_guard lock(queue_->mutex);
  const auto it = queue_->received.find(topic);
  return it == queue_->received.end() ? 0 : it->second;
}

bool Subscriber::wait_received(const std::string& topic, uint64_t n, std::chrono::milliseconds timeout) {
  std::unique_lock lock(queue_->mutex);
  return queue_->ready.wait_for(lock, timeout, [&] {
    const auto it = queue_->received.find(topic);
    return (it == queue_->received.end() ? 0 : it->second) >= n;
  });
}

std::optional<Envelope> Subscriber::receive_now() {
  std::lock_guard lock(queue_->mutex);
  if (queue_->messages.empty()) {
    return std::nullopt;
  }
  Envelope envelope = std::move(queue_->messages.front());
  queue_->messages.pop_front();
  return envelope;
}

std::optional<Envelope> Subscriber::receive(std::chrono::milliseconds timeout) {
  std::unique_lock lock(queue_->mutex);
  auto has = [&] { return !queue_->messages.empty(); };
  if (timeout.count() < 0) {
    queue_->ready.wait(lock, has);
  } else if (!queue_->ready.wait_for(lock, timeout, has)) {
    return std::nullopt;
  }
  Envelope envelope = std::move(queue_->messages.front());
  queue_->messages.pop_front();
  return envelope;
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
