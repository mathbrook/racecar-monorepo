// ksu::PosePipe, a Gazebo system: the car where the plant says, a scan from there, back down a pipe
// (sim/AUTONOMY.md step 4). Gazebo does no physics for the car; the plant is the physics. The world
// (gen_world.py) steps one scan period at a time and its gpu_lidar renders at every step.
//
// Two file descriptors, inherited from whoever started `gz sim` (ksu_autonomy_gz_lidar):
//
//   to it, KSU_GZ_POSE_FD (default 3), a line per scan wanted:   "SEQ X Y Z ROLL PITCH YAW"
//   from it, KSU_GZ_CLOUD_FD (default 4): "ready" once it has the car, then per scan
//                                          "SEQ N" and N points of 20 bytes each:
//                                          x y z intensity float32, ring uint16, 2 bytes padding
//
// The points are in the sensor's frame, as Gazebo gives them, those with no return left out. While
// no scan is wanted the world waits in PreUpdate, so it steps only when asked: the sim's clock
// (lockstep) holds Gazebo with everything else. Once one is wanted, the pose is set and the world
// steps until a scan rendered at or after that step comes (a step renders the pose set before
// it), so a slow first render costs time, not a scan from the wrong place.
#include <gz/msgs/pointcloud_packed.pb.h>

#include <gz/math/Pose3.hh>
#include <gz/plugin/Register.hh>
#include <gz/sim/EntityComponentManager.hh>
#include <gz/sim/System.hh>
#include <gz/sim/components/Model.hh>
#include <gz/sim/components/Name.hh>
#include <gz/sim/components/Pose.hh>
#include <gz/transport/Node.hh>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace ksu {

namespace {

int env_fd(const char* name, int fallback) {
  const char* v = std::getenv(name);
  return v != nullptr ? std::atoi(v) : fallback;
}

// One point as it goes down the pipe
#pragma pack(push, 1)
struct Point {
  float x, y, z, intensity;
  uint16_t ring, pad;
};
#pragma pack(pop)
static_assert(sizeof(Point) == 20);

}  // namespace

class PosePipe : public gz::sim::System, public gz::sim::ISystemConfigure, public gz::sim::ISystemPreUpdate {
 public:
  void Configure(const gz::sim::Entity&, const std::shared_ptr<const sdf::Element>& sdf,
                 gz::sim::EntityComponentManager&, gz::sim::EventManager&) override {
    model_name_ = sdf->Get<std::string>("model", "car").first;
    const std::string topic = sdf->Get<std::string>("topic", "os1/points").first;
    in_ = fdopen(env_fd("KSU_GZ_POSE_FD", 3), "r");
    out_ = fdopen(env_fd("KSU_GZ_CLOUD_FD", 4), "w");
    if (in_ == nullptr || out_ == nullptr) {
      std::fprintf(stderr, "ksu::PosePipe: no pipes (KSU_GZ_POSE_FD, KSU_GZ_CLOUD_FD): %s\n", std::strerror(errno));
      std::exit(2);
    }
    node_.Subscribe("/" + topic, &PosePipe::OnCloud, this);
    std::fprintf(stderr, "ksu::PosePipe: %s posed from the pipe, scans from /%s\n", model_name_.c_str(),
                 topic.c_str());
  }

  void PreUpdate(const gz::sim::UpdateInfo& info, gz::sim::EntityComponentManager& ecm) override {
    if (info.paused) {
      return;
    }
    // The car, once the world has its models (they come after the world's plugins): then it's ready
    if (car_ == gz::sim::kNullEntity) {
      car_ = ecm.EntityByComponents(gz::sim::components::Model(), gz::sim::components::Name(model_name_));
      if (car_ == gz::sim::kNullEntity) {
        if (++looked_ > 100) {
          std::fprintf(stderr, "ksu::PosePipe: no model %s in the world\n", model_name_.c_str());
          std::quick_exit(2);
        }
        return;
      }
      std::lock_guard lock(out_mutex_);
      std::fputs("ready\n", out_);
      std::fflush(out_);
    }
    if (pending_.load()) {
      // The scan asked for may be rendering still (the sensors render on their own thread): a
      // moment for it, then, if it hasn't come, another step at the same pose
      std::unique_lock lock(out_mutex_);
      if (!done_.wait_for(lock, std::chrono::milliseconds(200), [this] { return !pending_.load(); })) {
        return;
      }
    }
    char* line = nullptr;
    size_t size = 0;
    const ssize_t n = getline(&line, &size, in_);
    if (n < 0) {
      std::fprintf(stderr, "ksu::PosePipe: the pipe closed: Gazebo goes too\n");
      std::fflush(stderr);
      std::quick_exit(0);
    }
    unsigned long long seq = 0;
    double x = 0, y = 0, z = 0, roll = 0, pitch = 0, yaw = 0;
    const int got = std::sscanf(line, "%llu %lf %lf %lf %lf %lf %lf", &seq, &x, &y, &z, &roll, &pitch, &yaw);
    free(line);
    if (got != 7) {
      std::fprintf(stderr, "ksu::PosePipe: a pose line it doesn't read\n");
      std::quick_exit(2);
    }
    auto* pose = ecm.Component<gz::sim::components::Pose>(car_);
    *pose = gz::sim::components::Pose(gz::math::Pose3d(x, y, z, roll, pitch, yaw));
    ecm.SetChanged(car_, gz::sim::components::Pose::typeId, gz::sim::ComponentState::OneTimeChange);
    {
      std::lock_guard lock(out_mutex_);
      seq_ = seq;
      from_ = info.simTime;
    }
    pending_.store(true);
  }

 private:
  void OnCloud(const gz::msgs::PointCloudPacked& msg) {
    if (!pending_.load()) {
      return;
    }
    const auto stamp = std::chrono::seconds(msg.header().stamp().sec()) +
                       std::chrono::nanoseconds(msg.header().stamp().nsec());
    std::lock_guard lock(out_mutex_);
    if (stamp < from_) {
      return;  // rendered before the pose was set
    }
    int ox = -1, oy = -1, oz = -1, oi = -1, oring = -1;
    for (const auto& f : msg.field()) {
      const int o = int(f.offset());
      if (f.name() == "x") ox = o;
      else if (f.name() == "y") oy = o;
      else if (f.name() == "z") oz = o;
      else if (f.name() == "intensity") oi = o;
      else if (f.name() == "ring" && f.datatype() == gz::msgs::PointCloudPacked::Field::UINT16) oring = o;
    }
    if (ox < 0 || oy < 0 || oz < 0) {
      std::fprintf(stderr, "ksu::PosePipe: a cloud without x, y, z\n");
      std::quick_exit(2);
    }
    const auto& data = msg.data();
    const size_t step = msg.point_step(), count = msg.width() * msg.height();
    points_.clear();
    points_.reserve(count);
    for (size_t i = 0; i < count && (i + 1) * step <= data.size(); ++i) {
      const char* p = data.data() + i * step;
      Point out{};
      std::memcpy(&out.x, p + ox, 4);
      std::memcpy(&out.y, p + oy, 4);
      std::memcpy(&out.z, p + oz, 4);
      if (!std::isfinite(out.x) || !std::isfinite(out.y) || !std::isfinite(out.z)) {
        continue;  // no return
      }
      if (oi >= 0) std::memcpy(&out.intensity, p + oi, 4);
      if (oring >= 0) {
        std::memcpy(&out.ring, p + oring, 2);
      } else {
        out.ring = uint16_t(msg.width() > 0 ? i / msg.width() : 0);
      }
      points_.push_back(out);
    }
    std::fprintf(out_, "%llu %zu\n", seq_, points_.size());
    std::fwrite(points_.data(), sizeof(Point), points_.size(), out_);
    std::fflush(out_);
    pending_.store(false);
    done_.notify_all();
  }

  std::string model_name_;
  gz::sim::Entity car_ = gz::sim::kNullEntity;
  int looked_ = 0;
  FILE* in_ = nullptr;
  FILE* out_ = nullptr;
  gz::transport::Node node_;
  std::mutex out_mutex_;
  std::condition_variable done_;
  std::atomic<bool> pending_{false};
  unsigned long long seq_ = 0;
  std::chrono::steady_clock::duration from_{};
  std::vector<Point> points_;
};

}  // namespace ksu

GZ_ADD_PLUGIN(ksu::PosePipe, gz::sim::System, gz::sim::ISystemConfigure, gz::sim::ISystemPreUpdate)
