#pragma once

// A track as kmslap export-plant writes it (tracks/<name>.json): the centerline, the cones
// with their side, and where the local frame (x east, y north, m) sits on the earth.

#include <optional>
#include <string>
#include <vector>

namespace ksu_daq::sim {

struct Cone {
  double x = 0, y = 0;
  std::string side;  // left, right (meaningless for the start chute)
  std::string role;  // course, start chute; a DV track's: course, lane (entry and exit), timing, spare
  std::string color;  // a DV track's (DD.1.1): blue, yellow, orange, orange_large; else none
};

// A line across a DV track (start, finish, skidpad's start/stop), and where along the
// centerline the car crosses it: each time, in order
struct TimingLine {
  std::string name;
  std::vector<double> s;
};

struct Track {
  std::string name;
  std::vector<double> x, y, heading;  // the centerline
  std::vector<double> s;              // m along it, if the file gives it
  std::vector<double> w_left, w_right;  // m from it to each edge, if the file gives them
  std::vector<double> left_x, left_y, right_x, right_y;  // its edges, if the track has them
  bool closed = true;
  std::vector<Cone> cones;
  double cone_radius = 0.15;
  double origin_lon = 0, origin_lat = 0;
  // A DV track's (kmslap export-dv): its event (acceleration, ebs-test, skidpad, autocross; empty
  // otherwise), its timing lines, and where along the centerline (the line driven) the
  // finish is and how far past it the car must have stopped
  std::string kind;
  std::vector<TimingLine> lines;
  double s_finish = -1, stop_within = 0;
  // The EBS test (DI.2.2): where along the line the car must have reached ebs_speed (m/s, 40 km/h)
  // by; stop_within is then from where the remote stop is pressed
  double s_ebs = -1, ebs_speed = 0;

  static std::optional<Track> load(const std::string& path, std::string& error);

  // The course cones (not the start chute) a car at (x, y, heading psi) touches: its footprint
  // a rectangle half_length by half_width about that point
  std::vector<size_t> cones_touching(double x, double y, double psi, double half_length, double half_width) const;

  // The local frame's equirectangular projection, as kmslap made it
  void to_lat_lon(double x_m, double y_m, double& lat, double& lon) const;
};

}  // namespace ksu_daq::sim
