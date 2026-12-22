// The plant's cone sensors on the stack's transport: a scan arrives as a ConeArray, on the
// sensor's topic, in the car's frame, carrying only what a sensor reports.
#include "../ksu_daq_plant_app/cone_publisher.hpp"

#include <gtest/gtest.h>

#include <unistd.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>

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

  const std::filesystem::path dir = std::filesystem::temp_directory_path() / ("cone_publisher_test." + std::to_string(getpid()));
  std::filesystem::create_directories(dir);
  const std::string endpoint = "ipc://" + (dir / "perception").string();

  Cone ahead;
  ahead.x = 10;
  ahead.y = 2;
  ahead.color = "yellow";
  ahead.side = "right";
  Cone behind;
  behind.x = -10;
  behind.color = "blue";

  ksu_daq::plant::ConePublisher publisher(endpoint, {c}, 1);
  ASSERT_EQ(publisher.sensors(), 1u);
  zmq::context_t context;
  ksu_autonomy::Subscriber subscriber(context, {endpoint}, {"perception/front/cones"});

  // A subscriber that has just connected misses what's sent before it's joined: scan until heard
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

  std::filesystem::remove_all(dir);
}
