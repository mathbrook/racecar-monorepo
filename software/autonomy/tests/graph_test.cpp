#include "ksu_autonomy/graph.hpp"

#include <gtest/gtest.h>

#include <nlohmann/json.hpp>

using namespace ksu_autonomy;

namespace {

AdminEntry entry(const std::string& kind, const std::string& key, const std::string& zid) {
  return {kind, key, {zid}};
}

const std::string kP = "ksu/r1";

std::vector<AdminEntry> run_entries() {
  return {
      entry("token", kP + "/@alive/driver", "d"),
      entry("publisher", kP + "/state/estimate", "d"),
      entry("publisher", kP + "/supervisor/status", "d"),
      entry("subscriber", kP + "/perception/os1/cones", "d"),
      entry("subscriber", kP + "/clock", "d"),
      entry("token", kP + "/@alive/plant", "p"),
      entry("token", kP + "/@alive/perception/os1", "p"),
      entry("publisher", kP + "/perception/os1/cones", "p"),
      entry("subscriber", kP + "/supervisor/status", "p"),
      entry("token", kP + "/@alive/recorder", "r"),
      entry("subscriber", kP + "/**", "r"),
      entry("token", "ksu/other/@alive/driver", "x"),  // another run
  };
}

}  // namespace

TEST(AdminReply, ParsesKindKeyAndSources) {
  const auto e = parse_admin_reply("@/abc/peer/publisher/ksu/r1/state/estimate", R"({"peers":["d1","d2"]})");
  ASSERT_TRUE(e);
  EXPECT_EQ(e->kind, "publisher");
  EXPECT_EQ(e->key, "ksu/r1/state/estimate");
  EXPECT_EQ(e->sources, (std::vector<std::string>{"d1", "d2"}));
  // No sources in the payload: the session that answered
  const auto t = parse_admin_reply("@/abc/peer/token/ksu/r1/@alive/driver", "not json");
  ASSERT_TRUE(t);
  EXPECT_EQ(t->sources, std::vector<std::string>{"abc"});
  EXPECT_FALSE(parse_admin_reply("@/abc/peer/queryable/ksu/r1/x", "{}"));
  EXPECT_FALSE(parse_admin_reply("ksu/r1/x", "{}"));
}

TEST(Graph, ProgramsByTheirTokensWithWhatEachPublishesAndSubscribes) {
  const Graph g = build_graph(kP, run_entries());
  EXPECT_EQ(g.run, "r1");
  ASSERT_EQ(g.programs.size(), 3u);  // the other run's token isn't here
  const auto& d = g.programs.at("d");
  EXPECT_EQ(d.name(), "driver");
  EXPECT_EQ(d.publishes, (std::set<std::string>{"state/estimate", "supervisor/status"}));
  EXPECT_EQ(d.subscribes, std::set<std::string>{"perception/os1/cones"});  // the clock is left out
  const auto& p = g.programs.at("p");
  EXPECT_EQ(p.name(), "plant");  // a token with no "/" names the program
  EXPECT_EQ(p.nodes, (std::set<std::string>{"plant", "perception/os1"}));
  EXPECT_EQ(build_graph(kP, run_entries(), true).programs.at("d").subscribes.count("clock"), 1u);
}

TEST(Graph, TextShowsProgramsAndWhoWritesAndReadsEachTopic) {
  const std::string text = to_text(build_graph(kP, run_entries()));
  EXPECT_NE(text.find("run r1: 3 programs"), std::string::npos) << text;
  EXPECT_NE(text.find("plant  (session p, also perception/os1)"), std::string::npos) << text;
  // The recorder's "**" reads every topic; the driver reads the cones; the plant reads the status
  EXPECT_NE(text.find("perception/os1/cones  plant -> driver, recorder"), std::string::npos) << text;
  EXPECT_NE(text.find("supervisor/status     driver -> plant, recorder"), std::string::npos) << text;
  EXPECT_NE(text.find("state/estimate        driver -> recorder"), std::string::npos) << text;
}

TEST(Graph, JsonHasProgramsAndTopics) {
  const auto json = nlohmann::json::parse(to_json(build_graph(kP, run_entries())));
  EXPECT_EQ(json["run"], "r1");
  ASSERT_EQ(json["programs"].size(), 3u);
  ASSERT_EQ(json["topics"].size(), 3u);
  bool found = false;
  for (const auto& t : json["topics"]) {
    if (t["topic"] == "supervisor/status") {
      found = true;
      EXPECT_EQ(t["writers"], nlohmann::json::array({"driver"}));
      EXPECT_EQ(t["readers"], nlohmann::json::array({"plant", "recorder"}));
    }
  }
  EXPECT_TRUE(found);
}
