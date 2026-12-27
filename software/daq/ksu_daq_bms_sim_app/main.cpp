// ksu_daq_bms_sim: the accumulator and its BMS, simulated, for a virtual car. Every cell
// follows kmslap's pack model (ksu_daq_models' pack, from the vehicle's [pack.*]
// parameters), with optional cell-to-cell spread, and the BMS reports them over CAN as the
// car's would:
//   - the Orion summary every 8 ms: pack current and voltages (0x6B1), lowest and average
//     cell voltage and the temperatures (0x6B2), and SOC (0x6B3) every 100 ms;
//   - its charge limits (the charger message, 0x1806E5F4) every 800 ms;
//   - every cell voltage (0x6B5) and temperature (0x6B6), all groups every 200 ms.
// On every interface given: the next car's BMS sends on the DAQ bus as well as its own.
//
// The pack current is fixed (--current) or the inverter's DC bus current (--current-from),
// which the plant node sends on a virtual car.
//
// With --acu it also stands in for the ACU, for a VCU on the virtual car: the IMD and BMS
// relays closed (0x06A) and precharge (0x069), every 96 ms, from the shared ACU model (sim/devices).
// Always healthy and the tractive system always requested for now: no faults are injected.
#include "ksu_daq/comms/socket_can.hpp"
#include "ksu_daq/core/signals.hpp"
#include "ksu_daq/models/acu.hpp"
#include "ksu_daq/models/pack.hpp"
#include "ksu_daq/models/vehicle_params.hpp"

#include "ksu_can.hpp"  // the CAN codec (protocols/can)

#include <spdlog/fmt/ranges.h>
#include <spdlog/spdlog.h>

#include "ksu_autonomy/lockstep.hpp"

#include <getopt.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cmath>
#include <ctime>
#include <iostream>
#include <memory>
#include <numeric>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <vector>

#ifndef KSU_VEHICLE
#define KSU_VEHICLE "unknown"
#endif
#ifndef KSU_DAQ_PARAMS_DIR
#define KSU_DAQ_PARAMS_DIR "vehicle_params"
#endif

namespace {

using ksu_daq::comms::CanFrame;
using ksu_daq::comms::SocketCanReader;
using ksu_daq::comms::SocketCanSender;
using namespace ksu_daq::models;

constexpr int kVoltagesPerFrame = 3;
constexpr int kTempsPerFrame = 7;
constexpr int64_t kTickNs = 8'000'000;  // the Orion's summary period
constexpr int kCellFramesTicks = 25;    // 200 ms for every cell frame

struct Options {
  std::vector<std::string> interfaces;
  std::string params = std::string(KSU_DAQ_PARAMS_DIR) + "/" KSU_VEHICLE ".toml";
  double current_a = 0;
  std::string current_from;
  double soc = 0.9;
  double temp_c = 25;
  unsigned sensors = 0;  // 0: one per cell
  uint32_t seed = 1;
  // Cell-to-cell spread, standard deviations as fractions. UNVERIFIED defaults: capacity and
  // resistance from published studies of new cells (not our cells), cooling from the KS6e
  // pack's thermistors (~10% of the temperature rise; a different pack)
  double capacity_sd = 0.0075;
  double resistance_sd = 0.035;
  double cooling_sd = 0.10;
  double soc_sd = 0.002;
  bool acu = false;
  // With --clock NAME: a member of the sim's clock in lockstep (software/autonomy lockstep.hpp), on
  // the stack's transport
  std::string clock;
  ksu_autonomy::SessionOptions transport;
};

void usage(const char* program, std::ostream& out) {
  out << "Usage: " << program << " -c IF [-c IF...] [options]\n"
      << "\n"
      << "  -c, --can-interface NAME  send on this interface (repeatable: the accumulator and DAQ buses)\n"
      << "      --params FILE         vehicle parameters (default the " KSU_VEHICLE " build's)\n"
      << "      --current A           fixed pack current, + discharging (default 0)\n"
      << "      --current-from IF     the inverters' DC bus current on IF instead (Cascadia M166, or the DTIs' summed)\n"
      << "      --soc F               starting charge, 0-1 (default 0.9)\n"
      << "      --temp C              starting temperature (default 25)\n"
      << "      --sensors N           temperature sensors, spread over the cells (default one per cell)\n"
      << "      --seed N              for the cell spread (default 1)\n"
      << "      --capacity-sd F       cell capacity spread (default 0.0075; unverified)\n"
      << "      --resistance-sd F     cell resistance spread (default 0.035; unverified)\n"
      << "      --cooling-sd F        cell cooling spread (default 0.10; from another pack)\n"
      << "      --soc-sd F            starting charge spread (default 0.002)\n"
      << "      --no-spread           identical cells: the pack is exactly kmslap's lumped one\n"
      << "      --acu                 also be the ACU: relays closed, precharge, then online\n"
      << "      --clock NAME          step on the sim's clock in lockstep as member NAME, not the wall clock\n"
      << "                            (sim/AUTONOMY.md \"The clock\"); the clock's transport: --run NAME,\n"
      << "                            --connect LOC, --listen LOC, --no-scout\n"
      << "  -h, --help                show this help\n";
}

template <typename T>
bool parse(const char* text, T& out) {
  const std::string_view view(text);
  const auto [end, err] = std::from_chars(view.data(), view.data() + view.size(), out);
  return err == std::errc() && end == view.data() + view.size();
}

enum Long { Params = 1000, Current, CurrentFrom, Soc, Temp, Sensors, Seed, CapSd, ResSd, CoolSd, SocSd, NoSpread, Acu,
            ClockOpt, RunOpt, ConnectOpt, ListenOpt, NoScoutOpt };

std::optional<Options> parse_options(int argc, char** argv, int& exit_code) {
  static const option options[] = {
    {"can-interface", required_argument, nullptr, 'c'},
    {"params", required_argument, nullptr, Params},
    {"current", required_argument, nullptr, Current},
    {"current-from", required_argument, nullptr, CurrentFrom},
    {"soc", required_argument, nullptr, Soc},
    {"temp", required_argument, nullptr, Temp},
    {"sensors", required_argument, nullptr, Sensors},
    {"seed", required_argument, nullptr, Seed},
    {"capacity-sd", required_argument, nullptr, CapSd},
    {"resistance-sd", required_argument, nullptr, ResSd},
    {"cooling-sd", required_argument, nullptr, CoolSd},
    {"soc-sd", required_argument, nullptr, SocSd},
    {"no-spread", no_argument, nullptr, NoSpread},
    {"acu", no_argument, nullptr, Acu},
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
  while ((opt = getopt_long(argc, argv, "c:h", options, nullptr)) != -1) {
    bool ok = true;
    switch (opt) {
      case 'c':
        o.interfaces.emplace_back(optarg);
        break;
      case Params:
        o.params = optarg;
        break;
      case Current:
        ok = parse(optarg, o.current_a);
        break;
      case CurrentFrom:
        o.current_from = optarg;
        break;
      case Soc:
        ok = parse(optarg, o.soc) && o.soc >= 0 && o.soc <= 1;
        break;
      case Temp:
        ok = parse(optarg, o.temp_c);
        break;
      case Sensors:
        ok = parse(optarg, o.sensors);
        break;
      case Seed:
        ok = parse(optarg, o.seed);
        break;
      case CapSd:
        ok = parse(optarg, o.capacity_sd) && o.capacity_sd >= 0;
        break;
      case ResSd:
        ok = parse(optarg, o.resistance_sd) && o.resistance_sd >= 0;
        break;
      case CoolSd:
        ok = parse(optarg, o.cooling_sd) && o.cooling_sd >= 0;
        break;
      case SocSd:
        ok = parse(optarg, o.soc_sd) && o.soc_sd >= 0;
        break;
      case NoSpread:
        o.capacity_sd = o.resistance_sd = o.cooling_sd = o.soc_sd = 0;
        break;
      case Acu:
        o.acu = true;
        break;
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
    if (!ok) {
      return fail(std::string("bad value for ") + argv[optind - 1] + ": " + (optarg != nullptr ? optarg : ""));
    }
  }
  if (optind < argc) {
    return fail(std::string("unexpected argument '") + argv[optind] + "'");
  }
  if (o.interfaces.empty()) {
    return fail("say where to send: -c IF");
  }
  return o;
}

// One cell of the series string: kmslap's pack model divided by the series count, each cell
// with its own capacity, resistance and cooling. Identical cells add up to the lumped pack.
struct Cell {
  double soc = 0;
  double temp_c = 0;
  double capacity = 1;    // factors on the nominal cell
  double resistance = 1;
  double cooling = 1;
};

class Pack {
 public:
  Pack(PackParams p, const Options& o) : p_(std::move(p)) {
    std::mt19937 rng(o.seed);
    std::normal_distribution<double> n(0, 1);
    cells_.resize(static_cast<size_t>(p_.series));
    for (auto& c : cells_) {
      c.soc = std::clamp(o.soc + o.soc_sd * n(rng), 0.0, 1.0);
      c.temp_c = o.temp_c;
      c.capacity = std::max(0.5, 1 + o.capacity_sd * n(rng));
      c.resistance = std::max(0.5, 1 + o.resistance_sd * n(rng));
      c.cooling = std::max(0.3, 1 + o.cooling_sd * n(rng));
    }
  }

  const std::vector<Cell>& cells() const { return cells_; }
  const PackParams& params() const { return p_; }
  double current() const { return current_; }

  // A cell's open-circuit voltage: kmslap's pack OCV over the series count
  double ocv(const Cell& c) const { return pack_ocv(p_, c.soc) / p_.series; }
  double resistance(const Cell& c) const { return pack_resistance(p_, c.temp_c) / p_.series * c.resistance; }
  double voltage(const Cell& c) const { return ocv(c) - current_ * resistance(c); }

  void step(double current_a, double dt) {
    current_ = current_a;
    const double mass = p_.thermal_mass / p_.series;
    const double h_a = p_.h_a / p_.series;
    for (auto& c : cells_) {
      const double charge = current_a < 0 ? current_a * p_.coulombic_eff : current_a;
      const double heat = current_a * current_a * resistance(c) - h_a * c.cooling * (c.temp_c - p_.ambient_c);
      c.soc -= charge * dt / (p_.capacity_ah * c.capacity * 3600);
      c.temp_c += dt * heat / mass;
    }
  }

  double soc() const {
    return std::accumulate(cells_.begin(), cells_.end(), 0.0, [](double s, const Cell& c) { return s + c.soc; }) /
           static_cast<double>(cells_.size());
  }

  // The charge current the BMS allows (its CCL, #557): the cells' continuous charge rating, and
  // no more than takes the highest cell to its maximum voltage under that current, as an Orion
  // limits on its highest cell. In series every cell carries the pack's current, so the cell
  // with the least room (its OCV nearest v_cell_max, over its own resistance) sets it; identical
  // cells give kmslap's lumped limit
  double charge_limit() const {
    double limit = p_.charge_continuous_a * p_.parallel;
    for (const auto& c : cells_) {
      limit = std::min(limit, (p_.v_cell_max - ocv(c)) / resistance(c));
    }
    return std::max(limit, 0.0);
  }

 private:
  PackParams p_;
  std::vector<Cell> cells_;
  double current_ = 0;
};

class Bus {
 public:
  explicit Bus(const std::vector<std::string>& interfaces) {
    for (const auto& i : interfaces) {
      senders_.push_back(std::make_unique<SocketCanSender>(i));
    }
  }
  // A message of the CAN codec (ksu_can.hpp), on every interface
  template <class M>
  void send(const M& m) {
    uint8_t data[8];
    const uint8_t len = m.encode(data);
    for (auto& s : senders_) {
      s->send(M::kId, M::kExtended, data, len);
    }
  }
  uint64_t failed() const {
    uint64_t n = 0;
    for (const auto& s : senders_) {
      n += s->failed();
    }
    return n;
  }
  // Every frame sent so far, by interface: for the sim's clock
  ksu_autonomy::lockstep::FrameCounts sent() const {
    ksu_autonomy::lockstep::FrameCounts n;
    for (const auto& s : senders_) {
      n[s->interface()] += s->sent();
    }
    return n;
  }

 private:
  std::vector<std::unique_ptr<SocketCanSender>> senders_;
};

// The codec saturates to each field's bits; these keep values in the signals' own ranges, and
// clear of the top raw value where that means "none" (the cell frames)
double clamp(double value, double lo, double hi) { return std::clamp(value, lo, hi); }
// Encodes as a field's top raw value (0xFFFF, 0xFF): the cell frames' "no cell", "no sensor"
constexpr double kNone = HUGE_VAL;

void send_summary(Bus& bus, const Pack& pack, bool with_soc) {
  const auto& cells = pack.cells();
  double inst = 0, open = 0, low_v = 1e9, high_t = -1e9, low_t = 1e9, sum_t = 0;
  for (const auto& c : cells) {
    const double v = pack.voltage(c);
    inst += v;
    open += pack.ocv(c);
    low_v = std::min(low_v, v);
    high_t = std::max(high_t, c.temp_c);
    low_t = std::min(low_t, c.temp_c);
    sum_t += c.temp_c;
  }
  const double n = static_cast<double>(cells.size());

  ksu::can::MSGID_0X6B1 b1;
  b1.Pack_Current = pack.current();
  b1.Pack_Inst_Voltage = inst;
  b1.Pack_Open_Voltage = open;
  b1.Pack_Summed_Voltage = inst;
  bus.send(b1);

  // The Orion's temperatures are whole degrees from 0
  const auto degrees = [](double c) { return static_cast<uint8_t>(clamp(std::round(c), 0, 255)); };
  ksu::can::MSGID_0X6B2 b2;
  b2.High_Temperature = degrees(high_t);
  b2.Low_Temperature = degrees(low_t);
  b2.Average_Temperature = degrees(sum_t / n);
  b2.Low_Cell_Voltage = low_v;
  b2.Avg_Cell_Voltage = inst / n;
  bus.send(b2);

  if (with_soc) {
    ksu::can::MSGID_0X6B3 b3;
    b3.Pack_SOC = clamp(100 * pack.soc(), 0, 100);
    bus.send(b3);
  }
}

// The ACU's two frames from the shared model (sim/devices Acu): the shutdown relays and the IMD,
// and the precharge sequence
void send_acu(Bus& bus, const ksu_daq::models::AcuOutputs& acu) {
  ksu::can::acu_shutdown_status s;
  s.acu_imd_relay_state = acu.imd_relay_closed;
  s.acu_bms_relay_state = acu.bms_relay_closed;
  s.acu_imd_gpio_state = acu.imd_gpio_ok;
  s.acu_bms_gpio_state = acu.bms_gpio_ok;
  s.acu_imd_pwm_frequency = acu.imd_pwm_hz;
  s.acu_imd_pwm_duty = acu.imd_pwm_duty;
  bus.send(s);
  ksu::can::precharge_status p;
  p.precharge_state = static_cast<uint8_t>(acu.precharge_state);
  p.precharge_errorCode = static_cast<uint8_t>(acu.error);
  bus.send(p);
}

// The accumulator's voltage at its terminals
double pack_terminal_volts(const Pack& pack) {
  double v = 0;
  for (const auto& c : pack.cells()) {
    v += pack.voltage(c);
  }
  return v;
}

void send_charge_limit(Bus& bus, const Pack& pack) {
  ksu::can::MSGID_0X1806E5F4 m;
  m.Pack_CCL = pack.charge_limit();
  m.Maximum_Pack_Voltage = pack.params().series * pack.params().v_cell_max;
  bus.send(m);
}

void send_cell_voltages(Bus& bus, const Pack& pack, int group) {
  const auto& cells = pack.cells();
  const auto volts = [&](int slot) {
    const size_t i = static_cast<size_t>(group * kVoltagesPerFrame + slot);
    return i < cells.size() ? clamp(pack.voltage(cells[i]), 0, 6.5534) : kNone;
  };
  ksu::can::bms_cell_voltages m;
  m.bms_cell_voltages_group = static_cast<uint8_t>(group);
  m.bms_cell_voltage_a = volts(0);
  m.bms_cell_voltage_b = volts(1);
  m.bms_cell_voltage_c = volts(2);
  bus.send(m);
}

void send_cell_temps(Bus& bus, const Pack& pack, unsigned sensors, int group) {
  const auto& cells = pack.cells();
  const auto temp = [&](int slot) {
    const unsigned s = static_cast<unsigned>(group * kTempsPerFrame + slot);
    if (s >= sensors) {
      return kNone;
    }
    // Sensors spread evenly over the string
    const auto& c = cells[s * cells.size() / sensors];
    return clamp(c.temp_c, -40, 87.0);
  };
  ksu::can::bms_cell_temps m;
  m.bms_cell_temps_group = static_cast<uint8_t>(group);
  m.bms_cell_temp_a = temp(0);
  m.bms_cell_temp_b = temp(1);
  m.bms_cell_temp_c = temp(2);
  m.bms_cell_temp_d = temp(3);
  m.bms_cell_temp_e = temp(4);
  m.bms_cell_temp_f = temp(5);
  m.bms_cell_temp_g = temp(6);
  bus.send(m);
}

int64_t monotonic_ns() {
  timespec ts{};
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return int64_t{ts.tv_sec} * 1'000'000'000 + ts.tv_nsec;
}

}  // namespace

int main(int argc, char** argv) {
  ksu_daq::core::block_shutdown_signals();

  int exit_code = 0;
  const auto options = parse_options(argc, argv, exit_code);
  if (!options) {
    return exit_code;
  }
  const Options o = *options;

  std::string error;
  const auto params = VehicleParams::load(o.params, error);
  if (!params) {
    spdlog::critical("{}", error);
    return 1;
  }
  auto pack_params = PackParams::from(*params, error);
  if (!pack_params) {
    spdlog::critical("{}: {}", o.params, error);
    return 1;
  }
  Pack pack(std::move(*pack_params), o);
  const auto& p = pack.params();
  const unsigned sensors = o.sensors > 0 ? o.sensors : static_cast<unsigned>(p.series);
  const int voltage_groups = static_cast<int>((pack.cells().size() + kVoltagesPerFrame - 1) / kVoltagesPerFrame);
  const int temp_groups = static_cast<int>((sensors + kTempsPerFrame - 1) / kTempsPerFrame);
  // The groups the spec's cell frames allow (their multiplexers' ranges)
  const auto max_group = [](const ksu::can::SignalDef& group) { return static_cast<int>(group.maximum); };
  if (voltage_groups - 1 > max_group(ksu::can::bms_cell_voltages::kSignals[ksu::can::signal_index<
                                         ksu::can::bms_cell_voltages>("bms_cell_voltages_group")]) ||
      temp_groups - 1 > max_group(ksu::can::bms_cell_temps::kSignals[ksu::can::signal_index<
                                      ksu::can::bms_cell_temps>("bms_cell_temps_group")])) {
    spdlog::critical("{} cells and {} sensors don't fit the DBC's cell frames", pack.cells().size(), sensors);
    return 2;
  }
  spdlog::info("ksu_daq_bms_sim: {} ({}), {}s{}p, {} temperature sensors, SOC {:.3f}, {} C, on {}", params->vehicle(),
               params->generated_by(), p.series, p.parallel, sensors, pack.soc(), o.temp_c, fmt::join(o.interfaces, ", "));

  // The pack current: fixed, or the inverter's DC bus current as it reports it
  std::atomic<double> inverter_current{0};
  std::atomic<bool> heard_inverter{false};
  std::array<std::atomic<double>, 4> hub_current{};  // the hub cars' DTIs, each
  std::unique_ptr<SocketCanReader> reader;
  if (!o.current_from.empty()) {
#ifdef KSU_CAN_HAS_M166_Current_Info
    reader = std::make_unique<SocketCanReader>(o.current_from, [&](const CanFrame& f) {
      ksu::can::M166_Current_Info m;
      if (!f.extended && f.id == m.kId && m.decode(f.data.data(), f.len)) {
        inverter_current.store(m.INV_DC_Bus_Current);
        heard_inverter.store(true);
      }
    });
    if (o.clock.empty()) {
      reader->start();
    } else {
      reader->open();
    }
    spdlog::info("pack current: the inverter's DC bus current on {}", o.current_from);
#elif defined(KSU_CAN_HAS_inv_fl_ac_dc_current)
    // The hub cars: the four DTI HV500s' DC currents, summed (each the latest it sent)
    reader = std::make_unique<SocketCanReader>(o.current_from, [&](const CanFrame& f) {
      if (!f.extended) {
        return;
      }
#define KSU_DTI_DC(w, pos)                                                                    \
  if (ksu::can::inv_##pos##_ac_dc_current m; f.id == m.kId && m.decode(f.data.data(), f.len)) { \
    hub_current[w].store(m.Actual_DCCurrent);                                                 \
    inverter_current.store(hub_current[0].load() + hub_current[1].load() + hub_current[2].load() + \
                           hub_current[3].load());                                            \
    heard_inverter.store(true);                                                               \
  }
      KSU_DTI_DC(0, fl)
      KSU_DTI_DC(1, fr)
      KSU_DTI_DC(2, rl)
      KSU_DTI_DC(3, rr)
#undef KSU_DTI_DC
    });
    if (o.clock.empty()) {
      reader->start();
    } else {
      reader->open();
    }
    spdlog::info("pack current: the four DTI HV500s' DC currents on {}, summed", o.current_from);
#else
    spdlog::critical("--current-from requires the Cascadia's M166 or the DTIs' DC currents, which {} doesn't have yet", KSU_VEHICLE);
    return 2;
#endif
  } else {
    spdlog::info("pack current: {} A", o.current_a);
  }

  Bus bus(o.interfaces);
  // With --clock: a member of the sim's clock, stepping every kTickNs of its time
  std::unique_ptr<ksu_autonomy::Session> session;
  std::unique_ptr<ksu_autonomy::lockstep::Member> member;
  if (!o.clock.empty()) {
    auto transport = o.transport;
    transport.lossless = true;
    try {
      session = std::make_unique<ksu_autonomy::Session>(transport);
      member = std::make_unique<ksu_autonomy::lockstep::Member>(*session, o.clock);
    } catch (const std::exception& e) {
      spdlog::critical("--clock {}: {}", o.clock, e.what());
      return 1;
    }
    member->join();
    spdlog::info("on the sim's clock under {}, as {}", session->prefix(), o.clock);
  }
  std::optional<ksu_autonomy::lockstep::Tick> clock_tick;
  int64_t next = monotonic_ns();
  uint64_t tick = 0;
  int voltage_group = 0, temp_group = 0;
  ksu_daq::models::Acu acu;
  int sig = 0;
  while ((sig = ksu_daq::core::wait_for_shutdown_signal(std::chrono::milliseconds(0))) == 0) {
    if (member) {
      // The clock's next tick for it, and every frame on the inverter bus sent before it
      clock_tick = member->next(std::chrono::milliseconds(100));
      if (!clock_tick) {
        continue;
      }
      if (reader) {
        const auto it = clock_tick->frames.find(o.current_from);
        reader->drain(it == clock_tick->frames.end() ? 0 : it->second);
      }
    } else {
      next += kTickNs;
      const timespec wake{static_cast<time_t>(next / 1'000'000'000), static_cast<long>(next % 1'000'000'000)};
      clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &wake, nullptr);
    }

    pack.step(o.current_from.empty() ? o.current_a : inverter_current.load(), kTickNs / 1e9);
    send_summary(bus, pack, tick % 12 == 0);
    if (tick % 100 == 0) {
      send_charge_limit(bus, pack);
    }
    if (o.acu) {
      // Nothing is wrong and the tractive system is always requested, so the ACU precharges at
      // start and then stays online; its model does the sequence
      ksu_daq::models::AcuInputs in;
      in.ts_request = true;
      in.pack_v = pack_terminal_volts(pack);
      acu.step(kTickNs / 1e9, in);
      if (tick % 12 == 0) {
        send_acu(bus, acu.out());
      }
    }
    // Every cell frame once per kCellFramesTicks ticks, a few each tick
    const int frames = voltage_groups + temp_groups;
    const int start = static_cast<int>(tick % kCellFramesTicks) * frames / kCellFramesTicks;
    const int end = static_cast<int>(tick % kCellFramesTicks + 1) * frames / kCellFramesTicks;
    for (int i = start; i < end; ++i) {
      if (i < voltage_groups) {
        send_cell_voltages(bus, pack, voltage_group++ % voltage_groups);
      } else {
        send_cell_temps(bus, pack, sensors, temp_group++ % temp_groups);
      }
    }
    if (tick % 1250 == 0) {  // 10 s
      spdlog::info("{:.1f} A, SOC {:.4f}, {:.1f}-{:.1f} C{}{}", pack.current(), pack.soc(),
                   std::min_element(pack.cells().begin(), pack.cells().end(),
                                    [](const Cell& a, const Cell& b) { return a.temp_c < b.temp_c; })->temp_c,
                   std::max_element(pack.cells().begin(), pack.cells().end(),
                                    [](const Cell& a, const Cell& b) { return a.temp_c < b.temp_c; })->temp_c,
                   !o.current_from.empty() && !heard_inverter.load() ? "; no inverter current heard yet" : "",
                   bus.failed() > 0 ? fmt::format("; {} frames not sent", bus.failed()) : "");
    }
    ++tick;
    if (member) {
      member->ack(*clock_tick, clock_tick->t_ns + uint64_t(kTickNs), bus.sent());
    }
  }

  spdlog::info("{}: stopping", strsignal(sig));
  if (reader) {
    reader->stop();
  }
  return 0;
}
