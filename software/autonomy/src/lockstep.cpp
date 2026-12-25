#include "ksu_autonomy/lockstep.hpp"

#include <spdlog/spdlog.h>

#include <charconv>
#include <sstream>

namespace ksu_autonomy::lockstep {

namespace {

constexpr std::string_view kTicks = "clock";
constexpr std::string_view kAcks = "clock/ack";
constexpr std::string_view kTokens = "clock/member";

// Nothing dropped and nothing held back for batching: a lost tick or ack stops the run
void put(const zenoh::Session& session, const std::string& key, const std::string& text) {
  zenoh::Session::PutOptions options;
  options.congestion_control = Z_CONGESTION_CONTROL_BLOCK;
  options.is_express = true;
  options.encoding = zenoh::Encoding("text/plain");
  session.put(zenoh::KeyExpr(key), zenoh::Bytes(text), std::move(options));
}

bool number(std::string_view text, uint64_t& out) {
  const auto [end, err] = std::from_chars(text.data(), text.data() + text.size(), out);
  return err == std::errc() && end == text.data() + text.size() && !text.empty();
}

std::vector<std::string_view> words(std::string_view text) {
  std::vector<std::string_view> out;
  size_t i = 0;
  while (i < text.size()) {
    while (i < text.size() && (text[i] == ' ' || text[i] == '\n')) ++i;
    const size_t start = i;
    while (i < text.size() && text[i] != ' ' && text[i] != '\n') ++i;
    if (i > start) out.push_back(text.substr(start, i - start));
  }
  return out;
}

// "STEP NUMBER IF=N ...", the counts from the third word on
bool decode(std::string_view text, uint64_t& a, uint64_t& b, FrameCounts& counts) {
  const auto w = words(text);
  if (w.size() < 2 || !number(w[0], a) || !number(w[1], b)) {
    return false;
  }
  for (size_t i = 2; i < w.size(); ++i) {
    const size_t eq = w[i].rfind('=');
    uint64_t n = 0;
    if (eq == std::string_view::npos || eq == 0 || !number(w[i].substr(eq + 1), n)) {
      return false;
    }
    counts[std::string(w[i].substr(0, eq))] = n;
  }
  return true;
}

std::string encode(uint64_t a, uint64_t b, const FrameCounts& counts) {
  std::string out = std::to_string(a) + " " + std::to_string(b);
  for (const auto& [name, n] : counts) {
    out += " " + name + "=" + std::to_string(n);
  }
  return out;
}

// The last part of a key: a member's name
std::string last_part(std::string_view key) {
  const size_t slash = key.rfind('/');
  return std::string(slash == std::string_view::npos ? key : key.substr(slash + 1));
}

}  // namespace

std::string encode(const Tick& tick) { return encode(tick.step, tick.t_ns, tick.frames); }
std::string encode(const Ack& ack) { return encode(ack.step, ack.next_ns, ack.sent); }

std::optional<Tick> decode_tick(std::string_view text) {
  Tick t;
  if (!decode(text, t.step, t.t_ns, t.frames)) return std::nullopt;
  return t;
}

std::optional<Ack> decode_ack(std::string_view text) {
  Ack a;
  if (!decode(text, a.step, a.next_ns, a.sent)) return std::nullopt;
  return a;
}

Clock::Clock(const Session& session, std::vector<std::string> members, std::chrono::milliseconds dead_after)
    : session_(session), state_(std::make_shared<State>()), dead_after_(dead_after) {
  for (const auto& name : members) {
    validate_run(name);  // a plain key part
    state_->members[name];
  }
  acks_.emplace(session.zenoh().declare_subscriber(
      zenoh::KeyExpr(session.key(kAcks) + "/*"),
      [state = state_](const zenoh::Sample& sample) {
        const std::string name = last_part(sample.get_keyexpr().as_string_view());
        const auto ack = decode_ack(sample.get_payload().as_string());
        std::lock_guard lock(state->mutex);
        auto it = state->members.find(name);
        if (!ack || it == state->members.end()) {
          spdlog::warn("clock: an ack from {} the clock doesn't take: \"{}\"", name,
                       sample.get_payload().as_string());
          return;
        }
        it->second.acked_step = ack->step;
        it->second.next_ns = ack->next_ns;
        it->second.sent = ack->sent;
        state->changed.notify_all();
      },
      zenoh::closures::none));
  auto options = zenoh::Session::LivelinessSubscriberOptions::create_default();
  options.history = true;  // the members already there
  tokens_.emplace(session.zenoh().liveliness_declare_subscriber(
      zenoh::KeyExpr(session.key(kTokens) + "/*"),
      [state = state_](const zenoh::Sample& sample) {
        const std::string name = last_part(sample.get_keyexpr().as_string_view());
        std::lock_guard lock(state->mutex);
        auto it = state->members.find(name);
        if (it == state->members.end()) {
          return;
        }
        if (sample.get_kind() == Z_SAMPLE_KIND_PUT) {
          it->second.joined = true;
        } else if (it->second.joined && !it->second.gone) {
          it->second.gone = true;
          state->left.push_back(name);
        }
        state->changed.notify_all();
      },
      zenoh::closures::none, std::move(options)));
}

Clock::~Clock() {
  acks_.reset();
  tokens_.reset();
}

std::vector<std::string> Clock::wait_for_members(std::chrono::milliseconds timeout) {
  std::unique_lock lock(state_->mutex);
  auto missing = [&] {
    std::vector<std::string> out;
    for (const auto& [name, m] : state_->members) {
      if (!m.joined) out.push_back(name);
    }
    return out;
  };
  state_->changed.wait_for(lock, timeout, [&] { return missing().empty(); });
  return missing();
}

FrameCounts Clock::frames(const FrameCounts& own_sent) const {
  FrameCounts total = own_sent;
  std::lock_guard lock(state_->mutex);
  for (const auto& [name, m] : state_->members) {
    for (const auto& [bus, n] : m.sent) {
      total[bus] += n;
    }
  }
  return total;
}

void Clock::tick(uint64_t step, uint64_t t_ns, const FrameCounts& own_sent) {
  step_ = step;
  t_ns_ = t_ns;
  ticked_ = true;
  put(session_.zenoh(), session_.key(kTicks), encode(Tick{step, t_ns, frames(own_sent)}));
}

Clock::Waited Clock::wait() {
  Waited out;
  std::unique_lock lock(state_->mutex);
  auto waiting = [&] {
    std::vector<std::string> names;
    for (const auto& [name, m] : state_->members) {
      if (ticked_ && m.joined && !m.gone && m.next_ns <= t_ns_ && m.acked_step != step_)
        names.push_back(name);
    }
    return names;
  };
  if (!state_->changed.wait_for(lock, dead_after_, [&] { return waiting().empty(); })) {
    for (const auto& name : waiting()) {
      state_->members[name].gone = true;
      out.timed_out.push_back(name);
    }
  }
  out.left.swap(state_->left);
  return out;
}

Member::Member(Session& session, std::string name)
    : session_(session), name_(std::move(name)), state_(std::make_shared<State>()) {
  validate_run(name_);
  ticks_.emplace(session.zenoh().declare_subscriber(
      zenoh::KeyExpr(session.key(kTicks)),
      [state = state_](const zenoh::Sample& sample) {
        auto tick = decode_tick(sample.get_payload().as_string());
        if (!tick) {
          spdlog::warn("clock: a tick this doesn't read: \"{}\"", sample.get_payload().as_string());
          return;
        }
        {
          std::lock_guard lock(state->mutex);
          state->latest = std::move(*tick);
        }
        state->ready.notify_all();
      },
      zenoh::closures::none));
}

Member::~Member() {
  token_.reset();
  ticks_.reset();
}

void Member::join() {
  if (!token_) {
    token_.emplace(
        session_.zenoh().liveliness_declare_token(zenoh::KeyExpr(session_.key(kTokens) + "/" + name_)));
  }
}

std::optional<Tick> Member::next(std::chrono::milliseconds timeout) {
  std::unique_lock lock(state_->mutex);
  auto due = [&] {
    return state_->latest && state_->latest->t_ns >= next_ns_ &&
           (!done_step_ || state_->latest->step > *done_step_);
  };
  if (!state_->ready.wait_for(lock, timeout, due)) {
    return std::nullopt;
  }
  return state_->latest;
}

void Member::ack(const Tick& tick, uint64_t next_ns, const FrameCounts& sent) {
  done_step_ = tick.step;
  next_ns_ = next_ns;
  put(session_.zenoh(), session_.key(kAcks) + "/" + name_, encode(Ack{tick.step, next_ns, sent}));
}

Follower::Follower(const Session& session) : state_(std::make_shared<State>()) {
  ticks_.emplace(session.zenoh().declare_subscriber(
      zenoh::KeyExpr(session.key(kTicks)),
      [state = state_](const zenoh::Sample& sample) {
        if (auto tick = decode_tick(sample.get_payload().as_string())) {
          state->t_ns.store(tick->t_ns);
        }
      },
      zenoh::closures::none));
}

Follower::~Follower() { ticks_.reset(); }

uint64_t Follower::t_ns() const { return state_->t_ns.load(); }

}  // namespace ksu_autonomy::lockstep
