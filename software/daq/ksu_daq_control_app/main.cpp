// ksu_daq_control: the car computer's controller. Sends the VCU a torque ceiling
// (pi_torque_command) on the DAQ bus at a fixed rate and follows the VCU's view of it
// (vcu_pi_status). A process of its own, apart from the logger, so a stuck logger can't
// starve it (kms-vcu docs/pi-supervisor.md).
//
// Four controllers, --controller:
//   slip   slip-based traction control: kmslap's controller, the VCU's own lib/vcu_control,
//          from what the DAQ bus carries (ksu_daq/control/slip_controller.hpp). The ceiling is its
//          torque while it takes some away, else the maximum
//   fixed  (default) one ceiling for the whole run (--ceiling, default 240 Nm, the VCU's own
//          MAX_TORQUE_LIMIT_NM, so it takes no torque away): the simplest that exercises the path
//   qp, yaw  the hub motor cars: torque vectoring, each hub motor's torque on
//          pi_motor_torque_command (0x011) instead of a ceiling: kmslap's qp allocation or its
//          yaw rate control (ksu_daq/control/hub_torque_controller.hpp)
#include "ksu_daq/comms/onboard_link.hpp"
#include "ksu_daq/comms/socket_can.hpp"
#include "ksu_daq/control/hub_torque_controller.hpp"
#include "ksu_daq/control/pi_command.hpp"
#include "ksu_daq/control/slip_controller.hpp"
#include "ksu_daq/control/yaw_request.hpp"
#include "ksu_daq/core/signals.hpp"
#include "ksu_daq/models/vehicle_params.hpp"

#include "ksu/autonomy/v1/control.pb.h"
#include "ksu_autonomy/lockstep.hpp"
#include "ksu_autonomy/transport.hpp"

#include <spdlog/spdlog.h>

#include <getopt.h>
#include <pthread.h>
#include <sched.h>
#include <sys/mman.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cmath>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>

namespace {

using ksu_daq::comms::CanFrame;
using ksu_daq::comms::SocketCanReader;
using ksu_daq::comms::SocketCanSender;
using namespace ksu_daq::control;

enum class Controller { kFixed, kSlip, kQp, kYaw };

struct Options {
  std::string interface = "can0";
  Controller controller = Controller::kFixed;
  bool slip = false;  // --controller slip
  std::string params = std::string(KSU_DAQ_SHARE_DIR) + "/vehicle_params/" KSU_VEHICLE ".toml";
  // qp, yaw: the hub motor and the tyre (vehicle_params/torque_control/<vehicle>.toml)
  std::string calibration = std::string(KSU_DAQ_SHARE_DIR) + "/vehicle_params/torque_control/" KSU_VEHICLE ".toml";
  std::optional<HubTorqueController::Steering> steering;  // --steer-center and --steer-rad-per-count
  double steer_center = 2048;
  double steer_rad_per_count = 0;
  double ceiling_nm = 240;
  bool ceiling_given = false;  // --ceiling: only the fixed controller takes it
  bool engage = true;
  unsigned rate_hz = 100;
  int rt_priority = 0;
  std::string summary_file;  // --summary: where the end-of-run summary also goes
  std::chrono::seconds stats_interval{60};
  // With --clock NAME: a member of the sim's clock in lockstep (software/autonomy lockstep.hpp), on
  // the stack's transport
  std::string clock;
  ksu_autonomy::SessionOptions transport;
  // qp, yaw: take the stack's yaw rate request (control/yaw_request, #445) on the same transport
  bool yaw_request = false;
  // The CM5's on-board link to the MCU (#582): its SPI, the commands' first path; CAN mirrors
  // every can_mirror-th frame (0: none)
  std::string link;
  unsigned can_mirror = 1;
};

void usage(const char* program, std::ostream& out) {
  out << "Usage: " << program << " [options]\n"
      << "\n"
      << "  -c, --can-interface NAME   the DAQ bus (default can0)\n"
      << "      --controller NAME      fixed (default): the same ceiling throughout, --ceiling;\n"
      << "                             slip: traction control on the slip it sees on the bus;\n"
      << "                             qp or yaw (hub motor cars): torque vectoring, each motor's torque\n"
      << "      --params FILE          slip, qp, yaw: the vehicle's parameters (default vehicle_params/" KSU_VEHICLE ".toml)\n"
      << "      --calibration FILE     qp, yaw: the hub motor and tyre (default\n"
      << "                             vehicle_params/torque_control/" KSU_VEHICLE ".toml)\n"
      << "      --steer-center COUNTS  qp, yaw: the steering pot's raw count straight ahead (default 2048)\n"
      << "      --steer-rad-per-count X  ...and road wheel radians per count, + left. Without it the pot isn't\n"
      << "                             used: the steer is the stack's only (dv_drive_command)\n"
      << "      --ceiling NM           fixed: the ceiling to send (default 240, the VCU's maximum)\n"
      << "      --no-engage            send frames without asking for control\n"
      << "      --rate HZ              frames per second (default 100; the VCU falls back after 30 ms)\n"
      << "      --rt-priority N        run the control loop SCHED_FIFO at this priority (1-99)\n"
      << "      --summary FILE         also write the end-of-run summary here (key=value lines), for a run whose\n"
      << "                             log is cut off as it stops (sim/big-sim.nix)\n"
      << "  -s, --stats-interval SEC   seconds between log lines with counts (default 60, 0 = off)\n"
      << "      --clock NAME           step on the sim's clock in lockstep as member NAME, not the wall clock\n"
      << "                             (sim/AUTONOMY.md \"The clock\"); the clock's transport: --run NAME,\n"
      << "                             --connect LOC, --listen LOC, --no-scout\n"
      << "      --yaw-request          qp, yaw: aim for the stack's yaw rate request (control/yaw_request on the\n"
      << "                             same transport) while it's fresh and in order; its own target from the\n"
      << "                             steer when it isn't (ksu_daq/control/yaw_request.hpp)\n"
      << "      --link PATH            the CM5's on-board link to the MCU (its SPI, #582; here a Unix socket the SIL\n"
      << "                             VCU listens on): the commands there first, an exchange every tick on the\n"
      << "                             sim's clock (every period on the wall clock), vcu_pi_status back on it\n"
      << "      --can-mirror N         with --link, every Nth command also on CAN, the backup (default 1; 0: none)\n"
      << "  -h, --help                show this help\n";
}

template <typename T>
bool parse(const char* text, T& out) {
  const std::string_view view(text);
  const auto [end, err] = std::from_chars(view.data(), view.data() + view.size(), out);
  return err == std::errc() && end == view.data() + view.size();
}

enum Long { Ceiling = 1000, ControllerOpt, ParamsOpt, NoEngage, Rate, RtPriority, ClockOpt, RunOpt, ConnectOpt,
            ListenOpt, NoScoutOpt, CalibrationOpt, SteerCenterOpt, SteerScaleOpt, SummaryOpt,
            YawRequestOpt, LinkOpt, CanMirrorOpt };

std::optional<Options> parse_options(int argc, char** argv, int& exit_code) {
  static const option options[] = {
    {"can-interface", required_argument, nullptr, 'c'},
    {"ceiling", required_argument, nullptr, Ceiling},
    {"controller", required_argument, nullptr, ControllerOpt},
    {"params", required_argument, nullptr, ParamsOpt},
    {"calibration", required_argument, nullptr, CalibrationOpt},
    {"steer-center", required_argument, nullptr, SteerCenterOpt},
    {"steer-rad-per-count", required_argument, nullptr, SteerScaleOpt},
    {"no-engage", no_argument, nullptr, NoEngage},
    {"rate", required_argument, nullptr, Rate},
    {"rt-priority", required_argument, nullptr, RtPriority},
    {"summary", required_argument, nullptr, SummaryOpt},
    {"yaw-request", no_argument, nullptr, YawRequestOpt},
    {"link", required_argument, nullptr, LinkOpt},
    {"can-mirror", required_argument, nullptr, CanMirrorOpt},
    {"stats-interval", required_argument, nullptr, 's'},
    {"clock", required_argument, nullptr, ClockOpt},
    {"run", required_argument, nullptr, RunOpt},
    {"connect", required_argument, nullptr, ConnectOpt},
    {"listen", required_argument, nullptr, ListenOpt},
    {"no-scout", no_argument, nullptr, NoScoutOpt},
    {"help", no_argument, nullptr, 'h'},
    {nullptr, 0, nullptr, 0},
  };
  const auto fail = [&](const std::string& message) {
    std::cerr << argv[0] << ": " << message << "\n";
    exit_code = 2;
    return std::nullopt;
  };

  Options o;
  int opt = 0;
  while ((opt = getopt_long(argc, argv, "c:s:h", options, nullptr)) != -1) {
    switch (opt) {
      case 'c':
        o.interface = optarg;
        break;
      case Ceiling:
        o.ceiling_given = true;
        if (!parse(optarg, o.ceiling_nm) || o.ceiling_nm < 0 || o.ceiling_nm > 6553.5) {
          return fail("--ceiling takes newton-meters, 0 to 6553.5");
        }
        break;
      case ControllerOpt: {
        const std::string_view name(optarg);
        if (name == "slip") {
          o.controller = Controller::kSlip;
        } else if (name == "fixed") {
          o.controller = Controller::kFixed;
        } else if (name == "qp") {
          o.controller = Controller::kQp;
        } else if (name == "yaw") {
          o.controller = Controller::kYaw;
        } else {
          return fail("--controller takes fixed, slip, qp or yaw");
        }
        o.slip = o.controller == Controller::kSlip;
        break;
      }
      case ParamsOpt:
        o.params = optarg;
        break;
      case CalibrationOpt:
        o.calibration = optarg;
        break;
      case SteerCenterOpt:
        if (!parse(optarg, o.steer_center) || !(o.steer_center >= 0 && o.steer_center <= 65535)) {
          return fail("--steer-center takes the pot's raw count, 0 to 65535");
        }
        break;
      case SteerScaleOpt:
        if (!parse(optarg, o.steer_rad_per_count) || !std::isfinite(o.steer_rad_per_count) ||
            o.steer_rad_per_count == 0) {
          return fail("--steer-rad-per-count takes road wheel radians per count, not 0");
        }
        break;
      case NoEngage:
        o.engage = false;
        break;
      case Rate:
        if (!parse(optarg, o.rate_hz) || o.rate_hz < 1 || o.rate_hz > 1000) {
          return fail("--rate takes 1 to 1000 Hz");
        }
        break;
      case SummaryOpt:
        o.summary_file = optarg;
        break;
      case YawRequestOpt:
        o.yaw_request = true;
        break;
      case LinkOpt:
        o.link = optarg;
        break;
      case CanMirrorOpt:
        if (!parse(optarg, o.can_mirror) || o.can_mirror > 1000) {
          return fail("--can-mirror takes 0 to 1000");
        }
        break;
      case RtPriority:
        if (!parse(optarg, o.rt_priority) || o.rt_priority < 1 || o.rt_priority > 99) {
          return fail("--rt-priority takes 1 to 99");
        }
        break;
      case 's': {
        unsigned seconds = 0;
        if (!parse(optarg, seconds) || seconds > 86400) {
          return fail("--stats-interval takes a whole number of seconds");
        }
        o.stats_interval = std::chrono::seconds(seconds);
        break;
      }
      case ClockOpt:
        o.clock = optarg;
        break;
      case RunOpt:
        o.transport.run = optarg;
        break;
      case ConnectOpt:
        o.transport.connect.emplace_back(optarg);
        break;
      case ListenOpt:
        o.transport.listen.emplace_back(optarg);
        break;
      case NoScoutOpt:
        o.transport.scout = false;
        break;
      case 'h':
        usage(argv[0], std::cout);
        exit_code = 0;
        return std::nullopt;
      default:
        usage(argv[0], std::cerr);
        exit_code = 2;
        return std::nullopt;
    }
  }
  if (optind < argc) {
    return fail(std::string("unexpected argument '") + argv[optind] + "'");
  }
  if (o.steer_rad_per_count != 0) {
    o.steering = HubTorqueController::Steering{o.steer_center, o.steer_rad_per_count};
  }
  if (o.yaw_request && o.controller != Controller::kQp && o.controller != Controller::kYaw) {
    return fail("--yaw-request is for torque vectoring: --controller qp or yaw");
  }
  return o;
}

// With --clock, the sim's time (its tick's) stands in for the monotonic clock: set by the control loop
std::atomic<int64_t> g_sim_ns{-1};

// The stack's yaw rate request (#445, protocols/autonomy control.proto)
constexpr const char* kYawRequestTopic = "control/yaw_request";

int64_t monotonic_ns() {
  if (const int64_t sim = g_sim_ns.load(std::memory_order_relaxed); sim >= 0) {
    return sim;
  }
  timespec ts{};
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return int64_t{ts.tv_sec} * 1'000'000'000 + ts.tv_nsec;
}

// For the controller's freshness checks: wraps every 71 minutes, which the unsigned differences take in stride
uint32_t now_us() { return static_cast<uint32_t>(monotonic_ns() / 1'000); }

// The clock the stack stamps its messages with: the sim's with --clock (its tick's time, as the
// stack's now_ns()), else ns since the Unix epoch
uint64_t stamp_clock_ns() {
  if (const int64_t sim = g_sim_ns.load(std::memory_order_relaxed); sim >= 0) {
    return uint64_t(sim);
  }
  timespec ts{};
  clock_gettime(CLOCK_REALTIME, &ts);
  return uint64_t(ts.tv_sec) * 1'000'000'000 + uint64_t(ts.tv_nsec);
}

timespec to_timespec(int64_t ns) {
  return {static_cast<time_t>(ns / 1'000'000'000), static_cast<long>(ns % 1'000'000'000)};
}

}  // namespace

int main(int argc, char** argv) {
  ksu_daq::core::block_shutdown_signals();

  int exit_code = 0;
  const auto options = parse_options(argc, argv, exit_code);
  if (!options) {
    return exit_code;
  }
  Options o = *options;
  // The slip controller's car model, from the vehicle's parameters. The reader's thread feeds it and the
  // control loop steps it, with no lock between them: the SCHED_FIFO loop never waits for the reader
  std::unique_ptr<SlipController> slip;
  if (o.slip) {
    std::string error;
    const auto params = ksu_daq::models::VehicleParams::load(o.params, error);
    if (params) {
      slip = SlipController::create(*params, 1'000'000 / o.rate_hz, error);
    }
    if (!slip) {
      spdlog::critical("--controller slip: {}", error);
      return 1;
    }
    if (o.ceiling_given) {
      spdlog::warn("--ceiling {} is ignored by --controller slip (the ceiling is the controller's, or the VCU's maximum)",
                   o.ceiling_nm);
    }
    if (!SlipController::sees_motor()) {
      // A hub car: the VCU takes the ceiling as all the wheels' torque, so the EMRAX's 240 N m
      // would cap the four hubs together at a quarter of what they make
      spdlog::warn("this build's CAN has no inverter motor speed (M165), a hub car: --controller slip can't "
                   "control, and its {} Nm ceiling would cap all the wheels' torque, so it doesn't ask for "
                   "control (the VCU drives alone)",
                   SlipController::kMaxCeilingNm);
      o.engage = false;
    }
    spdlog::info("ksu_daq_control on {}: slip control ({}), {}, {} Hz", o.interface, o.params,
                 o.engage ? "asking for control" : "not asking for control", o.rate_hz);
  }
  // Torque vectoring (the hub motor cars): the same, fed by the reader and stepped by the control loop
  std::unique_ptr<HubTorqueController> hub;
  const bool vectoring = o.controller == Controller::kQp || o.controller == Controller::kYaw;
  if (vectoring) {
    std::string error;
    std::optional<TorqueCar> car;
    const auto params = ksu_daq::models::VehicleParams::load(o.params, error);
    const auto calibration =
      params ? ksu_daq::models::VehicleParams::load(o.calibration, error) : std::nullopt;
    if (calibration) {
      car = TorqueCar::from(*params, *calibration, error);
    }
    if (car) {
      HubTorqueController::Options options;
      options.mode = o.controller == Controller::kQp ? TorqueVectoring::Mode::kQp : TorqueVectoring::Mode::kYaw;
      options.period_us = 1'000'000 / o.rate_hz;
      options.steering = o.steering;
      hub = HubTorqueController::create(*car, options);
    }
    if (!hub) {
      spdlog::critical("--controller {}: {}", o.controller == Controller::kQp ? "qp" : "yaw",
                       error.empty() ? "not a hub motor car" : error);
      return 1;
    }
    if (o.ceiling_given) {
      spdlog::warn("--ceiling {} is ignored by torque vectoring (it sends each motor's torque)", o.ceiling_nm);
    }
    spdlog::info("ksu_daq_control on {}: torque vectoring, {} ({}, {}), steer from {}, {}, {} Hz", o.interface,
                 o.controller == Controller::kQp ? "qp allocation" : "yaw rate control", o.params, o.calibration,
                 o.steering ? "the stack or the pot" : "the stack only",
                 o.engage ? "asking for control" : "not asking for control", o.rate_hz);
  } else if (!o.slip) {
    if (!SlipController::sees_motor()) {
      // A hub car: one ceiling over all four wheels is the EMRAX's way (its 240 N m would cap
      // them together); torque vectoring (qp, yaw) is the hub cars' controller
      spdlog::warn("a hub car (no M165): --controller fixed doesn't ask for control (the VCU drives alone); "
                   "--controller qp or yaw controls the hub motors");
      o.engage = false;
    }
    spdlog::info("ksu_daq_control on {}: fixed ceiling {} Nm, {}, {} Hz", o.interface, o.ceiling_nm,
                 o.engage ? "asking for control" : "not asking for control", o.rate_hz);
  }

  if (o.rt_priority > 0 && mlockall(MCL_CURRENT | MCL_FUTURE) != 0) {
    spdlog::warn("can't lock memory ({}): page faults may delay the control loop", std::strerror(errno));
  }

  // The latest vcu_pi_status, its 8 bytes as one word, so the control loop could read it
  // without a lock
  std::atomic<uint64_t> status_raw{0};
  std::atomic<uint64_t> status_frames{0};
  // The last vcu_pi_status off the on-board link: while recent, CAN's copy is left
  std::atomic<int64_t> link_status_ns{INT64_MIN / 2};
  const auto take_status = [&](const CanFrame& frame) {
    uint64_t raw = 0;
    std::memcpy(&raw, frame.data.data(), sizeof(raw));
    status_raw.store(raw, std::memory_order_release);
    status_frames.fetch_add(1, std::memory_order_release);
  };
  SocketCanReader reader(o.interface, [&](const CanFrame& frame) {
    if (slip && !frame.extended && SlipController::wants(frame.id)) {
      slip->on_frame(frame.id, frame.data.data(), frame.len, now_us());
    }
    if (hub && !frame.extended && HubTorqueController::wants(frame.id)) {
      hub->on_frame(frame.id, frame.data.data(), frame.len, now_us());
    }
    if (!frame.extended && frame.id == vcu_pi_status_id() && frame.len == 8 &&
        monotonic_ns() - link_status_ns.load(std::memory_order_acquire) > 50'000'000) {
      take_status(frame);
    }
  });
  // The link's replies: vcu_pi_status (the rest the controllers read from the bus, as before)
  const auto link_frame = [&](const CanFrame& frame) {
    if (frame.id == vcu_pi_status_id() && frame.len == 8) {
      link_status_ns.store(monotonic_ns(), std::memory_order_release);
      take_status(frame);
    }
  };

  SocketCanSender sender(o.interface);
  // The CM5's SPI to the MCU (#582): the master's end, one exchange of fixed blocks at a time
  std::unique_ptr<ksu_daq::comms::OnboardLink> link;
  if (!o.link.empty()) {
    link = std::make_unique<ksu_daq::comms::OnboardLink>(o.link, ksu_daq::comms::OnboardLink::Transport::kSpi,
                                                         "link_cm5");
    if (!link->connect(std::chrono::seconds(10))) {
      return 1;
    }
    spdlog::info("the commands on the on-board link {} first; on {} {}", o.link, o.interface,
                 o.can_mirror == 0 ? std::string("not at all")
                                   : o.can_mirror == 1 ? std::string("each one too")
                                                       : "1 in " + std::to_string(o.can_mirror));
  }
  // With --clock: a member of the sim's clock. The control loop takes every tick (the reader drained
  // on it, at its time) and sends at its rate in the sim's time
  std::unique_ptr<ksu_autonomy::Session> session;
  std::unique_ptr<ksu_autonomy::lockstep::Member> member;
  // --yaw-request: the stack's requests, drained by the control loop each period
  std::unique_ptr<ksu_autonomy::Subscriber> yaw_requests;
  if (!o.clock.empty() || o.yaw_request) {
    auto transport = o.transport;
    transport.lossless = !o.clock.empty();
    try {
      session = std::make_unique<ksu_autonomy::Session>(transport);
      if (o.yaw_request) {
        yaw_requests = std::make_unique<ksu_autonomy::Subscriber>(*session, std::vector<std::string>{kYawRequestTopic});
        spdlog::info("torque vectoring takes the stack's yaw rate request on {}", session->key(kYawRequestTopic));
      }
    } catch (const std::exception& e) {
      spdlog::critical("the stack's transport: {}", e.what());
      return 1;
    }
  }
  if (!o.clock.empty()) {
    try {
      member = std::make_unique<ksu_autonomy::lockstep::Member>(*session, o.clock);
    } catch (const std::exception& e) {
      spdlog::critical("--clock {}: {}", o.clock, e.what());
      return 1;
    }
    reader.open();
    member->join();
    spdlog::info("on the sim's clock under {}, as {}", session->prefix(), o.clock);
  }
  std::atomic<int> sched_error{-1};  // -1 until the loop has set itself up
  std::atomic<int64_t> max_late_ns{0};
  std::atomic<uint64_t> overruns{0};
  // What the controller did, for the summary: the control loop's own until it's joined
  struct Summary {
    uint64_t sent = 0;
    double peak_slip = 0, min_ceiling_nm = SlipController::kMaxCeilingNm;
    // Torque vectoring: steps it asked for control in, with a yaw rate target, and the largest yaw
    // rate error (rad/s) and QP iterations in them
    uint64_t engaged = 0, targeted = 0, not_optimal = 0;
    double peak_yaw_error = 0, sum_sq_yaw_error = 0;
    int most_iterations = 0;
    // --yaw-request: steps aiming for the stack's request, and requests not parsed
    uint64_t with_request = 0, yaw_request_unreadable = 0;
  } summary;
  YawRequestGate yaw_gate;  // the control loop's
  // ...its count of requests stamped ahead (clock skew), for the watcher's warning
  std::atomic<uint64_t> yaw_skewed{0};
  // ...and for the log while it is taking torque away
  std::atomic<uint64_t> reducing{0};
  std::atomic<uint8_t> reasons{0};  // why it isn't controlling, for the log (SlipController::Reason)
  std::atomic<float> last_ceiling_nm{0}, last_slip{0};
  // Torque vectoring, for the log: the latest step's
  std::atomic<float> last_yaw_rate{0}, last_yaw_ref{0}, last_yaw_moment{0};
  std::atomic<bool> last_has_steer{false};

  std::jthread control([&](std::stop_token stop) {
    if (o.rt_priority > 0) {
      sched_param param{};
      param.sched_priority = o.rt_priority;
      sched_error.store(pthread_setschedparam(pthread_self(), SCHED_FIFO, &param));
    } else {
      sched_error.store(0);
    }

    const int64_t period = 1'000'000'000 / o.rate_hz;
    uint8_t counter = 0;
    double ceiling_nm = o.ceiling_nm;
    std::array<double, 4> motor_nm{};  // torque vectoring: each hub motor's
    const auto send = [&](bool engage) {
      // Torque vectoring sends each motor's torque, the others the ceiling
      const auto data = hub ? pi_motor_torque_command(motor_nm, engage, counter)
                            : pi_torque_command(ceiling_nm, engage, counter);
      const uint32_t id = hub ? pi_motor_torque_command_id() : pi_torque_command_id();
      // The link first, the same frame on CAN (every can_mirror-th): the VCU takes one path at a time
      // (firmware/vcu command_links.hpp), so the two copies are one sequence
      const bool on_link = link && link->connected();
      if (link) {
        link->add(id, data.data(), uint8_t(data.size()));
      }
      const bool mirror = !link || (o.can_mirror > 0 && counter % o.can_mirror == 0);
      const bool on_can = mirror && sender.send(id, false, data.data(), data.size());
      // Only a frame that went out moves the counter on, so the VCU sees it step by 1
      if (on_can || on_link) {
        ++counter;
      }
    };
    bool engage = o.engage;

    int64_t next = monotonic_ns();
    // Lockstep: each tick acked once its step is done (the next wait), and the reader drained on
    // each; back when the sim's time reaches the next period. False once stopped
    std::optional<ksu_autonomy::lockstep::Tick> tick;
    bool first = true;
    const auto wait_for_tick = [&](std::stop_token& stop) {
      for (;;) {
        if (tick) {
          // The SPI's exchange for this tick (the master's block, with this period's command if it's
          // just been made), then the ack counting it
          ksu_autonomy::lockstep::FrameCounts sent{{o.interface, sender.sent()}};
          if (link) {
            link->send();
            sent[link->name()] = link->sent();
          }
          member->ack(*tick, tick->t_ns + 1'000'000, sent);
          tick.reset();
        }
        if (stop.stop_requested()) {
          return false;
        }
        tick = member->next(std::chrono::milliseconds(100));
        if (!tick) {
          continue;
        }
        g_sim_ns.store(int64_t(tick->t_ns));
        const auto it = tick->frames.find(o.interface);
        reader.drain(it == tick->frames.end() ? 0 : it->second);
        if (link) {
          const auto l = tick->frames.find(link->name());
          link->drain(l == tick->frames.end() ? 0 : l->second - link->sent(), link_frame);
        }
        if (first || int64_t(tick->t_ns) >= next) {
          next = (first ? int64_t(tick->t_ns) : next) + period;
          first = false;
          return true;
        }
      }
    };
    const auto wait_for_period = [&] {
      next += period;
      const timespec wake = to_timespec(next);
      clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &wake, nullptr);

      const int64_t late = monotonic_ns() - next;
      if (late > max_late_ns.load(std::memory_order_relaxed)) {
        max_late_ns.store(late, std::memory_order_relaxed);
      }
      if (late > period) {
        // Missed whole periods: start again from now rather than sending a burst
        overruns.fetch_add(1, std::memory_order_relaxed);
        next = monotonic_ns();
      }
    };

    while (!stop.stop_requested()) {
      if (member) {
        if (!wait_for_tick(stop)) {
          return;  // the sim's over: no hand-back on a clock that's gone
        }
      } else {
        wait_for_period();
      }
      if (slip) {
        const SlipController::Result r = slip->step(now_us());
        reasons.store(r.reasons, std::memory_order_relaxed);
        ceiling_nm = r.ceiling_nm;
        ++summary.sent;
        if (r.reducing) {
          reducing.fetch_add(1, std::memory_order_relaxed);
          last_ceiling_nm.store(float(r.ceiling_nm), std::memory_order_relaxed);
          last_slip.store(r.slip, std::memory_order_relaxed);
        }
        summary.peak_slip = std::max(summary.peak_slip, double(r.slip));
        summary.min_ceiling_nm = std::min(summary.min_ceiling_nm, r.ceiling_nm);
      }
      if (hub && yaw_requests) {
        // The stack's yaw rate requests since the last period, each checked (fresh, in order, in
        // range) before the controller takes it; it holds the last for 100 ms
        while (const auto envelope = yaw_requests->receive(std::chrono::milliseconds(0))) {
          ksu::autonomy::v1::YawRequest m;
          if (!m.ParseFromString(envelope->bytes)) {
            ++summary.yaw_request_unreadable;
            continue;
          }
          const YawRequestGate::Request request{m.header().seq(), m.header().stamp_ns(), m.active(), m.steer_rad(),
                                                m.yaw_rate_rad_s()};
          const uint64_t stamp_now = stamp_clock_ns();
          switch (yaw_gate.check(request, stamp_now)) {
            case YawRequestGate::Verdict::kAccepted: {
              // Held from its own stamp, not from when it was drained: the controller drops it 100 ms
              // after the stack made it (a stamp a little ahead counts from now)
              const uint64_t age_us = stamp_now > request.stamp_ns ? (stamp_now - request.stamp_ns) / 1'000 : 0;
              hub->set_yaw_request(request.steer_rad, request.yaw_rate, now_us() - uint32_t(age_us));
              break;
            }
            case YawRequestGate::Verdict::kCleared:
              hub->clear_yaw_request();
              break;
            default:
              break;  // the last taken stands until it's stale: then the controller's own target
          }
        }
        yaw_skewed.store(yaw_gate.clock_skew(), std::memory_order_relaxed);
      }
      if (hub) {
        // Blind (its inputs aren't all fresh), it doesn't ask for control: the VCU's own split
        const HubTorqueController::Result r = hub->step(now_us());
        reasons.store(r.reasons, std::memory_order_relaxed);
        motor_nm = r.motor_nm;
        engage = o.engage && r.engage;
        ++summary.sent;
        if (r.engage) {
          ++summary.engaged;
          summary.most_iterations = std::max(summary.most_iterations, r.qp_iterations);
          summary.not_optimal += !r.qp_optimal;
          summary.with_request += r.has_request;
          if (r.has_steer || r.has_request) {
            ++summary.targeted;
            const double yaw_error = r.yaw_ref - r.yaw_rate;
            summary.peak_yaw_error = std::max(summary.peak_yaw_error, std::abs(yaw_error));
            summary.sum_sq_yaw_error += yaw_error * yaw_error;
          }
        }
        last_yaw_rate.store(float(r.yaw_rate), std::memory_order_relaxed);
        last_yaw_ref.store(float(r.yaw_ref), std::memory_order_relaxed);
        last_yaw_moment.store(float(r.yaw_moment), std::memory_order_relaxed);
        last_has_steer.store(r.has_steer || r.has_request, std::memory_order_relaxed);
      }
      send(engage);
      if (link && !member) {
        link->send();  // the wall clock: an exchange each period
        link->poll(link_frame);
      }
    }
    // Hand control back by saying so for a moment (the VCU's status then says why it took
    // over), rather than by going silent
    for (unsigned i = 0; i < std::max(1u, o.rate_hz / 10); ++i) {
      wait_for_period();
      motor_nm = {};
      send(false);
      if (link) {
        link->send();
      }
    }
  });

  if (!member) {
    reader.start();
  }

  while (sched_error.load() < 0) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  if (sched_error.load() != 0) {
    spdlog::warn("can't run the control loop SCHED_FIFO {} ({}): running it as an ordinary thread", o.rt_priority,
                 std::strerror(sched_error.load()));
  } else if (o.rt_priority > 0) {
    spdlog::info("control loop SCHED_FIFO {}", o.rt_priority);
  }

  // Watch the VCU's side and the counts; nothing here can hold up the control loop
  std::optional<VcuPiStatus> shown;
  uint64_t frames_seen = 0, failed_seen = 0;
  bool sending = true;
  auto quiet_since = std::chrono::steady_clock::now();
  bool quiet_warned = false;
  auto next_stats = std::chrono::steady_clock::now() + o.stats_interval;
  auto next_reducing_log = std::chrono::steady_clock::now();
  uint64_t reducing_logged = 0;
  uint64_t skew_warned = 0;
  auto next_skew_warning = std::chrono::steady_clock::now();
  uint8_t reasons_logged = 0;
  int sig = 0;
  while ((sig = ksu_daq::core::wait_for_shutdown_signal(std::chrono::milliseconds(100))) == 0) {
    const auto now = std::chrono::steady_clock::now();

    const uint64_t frames = status_frames.load(std::memory_order_acquire);
    if (frames != frames_seen) {
      frames_seen = frames;
      quiet_since = now;
      quiet_warned = false;
      const uint64_t raw = status_raw.load(std::memory_order_acquire);
      VcuPiStatus status;
      if (unpack_vcu_pi_status(reinterpret_cast<const uint8_t*>(&raw), 8, status) &&
          (!shown || status.pi_in_control != shown->pi_in_control || status.reason != shown->reason)) {
        if (status.pi_in_control) {
          spdlog::info("VCU: the Pi is in control, ceiling {:.1f} Nm", status.ceiling_nm);
        } else {
          spdlog::info("VCU: local control ({}), {} frames rejected", vcu_pi_reason_name(status.reason),
                       status.rejected_frames);
        }
        shown = status;
      }
    } else if (!quiet_warned && now - quiet_since > std::chrono::seconds(1)) {
      spdlog::warn("{}: no vcu_pi_status for a second; is the VCU on this bus?", o.interface);
      quiet_warned = true;
      shown.reset();
    }

    if (sending && sender.failed() != failed_seen) {
      spdlog::warn("{}: can't send ({})", o.interface, std::strerror(sender.last_error()));
      sending = false;
    } else if (!sending && sender.last_error() == 0) {
      spdlog::info("{}: sending again, {} frames not sent", o.interface, sender.failed() - failed_seen);
      sending = true;
    }
    if (sending) {
      failed_seen = sender.failed();
    }

    // Why it isn't controlling, when that changes. A gear ratio fault stays until the inputs drop out and
    // return, or the process restarts: the VCU's TC keeps its own until it is chosen again
    if (slip) {
      const uint8_t now_reasons = reasons.load(std::memory_order_relaxed);
      if (now_reasons != reasons_logged) {
        if (now_reasons == 0) {
          spdlog::info("slip control: controlling");
        } else if (now_reasons & SlipController::kGearRatio) {
          spdlog::error(
            "slip control: the motor and wheel speeds disagree with the final drive; the ceiling stays at the "
            "maximum until its inputs drop out and return");
        } else {
          spdlog::info("slip control: not controlling (reasons {:#x}: 1 no VectorNav, 2 no motor speed, 4 no "
                       "vcu_pi_status)",
                       now_reasons);
        }
        reasons_logged = now_reasons;
      }
    }

    // Torque vectoring: whether it asks for control, when that changes
    if (hub) {
      const uint8_t now_reasons = reasons.load(std::memory_order_relaxed);
      if (now_reasons != reasons_logged) {
        if (now_reasons == 0) {
          spdlog::info("torque vectoring: controlling");
        } else {
          spdlog::info("torque vectoring: not asking for control (reasons {:#x}: 1 no wheel speeds, 2 no VectorNav, "
                       "4 no vcu_pi_status, 8 not a number)",
                       now_reasons);
        }
        reasons_logged = now_reasons;
      }
    }
    // ...and once a second while it is, where the yaw rate is against its target
    if (hub && now >= next_reducing_log) {
      next_reducing_log = now + std::chrono::seconds(1);
      if (reasons.load(std::memory_order_relaxed) == 0 && last_has_steer.load(std::memory_order_relaxed)) {
        spdlog::debug("torque vectoring: yaw rate {:.3f} rad/s, target {:.3f}, yaw moment {:.0f} N m",
                      last_yaw_rate.load(std::memory_order_relaxed), last_yaw_ref.load(std::memory_order_relaxed),
                      last_yaw_moment.load(std::memory_order_relaxed));
      }
    }

    // The stack's yaw requests stamped ahead of this clock: the two computers' clocks are apart
    // (PTP not synced), and torque vectoring is on its own target. At most every 5 s
    if (yaw_requests && now >= next_skew_warning) {
      const uint64_t skewed = yaw_skewed.load(std::memory_order_relaxed);
      if (skewed != skew_warned) {
        spdlog::warn("the stack's yaw rate requests: {} stamped more than 20 ms ahead of this clock (clock skew: is "
                     "PTP synced?); torque vectoring aims for its own target without them",
                     skewed - skew_warned);
        skew_warned = skewed;
        next_skew_warning = now + std::chrono::seconds(5);
      }
    }

    // While traction control takes torque away: once a second, what it did in it
    if (slip && now >= next_reducing_log) {
      next_reducing_log = now + std::chrono::seconds(1);
      const uint64_t n = reducing.load(std::memory_order_relaxed);
      if (n != reducing_logged) {
        spdlog::info("slip control: ceiling below the maximum for {} frames (now {:.1f} Nm, rear slip {:.3f})",
                     n - reducing_logged, last_ceiling_nm.load(std::memory_order_relaxed),
                     last_slip.load(std::memory_order_relaxed));
        reducing_logged = n;
      }
    }

    if (o.stats_interval.count() > 0 && now >= next_stats) {
      next_stats = now + o.stats_interval;
      spdlog::info("{}: {} sent, {} not sent, {} vcu_pi_status; loop up to {:.2f} ms late, {} overruns", o.interface,
                   sender.sent(), sender.failed(), frames, static_cast<double>(max_late_ns.exchange(0)) / 1e6,
                   overruns.load());
    }
  }

  spdlog::info("{}: stopping", strsignal(sig));
  control.request_stop();
  control.join();
  if (slip) {
    spdlog::info("slip control: ceiling below the maximum for {} of {} frames (lowest {:.1f} Nm), rear slip up to {:.3f}",
                 reducing.load(), summary.sent, summary.min_ceiling_nm, summary.peak_slip);
  }
  if (hub) {
    spdlog::info("torque vectoring: asked for control in {} of {} frames, {} with a yaw rate target (error up to "
                 "{:.3f} rad/s, rms {:.3f}); QP up to {} iterations, {} not converged",
                 summary.engaged, summary.sent, summary.targeted, summary.peak_yaw_error,
                 summary.targeted ? std::sqrt(summary.sum_sq_yaw_error / double(summary.targeted)) : 0.0,
                 summary.most_iterations,
                 summary.not_optimal);
  }
  if (yaw_requests) {
    spdlog::info("the stack's yaw rate request: {} taken, {} stale, {} clock skew, {} out of order, {} out of range, {} "
                 "unreadable; aimed for in {} frames",
                 yaw_gate.accepted(), yaw_gate.stale(), yaw_gate.clock_skew(), yaw_gate.out_of_order(),
                 yaw_gate.out_of_range(),
                 summary.yaw_request_unreadable, summary.with_request);
  }
  // The same, in a file: whatever runs this may cut the log off as it stops it (big-sim's pipe
  // through sed gets the same SIGTERM), and this is after the loop has exited on the signal,
  // not in the handler
  if (!o.summary_file.empty()) {
    std::ofstream file(o.summary_file, std::ios::trunc);
    const double rms = summary.targeted ? std::sqrt(summary.sum_sq_yaw_error / double(summary.targeted)) : 0;
    file << "controller=" << (o.slip ? "slip" : hub ? (o.controller == Controller::kQp ? "qp" : "yaw") : "fixed") << "\n"
         << "frames_sent=" << sender.sent() << "\n"
         << "rate_hz=" << o.rate_hz << "\n"
         << "steps=" << summary.sent << "\n"
         << "steps_with_authority=" << summary.engaged << "\n"
         << "steps_with_yaw_target=" << summary.targeted << "\n"
         << "yaw_error_rms_rad_s=" << rms << "\n"
         << "yaw_error_peak_rad_s=" << summary.peak_yaw_error << "\n"
         << "qp_most_iterations=" << summary.most_iterations << "\n"
         << "qp_not_converged=" << summary.not_optimal << "\n"
         << "slip_peak=" << summary.peak_slip << "\n"
         << "slip_reducing_steps=" << reducing.load() << "\n";
    if (yaw_requests) {
      file << "yaw_requests_taken=" << yaw_gate.accepted() << "\n"
           << "yaw_requests_stale=" << yaw_gate.stale() << "\n"
           << "yaw_requests_clock_skew=" << yaw_gate.clock_skew() << "\n"
           << "yaw_requests_out_of_order=" << yaw_gate.out_of_order() << "\n"
           << "yaw_requests_out_of_range=" << yaw_gate.out_of_range() << "\n"
           << "steps_with_yaw_request=" << summary.with_request << "\n";
    }
    if (!file) {
      spdlog::error("--summary {}: couldn't write it", o.summary_file);
    }
  }
  reader.stop();
  return 0;
}
