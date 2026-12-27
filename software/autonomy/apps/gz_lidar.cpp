// ksu_autonomy_gz_lidar: the OS1 as Gazebo renders it, on the stack's transport (sim/AUTONOMY.md
// step 4). The sim's side, not the stack's: it stands in for the LiDAR's own driver on the car.
//
// It runs Gazebo (sim/gazebo `ksu-gz-os1 TRACK.json`, whose pose pipe plugin reads fd 3 and writes
// fd 4) and, as a member of the sim's clock, at each scan's time (the sensor's rate_hz):
//
//   1. waits for the plant's pose of that tick, sim/truth/pose (foxglove.PoseInFrame): the tick's
//      counts say how many the plant has sent, so it's the right one whatever the link's timing;
//   2. sends it down the pipe: Gazebo puts the car there, steps, and renders the scan;
//   3. publishes the scan on perception/os1/points (foxglove.PointCloud, the sensor's frame, its
//      mount in base_link as the cloud's pose), stamped with the pose's time;
//   4. acks the tick with how many it has published, for the LiDAR's cone detector to wait on.
//
// So a scan takes as long as Gazebo takes to render it and the sim's clock waits: rendering
// slower than real time is the same run, only slower. The scan is instantaneous (a real OS1
// sweeps its columns over the 100 ms); the stack hears it at the next tick.
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spdlog/spdlog.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstring>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <toml++/toml.hpp>
#include <vector>

#include "foxglove/PointCloud.pb.h"
#include "foxglove/PoseInFrame.pb.h"
#include "ksu_autonomy/app.hpp"
#include "ksu_autonomy/lockstep.hpp"
#include "ksu_autonomy/transport.hpp"

namespace {

constexpr const char* kUsage =
    R"(Usage: ksu_autonomy_gz_lidar --clock NAME --sensor FILE [--topic T] [--run NAME] [--connect LOC]
                             [--listen LOC] [--no-scout] -- PROGRAM [ARGS...]

  --clock NAME   its name on the sim's clock (it runs only in lockstep: big-sim --fast)
  --sensor FILE  the LiDAR's numbers (sim/gazebo/sensors/os1.toml): its rate and mount
  --topic T      where the scans go (default perception/os1/points)
  PROGRAM        Gazebo with the pose pipe on fds 3 and 4 (sim/gazebo: ksu-gz-os1 TRACK.json)
)";

constexpr const char* kPoseTopic = "sim/truth/pose";

// How long it waits for Gazebo: to load, for the first scan (its shaders compile), for each after.
// The plant's --clock-timeout must be longer than the pose wait and the first scan together, or it
// drops this member while Gazebo is still rendering: big-sim gives it 90 s with --sensors rendered-lidar
constexpr std::chrono::seconds kReadyWait{40}, kPoseWait{10}, kFirstScanWait{60}, kScanWait{30};

// Reads exactly n bytes from fd, waiting up to the timeout for each part: false if it closed or
// took too long
bool read_exact(int fd, char* out, size_t n, std::chrono::milliseconds timeout) {
  size_t got = 0;
  while (got < n) {
    pollfd p{fd, POLLIN, 0};
    const int r = poll(&p, 1, int(timeout.count()));
    if (r < 0 && errno == EINTR && !ksu_autonomy::g_stop) continue;
    if (r <= 0) return false;
    const ssize_t k = read(fd, out + got, n - got);
    if (k < 0 && errno == EINTR) continue;
    if (k <= 0) return false;
    got += size_t(k);
  }
  return true;
}

std::optional<std::string> read_line(int fd, std::chrono::milliseconds timeout) {
  std::string line;
  char c = 0;
  while (read_exact(fd, &c, 1, timeout)) {
    if (c == '\n') return line;
    line += c;
  }
  return std::nullopt;
}

struct Mount {
  double x = 0, y = 0, z = 0, pitch = 0;  // m, rad
};

}  // namespace

int main(int argc, char** argv) {
  using namespace ksu_autonomy;
  int split = 1;
  while (split < argc && std::string(argv[split]) != "--") ++split;
  std::string name, topic;
  double rate_hz = 10;
  Mount mount;
  SessionOptions options;
  try {
    Args args(split, argv, {"clock", "sensor", "topic"}, {"help"});
    if (args.has("help")) {
      std::cerr << kUsage << kSessionUsage;
      return 0;
    }
    options = session_options(args);
    name = args.get("clock");
    topic = args.get("topic", "perception/os1/points");
    validate_topic(topic);
    if (name.empty() || !args.has("sensor") || split + 1 >= argc || !args.positional().empty()) {
      throw std::invalid_argument("needs --clock NAME, --sensor FILE and -- PROGRAM");
    }
    const auto sensor = toml::parse_file(args.get("sensor"));
    rate_hz = sensor["rate_hz"].value_or(10.0);
    mount = {sensor["mount_x"].value_or(0.0), sensor["mount_y"].value_or(0.0),
             sensor["mount_z"].value_or(0.0), sensor["mount_pitch_deg"].value_or(0.0) * M_PI / 180};
    if (!(rate_hz > 0 && rate_hz <= 100)) {
      throw std::invalid_argument("--sensor: rate_hz must be in (0, 100]");
    }
  } catch (const toml::parse_error& e) {
    std::cerr << "--sensor: " << e.description() << "\n";
    return 1;
  } catch (const std::invalid_argument& e) {
    std::cerr << e.what() << "\n" << kUsage << kSessionUsage;
    return 1;
  }
  options.lossless = true;
  const uint64_t period_ns = uint64_t(std::llround(1e9 / rate_hz));

  int to_child[2], from_child[2];
  if (pipe(to_child) != 0 || pipe(from_child) != 0) {
    spdlog::critical("pipe: {}", std::strerror(errno));
    return 1;
  }
  const pid_t child = fork();
  if (child < 0) {
    spdlog::critical("fork: {}", std::strerror(errno));
    return 1;
  }
  if (child == 0) {
    prctl(PR_SET_PDEATHSIG, SIGTERM);  // if this goes, so does Gazebo
    const int in = fcntl(to_child[0], F_DUPFD, 10), out = fcntl(from_child[1], F_DUPFD, 10);
    dup2(in, 3);
    dup2(out, 4);
    for (const int fd : {to_child[0], to_child[1], from_child[0], from_child[1], in, out}) {
      if (fd != 3 && fd != 4) close(fd);
    }
    execvp(argv[split + 1], argv + split + 1);
    std::fprintf(stderr, "ksu_autonomy_gz_lidar: %s: %s\n", argv[split + 1], std::strerror(errno));
    _exit(127);
  }
  close(to_child[0]);
  close(from_child[1]);
  const int poses_fd = to_child[1], clouds_fd = from_child[0];
  signal(SIGPIPE, SIG_IGN);
  install_stop_handlers();
  struct sigaction stop_action{};
  stop_action.sa_handler = [](int) { g_stop = true; };
  sigaction(SIGINT, &stop_action, nullptr);
  sigaction(SIGTERM, &stop_action, nullptr);

  std::vector<double> render_ms;
  int status = 0;
  const auto finish = [&](int code) {
    // The summary first: a run that ends kills its programs soon after
    if (!render_ms.empty()) {
      auto sorted = render_ms;
      std::sort(sorted.begin(), sorted.end());
      double sum = 0;
      for (const double v : sorted) sum += v;
      spdlog::info(
          "{} scans rendered: wall time per scan (pose to points) mean {:.1f} ms, median {:.1f}, p95 {:.1f}, "
          "max {:.1f} (the first {:.0f})",
          sorted.size(), sum / double(sorted.size()), sorted[sorted.size() / 2],
          sorted[std::min(sorted.size() - 1, sorted.size() * 95 / 100)], sorted.back(), render_ms.front());
    }
    close(poses_fd);  // the pipe closed: Gazebo exits
    // About 3 s for it to go by itself, then for good: a hung Gazebo mustn't hold the run's end
    bool gone = false;
    for (int i = 0; i < 30 && !gone; ++i) {
      gone = waitpid(child, &status, WNOHANG) != 0;
      if (!gone) usleep(100'000);
    }
    if (!gone) {
      kill(child, SIGKILL);
      waitpid(child, &status, 0);
    }
    return code;
  };

  try {
    Session session(options);
    Subscriber poses(session, {kPoseTopic});
    Publisher publisher(session);
    lockstep::Member member(session, name);
    // Gazebo loads the world and its render engine first: seconds. Inside the 60 s the plant waits for
    // its members to join (wait_for_members), so a Gazebo that never comes fails here first, saying so
    const auto ready = read_line(clouds_fd, kReadyWait);
    if (!ready || *ready != "ready") {
      spdlog::critical("Gazebo didn't say it was ready in {} s", kReadyWait.count());
      return finish(1);
    }
    member.join();
    spdlog::info("Gazebo's OS1 at {:.0f} Hz on {} under {}, on the sim's clock as {}", rate_hz, topic,
                 session.prefix(), name);

    foxglove::PointCloud cloud;
    cloud.set_frame_id("base_link");
    cloud.mutable_pose()->mutable_position()->set_x(mount.x);
    cloud.mutable_pose()->mutable_position()->set_y(mount.y);
    cloud.mutable_pose()->mutable_position()->set_z(mount.z);
    cloud.mutable_pose()->mutable_orientation()->set_y(std::sin(mount.pitch / 2));
    cloud.mutable_pose()->mutable_orientation()->set_w(std::cos(mount.pitch / 2));
    cloud.set_point_stride(20);
    const auto field = [&](const char* n, uint32_t offset, foxglove::PackedElementField::NumericType type) {
      auto* f = cloud.add_fields();
      f->set_name(n);
      f->set_offset(offset);
      f->set_type(type);
    };
    field("x", 0, foxglove::PackedElementField::FLOAT32);
    field("y", 4, foxglove::PackedElementField::FLOAT32);
    field("z", 8, foxglove::PackedElementField::FLOAT32);
    field("intensity", 12, foxglove::PackedElementField::FLOAT32);
    field("ring", 16, foxglove::PackedElementField::UINT16);

    uint64_t published = 0;
    foxglove::PoseInFrame pose;
    std::string data;
    while (!g_stop) {
      const auto tick = member.next(std::chrono::milliseconds(100));
      if (!tick) {
        if (waitpid(child, &status, WNOHANG) == child) {
          spdlog::error("Gazebo exited");
          return 1;
        }
        continue;
      }
      // The plant's pose of this tick: as many as the tick says it has sent
      const auto it = tick->frames.find(kPoseTopic);
      const uint64_t want = it == tick->frames.end() ? 0 : it->second;
      if (want == 0) {
        spdlog::critical("no {} from the plant (big-sim gives it --truth-pose)", kPoseTopic);
        return finish(1);
      }
      if (!poses.wait_received(kPoseTopic, want, kPoseWait)) {
        spdlog::critical("the plant's pose {} of the tick at {} ns never came", want, tick->t_ns);
        return finish(1);
      }
      while (const auto e = poses.receive(std::chrono::milliseconds(0))) {
        pose.ParseFromString(e->bytes);
      }
      const auto& q = pose.pose().orientation();
      const double yaw =
          std::atan2(2 * (q.w() * q.z() + q.x() * q.y()), 1 - 2 * (q.y() * q.y() + q.z() * q.z()));
      const double pitch = std::asin(std::clamp(2 * (q.w() * q.y() - q.z() * q.x()), -1.0, 1.0));
      const double roll =
          std::atan2(2 * (q.w() * q.x() + q.y() * q.z()), 1 - 2 * (q.x() * q.x() + q.y() * q.y()));
      const auto& p = pose.pose().position();
      const auto asked = std::chrono::steady_clock::now();
      const std::string request = fmt::format("{} {:.6f} {:.6f} {:.6f} {:.6f} {:.6f} {:.6f}\n", published,
                                              p.x(), p.y(), p.z(), roll, pitch, yaw);
      if (write(poses_fd, request.data(), request.size()) != ssize_t(request.size())) {
        spdlog::critical("Gazebo's pipe: {}", std::strerror(errno));
        return finish(1);
      }
      const auto timeout = published == 0 ? kFirstScanWait : kScanWait;
      const auto header = read_line(clouds_fd, timeout);
      unsigned long long seq = 0, count = 0;
      if (!header || std::sscanf(header->c_str(), "%llu %llu", &seq, &count) != 2 || seq != published) {
        spdlog::critical("Gazebo: no scan for pose {} in {} s", published, timeout.count());
        return finish(1);
      }
      data.resize(count * 20);
      if (!read_exact(clouds_fd, data.data(), data.size(), timeout)) {
        spdlog::critical("Gazebo: scan {} cut short", published);
        return finish(1);
      }
      render_ms.push_back(
          std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - asked).count());
      *cloud.mutable_timestamp() = pose.timestamp();
      cloud.set_data(data);
      publisher.publish(topic, cloud);
      ++published;
      member.ack(*tick, tick->t_ns + period_ns, {{topic, published}});
    }
  } catch (const std::exception& e) {
    spdlog::critical("ksu_autonomy_gz_lidar: {}", e.what());
    return finish(1);
  }
  return finish(0);
}
