// The DTI HV500's frames (dti_hv500.cpp packs them by hand) against the
// 4wd_dti codec (protocols/can, from DTI's DBC), for every node: the DBC
// stays what defines them.
#include <sim_test_main.hpp>

#include <can_tools.hpp>
#include <cmath>
#include <dti_hv500.hpp>
#include <ksu_can.hpp>
#include <motors.hpp>
#include <sim.hpp>
#include <sim_car.hpp>
#include <vehicle.hpp>

namespace {

struct Bench {
  canMan inv{TEENSY_CAN2, INVERTER_CAN_BAUD_RATE};
  canMan daq{TEENSY_CAN3, DAQ_CAN_BAUD_RATE};
};

template <class M> M last() {
  M m;
  REQUIRE(sim::last_sent(sim::bus(TEENSY_CAN2), &m));
  return m;
}

// One node: its commands decoded with the codec's messages for its position,
// and feedback the codec encodes, decoded by the class
template <class SetAc, class SetEnable, class SetMaxAc, class Erpm, class AcDc>
void check_node(uint8_t node) {
  sim::reset();
  Bench b;
  DtiHv500 dti{node, motors::DTI_FMOT, vehicle::HUB_RATIO, &b.inv, &b.daq};
  dti.begin();
  CHECK(dti.id(DtiHv500::SET_AC_CURRENT) == SetAc::kId);
  CHECK(dti.id(DtiHv500::SET_DRIVE_ENABLE) == SetEnable::kId);
  CHECK(dti.id(DtiHv500::SET_MAX_AC_CURRENT) == SetMaxAc::kId);

  CHECK(last<SetMaxAc>().CMD_MaxAcCurrent ==
        doctest::Approx(dti.current_for_torque(motors::DTI_FMOT.peak_torque_nm))
            .epsilon(0.002));

  dti.set_power_limit_kw(80);
  dti.set_torque_limit(motors::DTI_FMOT.peak_torque_nm);
  dti.set_inverter_enable(true);
  dti.command_torque(12.5);
  const can_message *frame = sim::bus(TEENSY_CAN2).last_sent(SetAc::kId);
  REQUIRE(frame != nullptr);
  CHECK(frame->is_extended);
  CHECK(last<SetAc>().CMD_TargetAcCurrent ==
        doctest::Approx(dti.current_for_torque(12.5)).epsilon(0.002));
  CHECK(last<SetEnable>().CMD_DriveEnable == 1);

  Erpm e;
  e.Actual_ERPM = 4 * 9000; // 9000 rpm at 4 pole pairs
  e.Actual_InputVoltage = 550;
  dti.on_frame(to_frame(e));
  CHECK(dti.get_motor_rpm() == 9000);
  CHECK(dti.get_bus_voltage() == doctest::Approx(550));
  AcDc c;
  c.Actual_ACCurrent = 40.0;
  c.Actual_DCCurrent = -7.5;
  dti.on_frame(to_frame(c));
  CHECK(dti.get_bus_current() == doctest::Approx(-7.5));
  CHECK(dti.get_motor_torque() ==
        doctest::Approx(40.0 / dti.current_for_torque(1.0)));
}

} // namespace

TEST_CASE("these suites are built for 4wd_dti (or the next-gen ng_4wd_dti: its drivetrain)") {
  const std::string name = vehicle::THIS.name;
  CHECK((name == "4wd_dti" || name == "ng_4wd_dti"));
}

#define NODE(n, pos)                                                           \
  check_node<ksu::can::inv_##pos##_setaccurrent,                               \
             ksu::can::inv_##pos##_setdriveenable,                             \
             ksu::can::inv_##pos##_setmaxaccurrent,                            \
             ksu::can::inv_##pos##_erpm_duty_voltage,                          \
             ksu::can::inv_##pos##_ac_dc_current>(n)

TEST_CASE("every node's frames match the DBC (x4 nodes)") {
  NODE(1, fl);
  NODE(2, fr);
  NODE(3, rl);
  NODE(4, rr);
}
