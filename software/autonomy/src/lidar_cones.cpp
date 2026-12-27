#include "ksu_autonomy/lidar_cones.hpp"

#include <pcl/ModelCoefficients.h>
#include <pcl/point_cloud.h>
#include <pcl/point_types.h>
#include <pcl/sample_consensus/method_types.h>
#include <pcl/sample_consensus/model_types.h>
#include <pcl/search/kdtree.h>
#include <pcl/segmentation/extract_clusters.h>
#include <pcl/segmentation/sac_segmentation.h>

#include <algorithm>
#include <chrono>
#include <cmath>

namespace ksu_autonomy {

namespace {

using Clock = std::chrono::steady_clock;

double ms_since(Clock::time_point t) {
  return std::chrono::duration<double, std::milli>(Clock::now() - t).count();
}

// The cone's colour from its returns' heights above the ground and their intensities
void classify(const std::vector<std::pair<double, float>>& returns, double height, const LidarConesConfig& c,
              LidarCone& cone) {
  if (height >= c.large_min_height_m) {
    cone.colour = LidarConeColour::kOrangeLarge;
    cone.confidence = c.confidence_pattern;
    return;
  }
  double stripe = 0, body = 0;
  int n_stripe = 0, n_body = 0;
  for (const auto& [h, intensity] : returns) {
    if (h >= c.stripe_low_m && h <= c.stripe_high_m) {
      stripe += intensity;
      ++n_stripe;
    } else if (h <= c.body_low_max_m || h >= c.body_high_min_m) {
      body += intensity;
      ++n_body;
    }
  }
  if (n_body == 0) {
    return;  // unknown
  }
  body /= n_body;
  if (n_stripe > 0) {
    stripe /= n_stripe;
    if (stripe > c.stripe_ratio * body) {  // a white stripe: blue or small orange
      cone.colour = body <= c.blue_body_max ? LidarConeColour::kBlue : LidarConeColour::kOrange;
      cone.confidence = c.confidence_pattern;
      return;
    }
    if (stripe * c.stripe_ratio < body) {  // a black stripe: yellow
      cone.colour = LidarConeColour::kYellow;
      cone.confidence = c.confidence_pattern;
      return;
    }
  }
  // No stripe seen (too few rings on it): the body's brightness alone, less sure
  if (body <= c.blue_body_max) {
    cone.colour = LidarConeColour::kBlue;
    cone.confidence = c.confidence_body;
  } else if (body >= c.yellow_body_min) {
    cone.colour = LidarConeColour::kYellow;
    cone.confidence = c.confidence_body;
  }
}

}  // namespace

std::vector<LidarCone> detect_cones(const std::vector<LidarPoint>& scan, const LidarMount& m,
                                    const LidarConesConfig& c, LidarConesTimings* timings) {
  LidarConesTimings t;
  t.points_in = int(scan.size());
  auto start = Clock::now();

  // Into base_link, and only what could be a cone: in range, not the car, not overhead
  const double xx = 1 - 2 * (m.qy * m.qy + m.qz * m.qz), xy = 2 * (m.qx * m.qy - m.qz * m.qw),
               xz = 2 * (m.qx * m.qz + m.qy * m.qw), yx = 2 * (m.qx * m.qy + m.qz * m.qw),
               yy = 1 - 2 * (m.qx * m.qx + m.qz * m.qz), yz = 2 * (m.qy * m.qz - m.qx * m.qw),
               zx = 2 * (m.qx * m.qz - m.qy * m.qw), zy = 2 * (m.qy * m.qz + m.qx * m.qw),
               zz = 1 - 2 * (m.qx * m.qx + m.qy * m.qy);
  pcl::PointCloud<pcl::PointXYZI>::Ptr cloud(new pcl::PointCloud<pcl::PointXYZI>);
  cloud->reserve(scan.size() / 4);
  const double r2_min = c.range_min_m * c.range_min_m, r2_max = c.range_max_m * c.range_max_m;
  for (const auto& p : scan) {
    if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) continue;  // no return, or garbage
    const double x = m.x + xx * p.x + xy * p.y + xz * p.z, y = m.y + yx * p.x + yy * p.y + yz * p.z,
                 z = m.z + zx * p.x + zy * p.y + zz * p.z;
    const double dx = x - m.x, dy = y - m.y, r2 = dx * dx + dy * dy;
    if (r2 < r2_min || r2 > r2_max || z > c.z_max_m) continue;
    if (x > c.self_x_min && x < c.self_x_max && std::abs(y) < c.self_half_width) continue;
    pcl::PointXYZI q;
    q.x = float(x);
    q.y = float(y);
    q.z = float(z);
    q.intensity = std::isfinite(p.intensity) ? p.intensity : 0.0f;
    cloud->push_back(q);
  }
  t.points_kept = int(cloud->size());
  t.crop_ms = ms_since(start);

  // The ground: a plane near level through the low returns (RANSAC, PCL's fixed seed: the same
  // scan gives the same plane). Without one (too little low, or no plane through most of it), the ground
  // is base_link's z = 0
  start = Clock::now();
  double a = 0, b = 0, cz = 1, d = 0;
  {
    pcl::PointCloud<pcl::PointXYZ>::Ptr low(new pcl::PointCloud<pcl::PointXYZ>);
    for (const auto& p : *cloud) {
      if (p.z < c.ground_seed_m) low->push_back(pcl::PointXYZ(p.x, p.y, p.z));
    }
    if (low->size() >= 50) {
      pcl::SACSegmentation<pcl::PointXYZ> seg;
      seg.setOptimizeCoefficients(true);
      seg.setModelType(pcl::SACMODEL_PERPENDICULAR_PLANE);
      seg.setAxis(Eigen::Vector3f(0, 0, 1));
      seg.setEpsAngle(c.ground_max_tilt_deg * M_PI / 180);
      seg.setMethodType(pcl::SAC_RANSAC);
      seg.setDistanceThreshold(c.ground_threshold_m);
      seg.setMaxIterations(c.ground_iterations);
      seg.setInputCloud(low);
      pcl::ModelCoefficients coefficients;
      pcl::PointIndices inliers;
      seg.segment(inliers, coefficients);
      // A plane through only a few of the low returns isn't the ground (a car beside, a kerb, grass):
      // base_link's z = 0 is a better guess
      if (coefficients.values.size() == 4 &&
          double(inliers.indices.size()) >= c.ground_min_inlier_share * double(low->size())) {
        t.ground_fitted = true;
        a = coefficients.values[0];
        b = coefficients.values[1];
        cz = coefficients.values[2];
        d = coefficients.values[3];
        if (cz < 0) {  // its normal up
          a = -a, b = -b, cz = -cz, d = -d;
        }
      }
    }
  }
  const auto above = [&](const pcl::PointXYZI& p) { return a * p.x + b * p.y + cz * p.z + d; };
  pcl::PointCloud<pcl::PointXYZI>::Ptr objects(new pcl::PointCloud<pcl::PointXYZI>);
  for (const auto& p : *cloud) {
    if (above(p) > c.ground_threshold_m) objects->push_back(p);
  }
  t.points_above_ground = int(objects->size());
  t.ground_ms = ms_since(start);

  // The objects on it: Euclidean clusters, flat (a cone's returns are close in x and y)
  start = Clock::now();
  std::vector<pcl::PointIndices> clusters;
  if (!objects->empty()) {
    pcl::search::KdTree<pcl::PointXYZI>::Ptr tree(new pcl::search::KdTree<pcl::PointXYZI>);
    tree->setInputCloud(objects);
    pcl::EuclideanClusterExtraction<pcl::PointXYZI> ec;
    ec.setClusterTolerance(c.cluster_tolerance_m);
    ec.setMinClusterSize(c.cluster_min_points);
    ec.setMaxClusterSize(c.cluster_max_points);
    ec.setSearchMethod(tree);
    ec.setInputCloud(objects);
    ec.extract(clusters);
  }
  t.clusters = int(clusters.size());
  t.cluster_ms = ms_since(start);

  // Which are cones, where, and what colour
  start = Clock::now();
  std::vector<LidarCone> cones;
  std::vector<std::pair<double, float>> returns;
  for (const auto& cluster : clusters) {
    double min_x = 1e9, max_x = -1e9, min_y = 1e9, max_y = -1e9, sx = 0, sy = 0, top = 0;
    returns.clear();
    for (const int i : cluster.indices) {
      const auto& p = (*objects)[size_t(i)];
      min_x = std::min(min_x, double(p.x));
      max_x = std::max(max_x, double(p.x));
      min_y = std::min(min_y, double(p.y));
      max_y = std::max(max_y, double(p.y));
      sx += p.x;
      sy += p.y;
      const double h = above(p);
      top = std::max(top, h);
      returns.emplace_back(h, p.intensity);
    }
    if (std::max(max_x - min_x, max_y - min_y) > c.cone_max_width_m || top < c.cone_min_height_m ||
        top > c.cone_max_height_m) {
      continue;  // not a cone's size
    }
    const double n = double(cluster.indices.size());
    double x = sx / n, y = sy / n;
    // The returns are on the near side: the axis is further along the ray
    const double dx = x - m.x, dy = y - m.y, r = std::hypot(dx, dy);
    if (r > 1e-6) {
      x += c.centre_offset_m * dx / r;
      y += c.centre_offset_m * dy / r;
    }
    LidarCone cone;
    cone.x = x;
    cone.y = y;
    cone.points = int(cluster.indices.size());
    cone.height = top;
    cone.confidence = 0.5f;  // a cone, colour unknown, unless classify knows better
    classify(returns, top, c, cone);
    cones.push_back(cone);
  }
  t.classify_ms = ms_since(start);
  if (timings != nullptr) {
    *timings = t;
  }
  return cones;
}

}  // namespace ksu_autonomy
