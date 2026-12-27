#pragma once

// The accumulator's state as the BMS reports it, for the plant: on a virtual car the BMS sim
// owns the pack (its voltage under load, charge and temperature) and the plant reads it over
// CAN as the car's inverter would see it. Until the BMS has been heard, the plant keeps its own
// pack model; once it has, apply() overwrites the plant's pack states with the BMS's, so there is
// one pack, not two.

#include <atomic>
#include <vector>

namespace ksu_daq::sim {

class PackFeed {
 public:
  // From the CAN reader's thread: the Orion's pack voltage (V), charge (0-1), temperature (C)
  void on_voltage(double volts) { store(voltage_, heard_voltage_, volts); }
  void on_soc(double fraction) { store(soc_, heard_soc_, fraction); }
  void on_temp(double celsius) { store(temp_, heard_temp_, celsius); }

  // The plant's thread: set each of the plant's states (indexes into x) the BMS has reported.
  // True if it has reported the voltage, the one the plant's bus current depends on
  bool apply(std::vector<double>& x, int bus_v, int soc, int pack_temp) const {
    if (heard_soc_.load()) {
      x[static_cast<size_t>(soc)] = soc_.load();
    }
    if (heard_temp_.load()) {
      x[static_cast<size_t>(pack_temp)] = temp_.load();
    }
    if (heard_voltage_.load()) {
      x[static_cast<size_t>(bus_v)] = voltage_.load();
      return true;
    }
    return false;
  }

  bool heard() const { return heard_voltage_.load(); }

 private:
  static void store(std::atomic<double>& value, std::atomic<bool>& heard, double v) {
    value.store(v);
    heard.store(true);
  }
  std::atomic<double> voltage_{0}, soc_{0}, temp_{0};
  std::atomic<bool> heard_voltage_{false}, heard_soc_{false}, heard_temp_{false};
};

}  // namespace ksu_daq::sim
