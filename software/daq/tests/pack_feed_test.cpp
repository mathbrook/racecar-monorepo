// The plant takes its pack from the BMS once it has heard it, and keeps its own until then.
#include "ksu_daq/sim/pack_feed.hpp"

#include <gtest/gtest.h>

#include <vector>

using ksu_daq::sim::PackFeed;

TEST(PackFeed, LeavesThePlantsOwnPackUntilHeard) {
  PackFeed feed;
  std::vector<double> x = {605, 1.0, 25};
  EXPECT_FALSE(feed.apply(x, 0, 1, 2));
  EXPECT_EQ(x, (std::vector<double>{605, 1.0, 25}));
  EXPECT_FALSE(feed.heard());
}

TEST(PackFeed, TakesWhatTheBmsReported) {
  PackFeed feed;
  feed.on_voltage(571.3);
  feed.on_soc(0.9);
  feed.on_temp(27);
  std::vector<double> x = {605, 1.0, 25};
  EXPECT_TRUE(feed.apply(x, 0, 1, 2));
  EXPECT_EQ(x, (std::vector<double>{571.3, 0.9, 27}));
  EXPECT_TRUE(feed.heard());
}

TEST(PackFeed, OnlyTheFieldsHeard) {
  PackFeed feed;
  feed.on_temp(30);
  std::vector<double> x = {605, 1.0, 25};
  EXPECT_FALSE(feed.apply(x, 0, 1, 2));
  EXPECT_EQ(x, (std::vector<double>{605, 1.0, 30}));
}
