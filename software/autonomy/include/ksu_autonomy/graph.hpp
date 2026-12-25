#pragma once

// The stack's live node graph (ksu_autonomy_graph): which programs are running, and what each
// publishes and subscribes. It is read from Zenoh itself, not from anything the nodes report:
//   - the liveliness tokens (liveliness.hpp, `ksu/<run>/@alive/<node>`) name the nodes;
//   - the admin space (every session of ours enables it) lists, per session, its declared
//     publishers, subscribers and tokens: `@/<zid>/<whatami>/<kind>/<key expression>`, with the
//     sessions that declared it as JSON.
// A session (zid) is one program; a program may hold several tokens (the plant is `plant`,
// `perception/zed2i` and `perception/os1`), so the graph is by program, not by token.
//
// This file is the pure part: admin entries in, a graph out, text or JSON. The queries are the
// tool's (apps/graph.cpp).

#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace ksu_autonomy {

struct AdminEntry {
  std::string kind;                  // "token", "publisher" or "subscriber"
  std::string key;                   // the key expression as declared: ksu/<run>/state/estimate
  std::vector<std::string> sources;  // the sessions (zids) that declared it
};

// One reply of the admin space: its key (`@/<zid>/<whatami>/<kind>/<key expression>`) and its JSON
// payload (`{"peers": ["<zid>", ...], ...}`). Nothing for a key of another shape or kind.
std::optional<AdminEntry> parse_admin_reply(const std::string& reply_key, const std::string& payload);

struct GraphProgram {
  std::string zid;
  std::set<std::string> nodes;      // its tokens: "driver", "perception/os1"
  std::set<std::string> publishes;  // topics, the run's prefix taken off
  std::set<std::string> subscribes;
  // The name the graph shows it by: its token with no "/" in it ("plant"), else its first, else
  // the start of its zid
  std::string name() const;
};

struct Graph {
  std::string run;
  std::map<std::string, GraphProgram> programs;  // by zid
};

// `prefix` is "ksu/<run>". The sim's clock (clock, clock/ack/*) is left out unless `with_clock`.
Graph build_graph(const std::string& prefix, const std::vector<AdminEntry>& entries, bool with_clock = false);

// One block per program, then one line per topic: who publishes it and who reads it
std::string to_text(const Graph& graph);
std::string to_json(const Graph& graph);

}  // namespace ksu_autonomy
