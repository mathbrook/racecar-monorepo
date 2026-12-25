#include "ksu_autonomy/cone_mapper.hpp"

#include <algorithm>
#include <cmath>

namespace ksu_autonomy {

namespace {

struct Candidate {
  double chi2;
  size_t detection, landmark;
};

}  // namespace

void ConeMapper::update(uint64_t stamp_ns, const Pose& pose, const std::vector<Detection>& detections) {
  ++scans_;
  const double c = std::cos(pose.yaw), s = std::sin(pose.yaw);

  // The detections in the map's frame, each with its variance (isotropic: the detector's at
  // that range, and the pose's)
  struct Placed {
    double x, y, var;
    Colour colour;
    float confidence;
  };
  std::vector<Placed> placed;
  for (const auto& d : detections) {
    if (d.confidence < config_.min_confidence) {
      continue;
    }
    const double range = std::hypot(d.x, d.y);
    const double sigma = config_.sigma_m + config_.sigma_per_m * range;
    const double var = sigma * sigma + 0.5 * (pose.x_std * pose.x_std + pose.y_std * pose.y_std) +
                       pose.yaw_std * pose.yaw_std * range * range;
    placed.push_back({pose.x + c * d.x - s * d.y, pose.y + s * d.x + c * d.y, var, d.colour, d.confidence});
  }

  // Each detection against each landmark inside the gate; the closest pairs first, each
  // detection and landmark in one pair
  std::vector<Candidate> candidates;
  for (size_t i = 0; i < placed.size(); ++i) {
    for (size_t j = 0; j < landmarks_.size(); ++j) {
      const auto& l = landmarks_[j];
      const double dx = placed[i].x - l.x, dy = placed[i].y - l.y;
      if (dx * dx + dy * dy > config_.gate_m * config_.gate_m) {
        continue;
      }
      const double sxx = l.pxx + placed[i].var, syy = l.pyy + placed[i].var, sxy = l.pxy;
      const double det = sxx * syy - sxy * sxy;
      const double chi2 = (syy * dx * dx - 2 * sxy * dx * dy + sxx * dy * dy) / det;
      if (chi2 <= config_.gate_chi2) {
        candidates.push_back({chi2, i, j});
      }
    }
  }
  std::sort(candidates.begin(), candidates.end(),
            [](const Candidate& a, const Candidate& b) { return a.chi2 < b.chi2; });
  std::vector<bool> detection_used(placed.size(), false), landmark_used(landmarks_.size(), false);
  const double floor_var = config_.floor_std_m * config_.floor_std_m;
  for (const auto& cand : candidates) {
    if (detection_used[cand.detection] || landmark_used[cand.landmark]) {
      continue;
    }
    detection_used[cand.detection] = landmark_used[cand.landmark] = true;
    const auto& d = placed[cand.detection];
    auto& l = landmarks_[cand.landmark];
    // The Kalman update, H = I: K = P (P + R)^-1
    const double sxx = l.pxx + d.var, syy = l.pyy + d.var, sxy = l.pxy;
    const double det = sxx * syy - sxy * sxy;
    const double kxx = (l.pxx * syy - l.pxy * sxy) / det, kxy = (-l.pxx * sxy + l.pxy * sxx) / det;
    const double kyx = (l.pxy * syy - l.pyy * sxy) / det, kyy = (-l.pxy * sxy + l.pyy * sxx) / det;
    const double dx = d.x - l.x, dy = d.y - l.y;
    l.x += kxx * dx + kxy * dy;
    l.y += kyx * dx + kyy * dy;
    const double pxx = (1 - kxx) * l.pxx - kxy * l.pxy;
    const double pxy = (1 - kxx) * l.pxy - kxy * l.pyy;
    const double pyy = -kyx * l.pxy + (1 - kyy) * l.pyy;
    l.pxx = std::max(pxx, floor_var);
    l.pyy = std::max(pyy, floor_var);
    l.pxy = pxy;
    l.votes[size_t(d.colour)] += d.confidence;
    ++l.hits;
  }

  for (size_t i = 0; i < placed.size(); ++i) {
    if (detection_used[i]) {
      continue;
    }
    Landmark l;
    l.x = placed[i].x;
    l.y = placed[i].y;
    l.pxx = l.pyy = placed[i].var;
    l.votes[size_t(placed[i].colour)] = placed[i].confidence;
    l.hits = 1;
    l.first_ns = stamp_ns;
    landmarks_.push_back(l);
  }

  // A landmark that hasn't been seen enough in its time was a stray
  const auto stale = [&](const Landmark& l) {
    return l.hits<config_.confirm_hits&& double(int64_t(stamp_ns) - int64_t(l.first_ns)) * 1e-9> config_
        .tentative_s;
  };
  landmarks_.erase(std::remove_if(landmarks_.begin(), landmarks_.end(), stale), landmarks_.end());
}

MapCone ConeMapper::to_cone(const Landmark& l) const {
  MapCone m;
  m.x = l.x;
  m.y = l.y;
  const auto best = std::max_element(l.votes.begin(), l.votes.end());
  m.colour = Colour(best - l.votes.begin());
  double total = 0;
  for (double v : l.votes) {
    total += v;
  }
  m.colour_share = total > 0 ? *best / total : 0;
  m.hits = l.hits;
  m.std_m = std::sqrt(0.5 * (l.pxx + l.pyy));
  return m;
}

std::vector<MapCone> ConeMapper::cones() const {
  std::vector<MapCone> out;
  for (const auto& l : landmarks_) {
    if (l.hits >= config_.confirm_hits) {
      out.push_back(to_cone(l));
    }
  }
  return out;
}

size_t ConeMapper::tentative() const {
  return size_t(std::count_if(landmarks_.begin(), landmarks_.end(),
                              [&](const Landmark& l) { return l.hits < config_.confirm_hits; }));
}

void PoseHistory::add(uint64_t stamp_ns, const Pose& pose) {
  poses_.emplace_back(stamp_ns, pose);
  while (!poses_.empty() && stamp_ns > poses_.front().first && stamp_ns - poses_.front().first > keep_ns_) {
    poses_.pop_front();
  }
}

bool PoseHistory::at(uint64_t stamp_ns, Pose& out) const {
  if (poses_.empty()) {
    return false;
  }
  if (stamp_ns <= poses_.front().first) {
    out = poses_.front().second;
    return true;
  }
  if (stamp_ns >= poses_.back().first) {
    out = poses_.back().second;
    return true;
  }
  const auto after = std::lower_bound(poses_.begin(), poses_.end(), stamp_ns,
                                      [](const auto& p, uint64_t t) { return p.first < t; });
  const auto before = after - 1;
  const double f = double(stamp_ns - before->first) / double(after->first - before->first);
  const Pose& a = before->second;
  const Pose& b = after->second;
  out = b;
  out.x = a.x + f * (b.x - a.x);
  out.y = a.y + f * (b.y - a.y);
  out.yaw = a.yaw + f * std::remainder(b.yaw - a.yaw, 2 * M_PI);
  return true;
}

}  // namespace ksu_autonomy
