#pragma once

// The plant's cone sensors on the stack's transport (software/autonomy, sim/AUTONOMY.md step 3):
// each sensor (ksu_daq/sim/cone_sensor.hpp) scans the track's cones at its own rate and the
// result goes out as a ksu.autonomy.v1.ConeArray on perception/<sensor>/cones, in the car's
// frame ("base_link"). All the stack gets is what a detector would say: the truth stays here.

#include "ksu/autonomy/v1/cones.pb.h"
#include "ksu_autonomy/transport.hpp"
#include "ksu_daq/sim/cone_sensor.hpp"

#include <spdlog/spdlog.h>

#include <map>
#include <memory>
#include <string>
#include <vector>
#include <zmq.hpp>

namespace ksu_daq::plant {

class ConePublisher {
 public:
  // Binds `endpoint`. A failure to (a stale socket we can't take over) is the caller's to
  // report: the plant's mission doesn't depend on its sensors being heard.
  ConePublisher(const std::string& endpoint, const std::vector<sim::ConeSensorConfig>& configs, uint64_t seed)
      : publisher_(context_, endpoint) {
    for (const auto& c : configs) {
      if (c.enabled) {
        sensors_.emplace_back(c, seed + sensors_.size());
      }
    }
  }

  size_t sensors() const { return sensors_.size(); }

  // Scans for every sensor that's due at `now_ns` (the stamp too) from the car at `pose`
  void step(uint64_t now_ns, const std::vector<sim::Cone>& cones, const sim::CarPose& pose) {
    for (auto& sensor : sensors_) {
      if (!sensor.due(int64_t(now_ns))) {
        continue;
      }
      ksu::autonomy::v1::ConeArray message;
      auto& seq = seq_[sensor.config().name];
      message.mutable_header()->set_stamp_ns(now_ns);
      message.mutable_header()->set_seq(seq++);
      message.mutable_header()->set_frame_id("base_link");
      for (const auto& d : sensor.scan(cones, pose)) {
        auto* cone = message.add_cones();
        cone->set_x(d.x);
        cone->set_y(d.y);
        cone->set_color(color(d.colour));
        cone->set_confidence(d.confidence);
      }
      publisher_.publish("perception/" + sensor.config().name + "/cones", message);
    }
  }

 private:
  static ksu::autonomy::v1::ConeColor color(sim::ConeColour c) {
    switch (c) {
      case sim::ConeColour::kBlue: return ksu::autonomy::v1::CONE_COLOR_BLUE;
      case sim::ConeColour::kYellow: return ksu::autonomy::v1::CONE_COLOR_YELLOW;
      case sim::ConeColour::kOrange: return ksu::autonomy::v1::CONE_COLOR_ORANGE;
      case sim::ConeColour::kOrangeLarge: return ksu::autonomy::v1::CONE_COLOR_ORANGE_LARGE;
    }
    return ksu::autonomy::v1::CONE_COLOR_UNSPECIFIED;
  }

  zmq::context_t context_;
  ksu_autonomy::Publisher publisher_;
  std::vector<sim::ConeSensor> sensors_;
  std::map<std::string, uint32_t> seq_;
};

}  // namespace ksu_daq::plant
