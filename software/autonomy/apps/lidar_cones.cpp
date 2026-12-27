// ksu_autonomy_lidar_cones: the stack's LiDAR cone detector (lidar_cones.hpp, sim/AUTONOMY.md step
// 4). Takes the OS1's scans (perception/os1/points, foxglove.PointCloud) and publishes the cones in
// each (perception/os1/cones, ConeArray in base_link, stamped with the scan's time), as every cone
// sensor does, so the driver's mapper takes them as they are. Its liveliness token is
// perception/os1: the driver's supervisor watches it.
//
// With --clock it's a member of the sim's clock: at each tick it waits for the scans the tick's
// counts say were sent before it (ksu_autonomy_gz_lidar's), detects, publishes, and acks with the
// cone messages it has sent, which the driver waits for in turn. So a scan's cones reach the
// driver two ticks after its time, whatever the machine. Without --clock (the car) it detects each
// scan as it comes.
#include "ksu_autonomy/lidar_cones.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cstring>
#include <iostream>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "foxglove/PointCloud.pb.h"
#include "ksu/autonomy/v1/cones.pb.h"
#include "ksu_autonomy/app.hpp"
#include "ksu_autonomy/clock.hpp"
#include "ksu_autonomy/liveliness.hpp"
#include "ksu_autonomy/lockstep.hpp"
#include "ksu_autonomy/transport.hpp"

static_assert(std::endian::native == std::endian::little, "foxglove.PointCloud's fields are little-endian");

namespace {

constexpr const char* kUsage =
    R"(Usage: ksu_autonomy_lidar_cones [--in T] [--out T] [--clock NAME] [--range-max M] [--run NAME]
                                [--connect LOC] [--listen LOC] [--no-scout]

  --in T         the scans (default perception/os1/points, foxglove.PointCloud)
  --out T        the cones (default perception/os1/cones, ConeArray in base_link)
  --clock NAME   step on the sim's clock in lockstep as member NAME (sim/AUTONOMY.md "The clock")
  --range-max M  cones only within M of the sensor (default 25)
)";

using ksu_autonomy::LidarConeColour;

ksu::autonomy::v1::ConeColor to_proto(LidarConeColour c) {
  switch (c) {
    case LidarConeColour::kBlue:
      return ksu::autonomy::v1::CONE_COLOR_BLUE;
    case LidarConeColour::kYellow:
      return ksu::autonomy::v1::CONE_COLOR_YELLOW;
    case LidarConeColour::kOrange:
      return ksu::autonomy::v1::CONE_COLOR_ORANGE;
    case LidarConeColour::kOrangeLarge:
      return ksu::autonomy::v1::CONE_COLOR_ORANGE_LARGE;
    case LidarConeColour::kUnknown:
      break;
  }
  return ksu::autonomy::v1::CONE_COLOR_UNSPECIFIED;
}

// The scan's points, by its fields' names (x, y, z, and intensity and ring if it has them). A field
// that doesn't fit in a point's stride makes the scan unreadable. The bytes are copied as they are:
// foxglove.PackedElementField says little-endian, which every machine the stack runs on is (x86, the
// Pi's and the Orin's arm64)
bool unpack(const foxglove::PointCloud& cloud, std::vector<ksu_autonomy::LidarPoint>& out) {
  int ox = -1, oy = -1, oz = -1, oi = -1, oring = -1;
  for (const auto& f : cloud.fields()) {
    const int o = int(f.offset());
    const bool f32 = f.type() == foxglove::PackedElementField::FLOAT32;
    if (f.name() == "x" && f32)
      ox = o;
    else if (f.name() == "y" && f32)
      oy = o;
    else if (f.name() == "z" && f32)
      oz = o;
    else if (f.name() == "intensity" && f32)
      oi = o;
    else if (f.name() == "ring" && f.type() == foxglove::PackedElementField::UINT16)
      oring = o;
  }
  const size_t stride = cloud.point_stride();
  if (ox < 0 || oy < 0 || oz < 0 || stride == 0) return false;
  const auto fits = [&](int offset, size_t size) { return offset < 0 || size_t(offset) + size <= stride; };
  if (!fits(ox, 4) || !fits(oy, 4) || !fits(oz, 4) || !fits(oi, 4) || !fits(oring, 2)) return false;
  const auto& data = cloud.data();
  out.resize(data.size() / stride);
  for (size_t i = 0; i < out.size(); ++i) {
    const char* p = data.data() + i * stride;
    auto& q = out[i];
    std::memcpy(&q.x, p + ox, 4);
    std::memcpy(&q.y, p + oy, 4);
    std::memcpy(&q.z, p + oz, 4);
    if (oi >= 0) std::memcpy(&q.intensity, p + oi, 4);
    if (oring >= 0) std::memcpy(&q.ring, p + oring, 2);
  }
  return true;
}

struct Stats {
  std::map<std::string, std::vector<double>> ms;
  void add(const std::string& stage, double v) { ms[stage].push_back(v); }
  void log() {
    for (auto& [stage, v] : ms) {
      if (v.empty()) continue;
      std::sort(v.begin(), v.end());
      double sum = 0;
      for (const double x : v) sum += x;
      spdlog::info("  {:<9} mean {:6.2f} ms, median {:6.2f}, p95 {:6.2f}, max {:6.2f}", stage,
                   sum / double(v.size()), v[v.size() / 2], v[std::min(v.size() - 1, v.size() * 95 / 100)],
                   v.back());
    }
  }
};

}  // namespace

int main(int argc, char** argv) {
  using namespace ksu_autonomy;
  std::string in, out, clock_name;
  LidarConesConfig config;
  SessionOptions options;
  try {
    Args args(argc, argv, {"in", "out", "clock", "range-max"}, {"help"});
    if (args.has("help")) {
      std::cerr << kUsage << kSessionUsage;
      return 0;
    }
    options = session_options(args);
    in = args.get("in", "perception/os1/points");
    out = args.get("out", "perception/os1/cones");
    validate_topic(in);
    validate_topic(out);
    clock_name = args.get("clock");
    config.range_max_m = args.get_number("range-max", config.range_max_m);
    if (!args.positional().empty() || !(config.range_max_m > config.range_min_m)) {
      throw std::invalid_argument("bad arguments");
    }
  } catch (const std::invalid_argument& e) {
    std::cerr << e.what() << "\n" << kUsage << kSessionUsage;
    return 1;
  }
  options.lossless = !clock_name.empty();
  install_stop_handlers();

  Stats stats;
  uint64_t scans = 0, cones_out = 0;
  try {
    Session session(options);
    Subscriber scans_in(session, {in});
    Publisher publisher(session);
    Alive alive(session, "perception/os1");
    std::optional<lockstep::Member> member;
    if (!clock_name.empty()) {
      member.emplace(session, clock_name);
      member->join();
    }
    spdlog::info("LiDAR cones from {} to {} under {}{}", in, out, session.prefix(),
                 clock_name.empty() ? "" : ", on the sim's clock as " + clock_name);

    foxglove::PointCloud cloud;
    std::vector<LidarPoint> points;
    uint32_t seq = 0;
    const auto detect = [&](const Envelope& e) {
      const auto start = std::chrono::steady_clock::now();
      if (!cloud.ParseFromString(e.bytes) || !unpack(cloud, points)) {
        spdlog::warn("a scan on {} this doesn't read", in);
        return;
      }
      const auto& pose = cloud.pose();
      const LidarMount mount{pose.position().x(),
                             pose.position().y(),
                             pose.position().z(),
                             pose.orientation().x(),
                             pose.orientation().y(),
                             pose.orientation().z(),
                             pose.has_orientation() ? pose.orientation().w() : 1.0};
      const auto parsed = std::chrono::steady_clock::now();
      LidarConesTimings t;
      const auto cones = detect_cones(points, mount, config, &t);
      ksu::autonomy::v1::ConeArray message;
      message.mutable_header()->set_stamp_ns(uint64_t(cloud.timestamp().seconds()) * 1'000'000'000ULL +
                                             uint64_t(cloud.timestamp().nanos()));
      message.mutable_header()->set_seq(seq++);
      message.mutable_header()->set_frame_id("base_link");
      for (const auto& c : cones) {
        auto* m = message.add_cones();
        m->set_x(c.x);
        m->set_y(c.y);
        m->set_color(to_proto(c.colour));
        m->set_confidence(c.confidence);
      }
      publisher.publish(out, message);
      ++cones_out;
      ++scans;
      stats.add("unpack", std::chrono::duration<double, std::milli>(parsed - start).count());
      stats.add("crop", t.crop_ms);
      stats.add("ground", t.ground_ms);
      stats.add("cluster", t.cluster_ms);
      stats.add("classify", t.classify_ms);
      stats.add("total",
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
      if (scans % 50 == 1) {
        spdlog::info("scan {}: {} points, {} kept, {} above the ground, {} clusters, {} cones", scans,
                     t.points_in, t.points_kept, t.points_above_ground, t.clusters, cones.size());
      }
    };

    std::optional<lockstep::Tick> tick;
    while (!g_stop) {
      if (!member) {
        if (const auto e = scans_in.receive(std::chrono::milliseconds(100))) detect(*e);
        continue;
      }
      if (tick) {
        member->ack(*tick, tick->t_ns + lockstep::kStepNs, {{out, cones_out}});
        tick.reset();
      }
      tick = member->next(std::chrono::milliseconds(100));
      if (!tick) continue;
      set_sim_now(tick->t_ns);
      const auto it = tick->frames.find(in);
      const uint64_t want = it == tick->frames.end() ? 0 : it->second;
      if (!scans_in.wait_received(in, want, std::chrono::seconds(10))) {
        spdlog::critical("scan {} on {} never came", want, in);
        return 3;
      }
      while (const auto e = scans_in.receive(std::chrono::milliseconds(0))) detect(*e);
    }
  } catch (const std::exception& e) {
    spdlog::critical("ksu_autonomy_lidar_cones: {}", e.what());
    return 1;
  }
  spdlog::info("{} scans, wall time per scan by stage:", scans);
  stats.log();
  return 0;
}
