#include <Arduino.h>
#include <SPI.h>

#include <can_tools.hpp>
#include <ksu_can.hpp>
#include <ota.hpp>

#include "accumulator.hpp"
#include "ads1018.hpp"
#include "cascadia_pm100.hpp"
#include "dti_hv500.hpp"
#include "hal.hpp"
#include "ota_teensy.hpp"
#include "parameters.hpp"
#include "pedal_handeler.hpp"
#include "vcu.hpp"
#include "vehicle.hpp"

namespace {

// CAN controllers: hardware init is deferred until setup() via auto_init=false
canMan acc_can(TEENSY_CAN1, ACCUMULATOR_CAN_BAUD_RATE, false);
canMan inv_can(TEENSY_CAN2, INVERTER_CAN_BAUD_RATE, false);
canMan daq_can(TEENSY_CAN3, DAQ_CAN_BAUD_RATE, false);

// The ADS1018: both APPS, the BSE and the steering angle (ads1018.hpp)
uint16_t ads1018_frame(uint16_t config) {
  // Mode 1, and at most 4 MHz (datasheet). 1 MHz: a frame is ~16 us
  SPI.beginTransaction(SPISettings(1000000, MSBFIRST, SPI_MODE1));
  digitalWrite(ADC_CS, LOW);
  uint16_t data = SPI.transfer16(config);
  digitalWrite(ADC_CS, HIGH);
  SPI.endTransaction();
  return data;
}
const uint8_t ADS_CHANNELS[] = {ADC_ACCEL_1_CHANNEL, ADC_ACCEL_2_CHANNEL,
                                ADC_BSE_CHANNEL, ADC_STEERING_CHANNEL};
const uint8_t SPARE_PINS[] = SPARE_ANALOG_INPUTS;
static_assert(sizeof SPARE_PINS == 6, "vcu_board_readings_two has six");
Periodic board_inputs_timer(1000);

// Timed on the cycle counter, 600 a microsecond (ads1018.hpp)
Ads1018 ads(ads1018_frame, ADS_CHANNELS, sizeof ADS_CHANNELS, F_CPU / 1000000);

Pedals pedals(MIN_BRAKE_PEDAL, START_BRAKE_PEDAL, END_BRAKE_PEDAL,
              MAX_BRAKE_PEDAL, MIN_APPS_PEDAL, START_ACCELERATOR_PEDAL_1,
              END_ACCELERATOR_PEDAL_1, MAX_ACCELERATOR_PEDAL_1,
              START_ACCELERATOR_PEDAL_2, END_ACCELERATOR_PEDAL_2,
              MAX_ACCELERATOR_PEDAL_2);

// The car's inverters (vehicle.hpp)
#if VEHICLE_HAS_CASCADIA
CascadiaPM100 inverter(SPIN_DIR, &inv_can, &daq_can, -0.69314718056);
Inverter *const inverters[] = {&inverter};
#elif VEHICLE_HAS_DTI
#define HUB(i)                                                                 \
  DtiHv500(vehicle::THIS.drives[i].node, *vehicle::THIS.drives[i].motor,       \
           vehicle::THIS.drives[i].gear_ratio, &inv_can, &daq_can)
DtiHv500 hubs[] = {HUB(0), HUB(1), HUB(2), HUB(3)};
#undef HUB
Inverter *const inverters[] = {&hubs[0], &hubs[1], &hubs[2], &hubs[3]};
#endif
static_assert(sizeof inverters / sizeof inverters[0] ==
                  vehicle::THIS.drive_count,
              "an inverter for each of the vehicle's drives");
Drivetrain drivetrain(inverters, vehicle::THIS.drives,
                      vehicle::THIS.drive_count);

Accumulator accumulator(&acc_can);

VCU vcu(&pedals, &drivetrain, &accumulator, &acc_can, &inv_can,
        &daq_can);

// Firmware update over the DAQ bus, see docs/ota.md
TeensyFlash ota_flash;
TeensyBoard ota_board(ota_flash, vcu);
ota::Service updater(ota_board, ota_board.staging(), &daq_can);

} // namespace

void setup() {
  Serial.begin(9600);
  hal::logln("Booting...");

  acc_can.begin();
  inv_can.begin();
  daq_can.begin();

  // The ADS1018, with a value on every channel before the first tick: ~1 ms
  pinMode(ADC_CS, OUTPUT);
  digitalWrite(ADC_CS, HIGH);
  SPI.begin();
  ads.start(ARM_DWT_CYCCNT);
  while (!ads.ready()) {
    ads.poll(ARM_DWT_CYCCNT);
  }

  vcu.attach_updater(&updater);
  vcu.begin();

  hal::logln("Booted");
}

void loop() {
  //
  //// ADC Stage
  // This is the only part of the loop that touches real hardware, everything
  // after it lives in VCU::tick so it can be run in the simulator
  ads.poll(ARM_DWT_CYCCNT);
  vcu.pedals->update_travel(ads.value(ADC_ACCEL_1_CHANNEL),
                            ads.value(ADC_ACCEL_2_CHANNEL),
                            ads.value(ADC_BSE_CHANNEL), millis());
  vcu.pedals->update_steering(ads.value(ADC_STEERING_CHANNEL));

  vcu.update_bspd(uint16_t(analogRead(BSPD_SENSE)),
                  uint16_t(analogRead(BSPD_BSE_SENSE)),
                  uint16_t(analogRead(BSPD_HALL_SENSE)));
  // Only reported, once a second, so read about as often
  if (board_inputs_timer.check(millis())) {
    uint16_t spare[sizeof SPARE_PINS];
    for (size_t i = 0; i < sizeof SPARE_PINS; i++)
      spare[i] = uint16_t(analogRead(SPARE_PINS[i]));
    vcu.update_board_inputs(uint16_t(analogRead(SDC_NO_SENSE)),
                            uint16_t(analogRead(SDC_COMMON_SENSE)), spare);
  }

  vcu.tick(millis());
}
