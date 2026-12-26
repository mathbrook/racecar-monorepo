#include "ksu_autonomy/graph.hpp"

#include <fmt/format.h>

#include <algorithm>
#include <nlohmann/json.hpp>
#include <sstream>

namespace ksu_autonomy {

namespace {

std::vector<std::string> split(const std::string& text, char sep) {
  std::vector<std::string> parts;
  std::stringstream stream(text);
  std::string part;
  while (std::getline(stream, part, sep)) {
    parts.push_back(part);
  }
  return parts;
}

// Zenoh key expression matching, without "$*": "*" is one chunk, "**" any number of them
bool match_chunks(const std::vector<std::string>& pattern, size_t p, const std::vector<std::string>& key,
                  size_t k) {
  if (p == pattern.size()) {
    return k == key.size();
  }
  if (pattern[p] == "**") {
    for (size_t skip = k; skip <= key.size(); ++skip) {
      if (match_chunks(pattern, p + 1, key, skip)) {
        return true;
      }
    }
    return false;
  }
  if (k == key.size()) {
    return false;
  }
  return (pattern[p] == "*" || pattern[p] == key[k]) && match_chunks(pattern, p + 1, key, k + 1);
}

bool key_matches(const std::string& pattern, const std::string& key) {
  return match_chunks(split(pattern, '/'), 0, split(key, '/'), 0);
}

std::string join(const std::set<std::string>& items, const char* sep = ", ") {
  std::string out;
  for (const auto& item : items) {
    out += (out.empty() ? "" : sep) + item;
  }
  return out;
}

bool is_clock(const std::string& topic) { return topic == "clock" || topic.compare(0, 6, "clock/") == 0; }

}  // namespace

std::optional<AdminEntry> parse_admin_reply(const std::string& reply_key, const std::string& payload) {
  // @/<zid>/<whatami>/<kind>/<key expression>
  const auto parts = split(reply_key, '/');
  if (parts.size() < 5 || parts[0] != "@") {
    return std::nullopt;
  }
  AdminEntry entry;
  entry.kind = parts[3];
  if (entry.kind != "token" && entry.kind != "publisher" && entry.kind != "subscriber") {
    return std::nullopt;
  }
  for (size_t i = 4; i < parts.size(); ++i) {
    entry.key += (i > 4 ? "/" : "") + parts[i];
  }
  const auto json = nlohmann::json::parse(payload, nullptr, false);
  if (json.is_object()) {
    for (const auto& [group, zids] : json.items()) {
      if (zids.is_array()) {
        for (const auto& zid : zids) {
          if (zid.is_string()) {
            entry.sources.push_back(zid.get<std::string>());
          }
        }
      }
    }
  }
  if (entry.sources.empty()) {
    entry.sources.push_back(parts[1]);  // the session that answered
  }
  return entry;
}

std::string GraphProgram::name() const {
  for (const auto& node : nodes) {
    if (node.find('/') == std::string::npos) {
      return node;
    }
  }
  return nodes.empty() ? zid.substr(0, 8) : *nodes.begin();
}

Graph build_graph(const std::string& prefix, const std::vector<AdminEntry>& entries, bool with_clock) {
  Graph graph;
  graph.run = prefix.substr(prefix.rfind('/') == std::string::npos ? 0 : prefix.rfind('/') + 1);
  const std::string alive = prefix + "/@alive/";
  for (const auto& entry : entries) {
    if (entry.key.compare(0, prefix.size() + 1, prefix + "/") != 0) {
      continue;
    }
    for (const auto& zid : entry.sources) {
      auto& program = graph.programs[zid];
      program.zid = zid;
      if (entry.kind == "token") {
        if (entry.key.compare(0, alive.size(), alive) == 0) {
          program.nodes.insert(entry.key.substr(alive.size()));
        }
        continue;
      }
      const std::string topic = entry.key.substr(prefix.size() + 1);
      if (!with_clock && is_clock(topic)) {
        continue;
      }
      (entry.kind == "publisher" ? program.publishes : program.subscribes).insert(topic);
    }
  }
  // A program only the clock's keys told of (or only a token of another kind) isn't one of ours
  for (auto it = graph.programs.begin(); it != graph.programs.end();) {
    const auto& p = it->second;
    it = p.nodes.empty() && p.publishes.empty() && p.subscribes.empty() ? graph.programs.erase(it)
                                                                        : std::next(it);
  }
  return graph;
}

namespace {

struct Edges {
  std::set<std::string> writers, readers;  // program names
};

// topic -> who writes it and who reads it (a subscription's pattern matched against it)
std::map<std::string, Edges> edges_of(const Graph& graph) {
  std::map<std::string, Edges> edges;
  for (const auto& [zid, program] : graph.programs) {
    for (const auto& topic : program.publishes) {
      edges[topic].writers.insert(program.name());
    }
  }
  for (auto& [topic, e] : edges) {
    for (const auto& [zid, program] : graph.programs) {
      for (const auto& pattern : program.subscribes) {
        if (key_matches(pattern, topic)) {
          e.readers.insert(program.name());
        }
      }
    }
  }
  return edges;
}

}  // namespace

std::string to_text(const Graph& graph) {
  std::string out = fmt::format("run {}: {} program{}\n", graph.run, graph.programs.size(),
                                graph.programs.size() == 1 ? "" : "s");
  std::vector<const GraphProgram*> order;
  for (const auto& [zid, p] : graph.programs) {
    order.push_back(&p);
  }
  std::sort(order.begin(), order.end(), [](auto* a, auto* b) { return a->name() < b->name(); });
  for (const auto* p : order) {
    std::set<std::string> others = p->nodes;
    others.erase(p->name());
    out += fmt::format("{}  (session {}{})\n", p->name(), p->zid.substr(0, 8),
                       others.empty() ? "" : ", also " + join(others));
    out += "  publishes:  " + (p->publishes.empty() ? std::string("-") : join(p->publishes)) + "\n";
    out += "  subscribes: " + (p->subscribes.empty() ? std::string("-") : join(p->subscribes)) + "\n";
  }
  const auto edges = edges_of(graph);
  if (!edges.empty()) {
    out += "topics:\n";
    size_t width = 0;
    for (const auto& [topic, e] : edges) {
      width = std::max(width, topic.size());
    }
    for (const auto& [topic, e] : edges) {
      out += fmt::format("  {:<{}}  {} -> {}\n", topic, width, join(e.writers),
                         e.readers.empty() ? std::string("(nobody)") : join(e.readers));
    }
  }
  return out;
}

std::string to_json(const Graph& graph) {
  nlohmann::json out;
  out["run"] = graph.run;
  auto& programs = out["programs"] = nlohmann::json::array();
  for (const auto& [zid, p] : graph.programs) {
    programs.push_back({{"name", p.name()},
                        {"session", p.zid},
                        {"nodes", p.nodes},
                        {"publishes", p.publishes},
                        {"subscribes", p.subscribes}});
  }
  auto& topics = out["topics"] = nlohmann::json::array();
  for (const auto& [topic, e] : edges_of(graph)) {
    topics.push_back({{"topic", topic}, {"writers", e.writers}, {"readers", e.readers}});
  }
  return out.dump(2) + "\n";
}

}  // namespace ksu_autonomy
