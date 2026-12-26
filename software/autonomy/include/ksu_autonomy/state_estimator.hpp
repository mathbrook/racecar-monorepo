#pragma once

// The stack's own estimate of the car's state (sim/AUTONOMY.md, step 3): pose, velocity and
// yaw rate, from what the car senses of itself on CAN, the VectorNav's frames and the wheel
// speeds, never the plant's truth.
//
// An extended Kalman filter (mherb/kalman, on Eigen) over a planar car: position, heading, body
// velocity (forward, left), yaw rate, and the gyro's bias. The accelerometer drives the
// prediction; the VectorNav's position, NED velocity, heading and gyro, and the wheel speed,
// each correct it as their frame arrives, on their own time. So a late or missing frame (a
// GNSS dropout) costs accuracy, not the estimate.
//
// The pose is in a local frame at `origin`, x east and y north, heading counter-clockwise from
// east: the track's own frame while the stack is given the track (tracks/<name>.json), and the
// frame it starts in once it maps for itself.
//
// Not thread-safe: the caller serializes the on_* calls and the readers.

#include <memory>

namespace ksu_autonomy {

struct StateEstimatorConfig {
  // Where the local frame's origin is on the earth
  double origin_lat_deg = 0, origin_lon_deg = 0;

  // How far each sensor is trusted: one standard deviation of its frame's error, as it is
  // after the frame's own resolution (0.01 m/s, 0.01 degrees, 0.01 rad/s, 1 rpm)
  double position_std_m = 0.15;
  double velocity_std_mps = 0.1;
  double yaw_std_rad = 0.01;
  double yaw_rate_std_radps = 0.01;
  double wheel_speed_std_mps = 0.4;  // wheel slip, the steering and the wheel's own resolution

  // How much the car does that the model doesn't know, per square root of a second: the
  // accelerometer's error and what's in it of the car's rotation, the yaw acceleration, the
  // gyro bias's walk
  double accel_noise_mps2 = 0.5;
  double yaw_accel_noise_radps2 = 3.0;
  double gyro_bias_walk_radps = 1e-3;
};

// What the filter says, in its local frame
struct StateEstimate {
  double x = 0, y = 0;              // m
  double yaw = 0;                   // rad, counter-clockwise from the x axis, in (-pi, pi]
  double vx = 0, vy = 0;            // m/s, in the car's frame (forward, left)
  double yaw_rate = 0;              // rad/s, + counter-clockwise
  double accel_x = 0, accel_y = 0;  // the last accelerometer reading, m/s^2 (forward, left)
  double gyro_bias = 0;             // rad/s
  // One standard deviation of each, from the filter's covariance
  double x_std = 0, y_std = 0, yaw_std = 0, vx_std = 0, vy_std = 0, yaw_rate_std = 0;
};

class StateEstimator {
 public:
  explicit StateEstimator(const StateEstimatorConfig& config);
  ~StateEstimator();
  StateEstimator(StateEstimator&&) noexcept;
  StateEstimator& operator=(StateEstimator&&) noexcept;

  // The sensors' frames, in the units and conventions of the VectorNav's CAN frames. `t` is
  // when the frame came, in seconds on any one clock; times must not go backwards.
  void on_position(double t, double lat_deg, double lon_deg);
  void on_velocity(double t, double v_north, double v_east);  // m/s
  void on_yaw(double t, double yaw_deg);                      // clockwise from north
  void on_yaw_rate(double t, double wz_radps);                // about z, down
  void on_accel(double t, double ax, double ay_right);        // m/s^2, x forward, y right
  void on_wheel_speed(double t, double speed_mps);            // the mean of the wheels' speeds

  // Carries the estimate forward to `t`, on the last accelerometer reading
  void predict_to(double t);

  // Whether it has heard the position, velocity and heading to start from. Until it has, the
  // estimate is nothing
  bool ready() const;
  // Seconds since the last position frame, as of `t`: how long it's been dead-reckoning
  double position_age(double t) const;
  StateEstimate estimate() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace ksu_autonomy
