// The plant's cone sensors on the stack's transport: a scan arrives as a ConeArray, on the
// sensor's topic, in the car's frame, carrying only what a sensor reports.
#include "../ksu_daq_plant_app/cone_publisher.hpp"

#include <gtest/gtest.h>

#include <unistd.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <thread>

using namespace std::chrono_literals;
using ksu_daq::sim::Cone;
using ksu_daq::sim::ConeSensorConfig;

TEST(ConePublisher, AScanArrivesAsAConeArray) {
  ConeSensorConfig c;
  c.name = "front";
  c.rate_hz = 10;
  c.fov_h_deg = 90;
  c.range_min_m = 1;
  c.range_max_m = 20;
  c.range_sigma_m = c.range_sigma_per_m = c.bearing_sigma_deg = 0;

  // One session for both ends, with a run of its own and no multicast: nothing else can hear it
  ksu_autonomy::SessionOptions options;
  options.run = "cone-publisher-test-" + std::to_string(getpid());
  options.scout = false;
  ksu_autonomy::Session session(options);

  Cone ahead;
  ahead.x = 10;
  ahead.y = 2;
  ahead.color = "yellow";
  ahead.side = "right";
  Cone behind;
  behind.x = -10;
  behind.color = "blue";

  ksu_daq::plant::ConePublisher publisher(session, {c}, 1);
  ASSERT_EQ(publisher.sensors(), 1u);
  ksu_autonomy::Subscriber subscriber(session, {"perception/front/cones"});

  // A subscription takes a moment to reach the publisher: scan until heard
  std::optional<ksu_autonomy::Envelope> heard;
  for (uint64_t t = 1'000'000'000; t < 4'000'000'000 && !heard; t += 100'000'000) {
    publisher.step(t, {ahead, behind}, {0, 0, 0});
    heard = subscriber.receive(50ms);
  }
  ASSERT_TRUE(heard);
  EXPECT_EQ(heard->topic, "perception/front/cones");
  EXPECT_EQ(heard->type, "ksu.autonomy.v1.ConeArray");
  ksu::autonomy::v1::ConeArray array;
  ASSERT_TRUE(array.ParseFromString(heard->bytes));
  EXPECT_EQ(array.header().frame_id(), "base_link");
  ASSERT_EQ(array.cones_size(), 1);  // the one behind is out of view
  EXPECT_NEAR(array.cones(0).x(), 10, 1e-9);
  EXPECT_NEAR(array.cones(0).y(), 2, 1e-9);
  EXPECT_EQ(array.cones(0).color(), ksu::autonomy::v1::CONE_COLOR_YELLOW);
}

// Each sensor is a node of the stack: its token is there while the publisher is, can be withdrawn
// (a sensor dying: the perception-lost fault) and comes back
TEST(ConePublisher, EachSensorHoldsALivenessToken) {
  ConeSensorConfig c;
  c.name = "front";
  ksu_autonomy::SessionOptions options;
  options.run = "cone-alive-test-" + std::to_string(getpid());
  options.scout = false;
  ksu_autonomy::Session session(options);
  ksu_autonomy::NodeWatch watch(session);
  const auto eventually = [&](auto&& f) {
    for (int i = 0; i < 500 && !f(); ++i) std::this_thread::sleep_for(10ms);
    return f();
  };
  {
    ksu_daq::plant::ConePublisher publisher(session, {c}, 1);
    EXPECT_TRUE(eventually([&] { return watch.count_under("perception/front") == 1; }));
    publisher.set_alive(false);
    EXPECT_TRUE(eventually([&] { return watch.count_under("perception") == 0; }));
    publisher.set_alive(true);
    EXPECT_TRUE(eventually([&] { return watch.count_under("perception") == 1; }));
  }
  EXPECT_TRUE(eventually([&] { return watch.count_under("perception") == 0; }));
}
