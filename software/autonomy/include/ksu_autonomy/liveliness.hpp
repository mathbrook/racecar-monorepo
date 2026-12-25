#pragma once

// Who is alive, on Zenoh's liveliness (sim/AUTONOMY.md "Beyond pub/sub", supervision). A token is
// a key a program holds while its session is open: when the program exits or dies, its session
// closes and every watcher sees the token go at once, with no timeout to wait out.
//
// Two uses share this code: the sim's clock (lockstep.hpp, its members' tokens
// `ksu/<run>/clock/member/<name>`) and the stack's own nodes (`Alive`, `NodeWatch`).
//
//   ksu/<run>/@alive/<node>/<zid>   a stack node's token: node is "driver", "recorder",
//                                   "perception/zed2i", ...; zid is its Zenoh session's id, which is how
//                                   the admin space's entries (graph.hpp) are tied to nodes
//
// `@alive` is a verbatim chunk: a `**` never matches it, so the recorder's `ksu/<run>/**` and
// every other wildcard subscription stay clear of it. Tokens aren't samples in any case.

#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <zenoh.hxx>

#include "ksu_autonomy/transport.hpp"

namespace ksu_autonomy {

// The topic every stack node's token is under
inline constexpr const char* kAliveTopic = "@alive";

// A token on `topic` (under the run's prefix), held as long as the object lives
zenoh::LivelinessToken declare_token(Session& session, std::string_view topic);

// Calls `on_change(key, alive)` for every token under `topic` (`<prefix>/<topic>/**`, under
// the run's prefix) that appears (true) or goes (false), those already there included. `key` is the
// token's full key expression. Runs on a Zenoh thread: it must not block.
class LivelinessWatcher {
 public:
  using Callback = std::function<void(const std::string& key, bool alive)>;
  LivelinessWatcher(const Session& session, std::string_view topic, Callback on_change);

 private:
  zenoh::Subscriber<void> subscriber_;
};

// The node and session of an alive token's key (`<prefix>/@alive/<node>/<zid>`), if it is one
struct AliveKey {
  std::string node, zid;
};
std::optional<AliveKey> parse_alive_key(const std::string& prefix, const std::string& key);

// A stack node saying it is alive: ksu/<run>/@alive/<node>/<zid> for as long as this lives. `node`
// may hold "/" ("perception/zed2i").
class Alive {
 public:
  Alive(Session& session, std::string_view node);
  const std::string& node() const { return node_; }
  // Withdraws the token, as if the node had died (the sim's faults), and declares it again
  void withdraw() { token_.reset(); }
  void restore();
  bool alive() const { return token_.has_value(); }

 private:
  Session& session_;
  std::string node_;
  std::optional<zenoh::LivelinessToken> token_;
};

// The stack nodes alive now, by name, kept up to date from the tokens
class NodeWatch {
 public:
  explicit NodeWatch(const Session& session);
  // All the names, sorted
  std::set<std::string> alive() const;
  // How many nodes are alive whose name is `prefix` or starts with `prefix/`
  size_t count_under(std::string_view prefix) const;
  // Every token: the node and the session that holds it
  std::vector<AliveKey> tokens() const;

 private:
  struct State {
    mutable std::mutex mutex;
    std::set<std::pair<std::string, std::string>> tokens;  // (node, session)
  };
  std::shared_ptr<State> state_;
  std::optional<LivelinessWatcher> watcher_;  // last: gone first
};

}  // namespace ksu_autonomy
