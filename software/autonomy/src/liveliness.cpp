#include "ksu_autonomy/liveliness.hpp"

namespace ksu_autonomy {

zenoh::LivelinessToken declare_token(Session& session, std::string_view topic) {
  return session.zenoh().liveliness_declare_token(zenoh::KeyExpr(session.key(topic)));
}

namespace {

zenoh::Subscriber<void> watch(const Session& session, std::string_view topic,
                              LivelinessWatcher::Callback on_change) {
  auto options = zenoh::Session::LivelinessSubscriberOptions::create_default();
  options.history = true;  // the tokens already there
  return session.zenoh().liveliness_declare_subscriber(
      zenoh::KeyExpr(session.key(topic) + "/**"),
      [on_change = std::move(on_change)](const zenoh::Sample& sample) {
        on_change(std::string(sample.get_keyexpr().as_string_view()), sample.get_kind() == Z_SAMPLE_KIND_PUT);
      },
      zenoh::closures::none, std::move(options));
}

}  // namespace

LivelinessWatcher::LivelinessWatcher(const Session& session, std::string_view topic, Callback on_change)
    : subscriber_(watch(session, topic, std::move(on_change))) {}

Alive::Alive(Session& session, std::string_view node) : session_(session), node_(node) { restore(); }

void Alive::restore() {
  if (!token_) {
    token_.emplace(declare_token(
        session_, std::string(kAliveTopic) + "/" + node_ + "/" + session_.zenoh().get_zid().to_string()));
  }
}

std::optional<AliveKey> parse_alive_key(const std::string& prefix, const std::string& key) {
  const std::string strip = prefix + "/" + kAliveTopic + "/";
  if (key.compare(0, strip.size(), strip) != 0) {
    return std::nullopt;
  }
  const std::string rest = key.substr(strip.size());
  const size_t slash = rest.rfind('/');
  if (slash == std::string::npos || slash == 0 || slash + 1 == rest.size()) {
    return std::nullopt;
  }
  return AliveKey{rest.substr(0, slash), rest.substr(slash + 1)};
}

NodeWatch::NodeWatch(const Session& session) : state_(std::make_shared<State>()) {
  watcher_.emplace(session, kAliveTopic,
                   [state = state_, prefix = session.prefix()](const std::string& key, bool alive) {
                     const auto parsed = parse_alive_key(prefix, key);
                     if (!parsed) {
                       return;
                     }
                     // One entry per token: a node may be declared by two sessions at once
                     const auto entry = std::make_pair(parsed->node, parsed->zid);
                     std::lock_guard lock(state->mutex);
                     if (alive) {
                       state->tokens.insert(entry);
                     } else {
                       state->tokens.erase(entry);
                     }
                   });
}

std::set<std::string> NodeWatch::alive() const {
  std::lock_guard lock(state_->mutex);
  std::set<std::string> nodes;
  for (const auto& [node, zid] : state_->tokens) {
    nodes.insert(node);
  }
  return nodes;
}

std::vector<AliveKey> NodeWatch::tokens() const {
  std::lock_guard lock(state_->mutex);
  std::vector<AliveKey> out;
  for (const auto& [node, zid] : state_->tokens) {
    out.push_back({node, zid});
  }
  return out;
}

size_t NodeWatch::count_under(std::string_view prefix) const {
  std::lock_guard lock(state_->mutex);
  size_t n = 0;
  for (const auto& [node, zid] : state_->tokens) {
    if (node == prefix || (node.size() > prefix.size() && node.compare(0, prefix.size(), prefix) == 0 &&
                           node[prefix.size()] == '/')) {
      ++n;
    }
  }
  return n;
}

}  // namespace ksu_autonomy
