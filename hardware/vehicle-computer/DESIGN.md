# The vehicle computer board: high-level design

One board for the next car's computing: a safety MCU, a Raspberry Pi Compute Module 5 and an
NVIDIA Jetson Orin NX module, with the Ethernet switch, the camera deserializer, the CAN FD
transceivers, an IMU and the storage they need. It replaces the rev5 VCU (`hardware/vcu/`,
Teensy 4.1), the Pi 5 car computer and the Orin NX devkit (`software/os/readme.md`).

Status: high-level design (tq #456, stage 1). No part is chosen yet except the two module
connectors. The KiCad project next to this file has one sheet per block, with the sheet pins
below and nothing inside.

## Contents

- [Decided](#decided)
- [Requirements](#requirements)
- [Partitioning rules](#partitioning-rules)
- [Block diagram](#block-diagram)
- [Interfaces](#interfaces)
- [Power](#power)
- [Connectors](#connectors)
- [Bring-up and HIL tests](#bring-up-and-hil-tests)
- [Open questions](#open-questions)

## Decided

The user, 2026-12-25 (binding):

- **One board, three computers, by tier.**
  - **MCU** (tier 1, the safety authority, replacing the Teensy 4.1). The part isn't chosen;
    a trade study is running. Everything here says "the MCU" and names no family.
  - **Raspberry Pi CM5** (tiers 3 and 6): vehicle control including torque vectoring
    (`pi_motor_torque_command`, 0x011), the logger, the update manager.
  - **Jetson Orin NX** (tiers 4 and 5): the autonomy stack and perception.
- **Partitioned inside the board.** The MCU's domain has its own regulator from the LV input
  and boots first. Only the MCU drives safety outputs (shutdown circuit, EBS, inverter
  enable). The modules reach the MCU over CAN or SPI, as requests it checks. The MCU has a
  watchdog over each module and controls its power and reset. Tier-1 inputs (the pedals)
  wire to the MCU's ADC directly.
- **On the board:** an Ethernet switch with PTP (CM5, Orin, an OS1 LiDAR port, a debug port);
  a GMSL2 deserializer into the Orin's camera input (a ZED X class stereo camera); CAN FD
  transceivers for every bus; an IMU; NVMe for the Orin and storage for the logger; the
  VectorNav stays the primary INS, wired to the board over UART/SPI, its GNSS antenna
  outside.
- **Off the board, where physics puts them:** the BMS and ACU in the pack, the four DTI or AMK
  hub inverters at the motors, strain-gauge amplifiers at the sensors, the steering actuator
  driver, the dash, the remote-stop receiver, and the cameras and LiDAR where they see.

## Requirements

Each requirement cites where it comes from. "FSAE" is the Formula SAE Rules 2027 as
`firmware/vcu/docs/requirements.md` paraphrases them; "DV" is the FSAE Driverless Supplement
2026 as `sim/AUTONOMY.md` ("The rules") digests it. The rulebooks are the authority.

### Pedals and the brake (tier 1)

| ID | Requirement | Source |
|---|---|---|
| R-1 | Two APPS inputs, each with a pull-down so an open circuit reads 0 (out of range). | FSAE T.4.2.3, T.4.2.10; rev5 R46/R50 100K (`requirements.md`) |
| R-2 | APPS and BSE open, shorted to ground, shorted to the sensor supply and shorted to GLV all read out of range; an input survives a short to GLV indefinitely. | FSAE T.4.2.9-10, T.4.3.3-4; `firmware/vcu/renode/test_pedals_hil.py` faults |
| R-3 | APPS, BSE and steering angle wire to the MCU's ADC with no module in the path. | Decided (tier 1) |
| R-4 | ADC resolution at least rev5's: 12 bits over the APPS' 0-4.096 V (2 mV a count, the ADS1018's ±4.096 V range). | `firmware/vcu/docs/hardware.md`, `parameters.hpp` |
| R-5 | The pedal sensor supply is measured, and ratiometric to the ADC (a supply droop is not a pedal movement). | Design rule, from R-2's short-to-supply case |
| R-6 | Brake line pressure inputs: the DV start needs "brakes engaged" (the DSB holding pressure), EV.4.7.1 needs "the mechanical brakes engaged". | DV DT.3.1.3, `firmware/vcu/include/driverless.hpp` `Inputs::brakes_engaged`; FSAE EV.4.7.1 |

### Shutdown circuit, BSPD, activation

| ID | Requirement | Source |
|---|---|---|
| R-7 | The MCU reads the shutdown circuit at two points (rev5 `SDC_NO`, `SDC_COMMON`). | `hardware.md` (Teensy A0/A1), `vcu_board_readings_one` |
| R-8 | The BSPD is non-programmable hardware; the MCU only reads its state (fault, current OK, brake OK). | FSAE EV.8 ("Not the firmware's job" in `requirements.md`); rev5 `BSPD.SchDoc`, Teensy A2/A6/A7 |
| R-9 | The Ready to Drive sound: a driven buzzer, 1-3 s, 80 dBA (the buzzer's). | FSAE EV.10.7.2; rev5 `RTD_Buzz_EN` high side, J1.26 |
| R-10 | The Ready to Move light stays hard-wired: no output from this board drives it. | FSAE EV.6.2 (`requirements.md`) |
| R-11 | Two low-side outputs (cooling pumps or fans), as rev5. | `hardware.md` `LOWSide1/2` (J1.13, J1.25) |

### Driverless hardware (tier 1, the MCU's)

| ID | Requirement | Source |
|---|---|---|
| R-12 | Drive the Driverless System relay in the shutdown circuit: normally open, closed only in Driverless Mode once the brakes hold pressure. Opening it is how the MCU stops the car. | DV DT.4, DO.2.3; `firmware/vcu/docs/driverless.md`; `driverless.hpp` `Outputs::close_relay` |
| R-13 | Read the DSMS. With it off the Driverless System can't steer, brake or drive; sensors and computers may keep running. | DV DT.1.1.3; `Inputs::dsms_on` |
| R-14 | Read the remote stop: Go, and Stop having opened the circuit. | DV DT.3.3, DD.3.2.2; `Inputs::go`, `Inputs::remote_stop` |
| R-15 | Read the EBS (armed, activated) and support its startup check. The EBS brakes on a DSB fault or a loss of power, decelerating within 200 ms of the circuit opening. | DV DT.3.1.3, DT.3.2; `Inputs::ebs` |
| R-16 | Steering may actuate only when ready to drive: the MCU gates the steering actuator's enable. | DV DT.2.1.2; `vcu_dv_actuators` (0x0D0) |
| R-17 | ASSI lights (yellow, blue; steady and flashing) and the Emergency alert sound (1-5 Hz, 8-10 s). | DV DT.1.4, DT.1.4.2; `Outputs::light`, `Outputs::alert_sound` |
| R-18 | The mission is chosen on the car, never from an external device, and shown on the car. | DV DO.1.2.2, DO.1.4; `sim/AUTONOMY.md` "Driving the car" (the dash sends it) |
| R-19 | During a run only the remote stop may send to the car; telemetry off the car is one way. | DV DO.2.2 |

### Torque and the inverters

| ID | Requirement | Source |
|---|---|---|
| R-20 | Only the MCU commands the inverters; the modules' torque is a request the MCU bounds. Control may only lower the driver's torque. | FSAE EV.3.1.3; `firmware/vcu/docs/pi-supervisor.md` |
| R-21 | A hard-wired enable per inverter, driven only by the MCU; disabled whenever the MCU isn't in Ready to Drive. | Decided (inverter enable is a safety output); FSAE EV.10.6.1 |
| R-22 | The MCU needs ground speed for the regen floor (no regen at 0-5 km/h) and traction control, so it reads the INS itself, not through a module. | FSAE EV.3.3.3 (`requirements.md`); `docs/traction-control.md` (VectorNav 0x1F7) |
| R-23 | The MCU keeps the power limit on the inverters' DC V and I (80 kW). | FSAE EV.3.3.1; `requirements.md` |

### Buses, network, sensors

| ID | Requirement | Source |
|---|---|---|
| R-24 | Three CAN buses as today: ACC (500 kbit/s, the ACU, precharge, BMS, charger), INV (500 kbit/s, the inverters and the dash), DAQ (1 Mbit/s, the car computer, sensor nodes, OTA). The MCU is on all three and forwards between them. | `protocols/can/spec/cars.toml` |
| R-25 | Every transceiver is CAN FD capable: the next car's buses are FD, except classic-only vendor devices' (the Cascadia, the inverter bus). | `protocols/DESIGN.md` "Buses: classic CAN now, CAN FD on the next car" |
| R-26 | Module requests to the MCU keep today's frames: `pi_torque_command` 0x010, `pi_motor_torque_command` 0x011, `dv_drive_command` 0x012, each with a counter and CRC, checked by the MCU. | `pi-supervisor.md`, `driverless.md` |
| R-27 | Firmware updates for the MCU stay over CAN, signed (the update manager on the CM5 sends them). | `firmware/vcu/README.md` (OTA over CAN), `lib/ota` |
| R-28 | Ethernet with PTP between the CM5, the Orin, the LiDAR and a debug port; the car network's addressing as today (192.168.1.0/24). | Decided; `software/os/modules/car-computer.nix` |
| R-29 | The VectorNav over UART (115200 from the factory) or SPI; its time feeds the logger's clock. | `software/os/modules/vectornav.nix`; `car-computer.nix` `clockFromVectornav` |
| R-30 | A GMSL2 camera input for a ZED X class stereo camera, into the Orin's CSI. | Decided; `sim/AUTONOMY.md` "Sensors" |
| R-31 | An Ouster OS1 (64 or 128 channel) on Ethernet: power and a gigabit port. | `sim/AUTONOMY.md` "Sensors" |
| R-32 | A telemetry radio on USB serial (today an XBee, FTDI 0403:6015). | `car-computer.nix` udev rule |
| R-33 | Storage: NVMe for the Orin (its root today), storage for the logger's MCAP recordings, offloaded over Ethernet. | `software/os/readme.md` (`orin-nx` on NVMe); `data_offload_app.nix` |
| R-34 | An IMU on the board. | Decided |

### Everything else

| ID | Requirement | Source |
|---|---|---|
| R-35 | Runs from the car's LV (GLV) system and reports its own input voltage (`ERR_LOW_VOLTAGE`). | `firmware/vcu/include/vcu.hpp`; range: [Q1](#open-questions) |
| R-36 | Every computer can be flashed and debugged on the bench without taking the board out: MCU SWD, CM5 USB boot, Orin USB recovery, a console UART each. | Bring-up below |
| R-37 | Hardware-in-the-loop: the board's real connectors run against the big sim. | tq #458 |

## Partitioning rules

Each rule is a requirement with its test. "Safety outputs" are: the DV relay drive, the EBS
outputs, the four inverter enables, the steering enable (IF-28 to IF-35 below).

| ID | Rule | How it's tested |
|---|---|---|
| P-1 | The MCU domain's regulator takes the LV input upstream of every module domain's switch. Nothing in another domain can pull it down. | Bench: short each module domain's input to ground (current-limited supply); the MCU domain stays in regulation and the MCU keeps sending on all three buses. |
| P-2 | The MCU domain comes up first and on its own: no enable pin, no sequencer input from any other domain. | Bench: scope LV_IN, the MCU's 3.3 V and reset, and each domain's enable at power-on, 20 times; the MCU is out of reset before any other domain is enabled. |
| P-3 | Every module domain (network, CM5, Orin) is switched by the MCU, and off by default: its enable is pulled to off, and held off while the MCU is in reset. | Bench: hold the MCU in reset; no module domain powers up. Netlist check: each domain switch's enable has one driver, an MCU pin. |
| P-4 | Only MCU pins drive safety outputs. No net from a module, the switch or the deserializer reaches a safety output's driver. | Netlist check (scripted on the exported netlist): every safety output's driver input traces to an MCU-domain net only. |
| P-5 | Safety outputs are safe with the MCU unpowered, in reset or with its pins floating: DV relay open, EBS de-energised, inverters disabled, steering disabled. | Bench: for each state (MCU unpowered, in reset, mid-flash), measure every safety output. |
| P-6 | An independent watchdog (its own oscillator, not the MCU's) removes the safety outputs if the MCU stops kicking it. | Bench: halt the MCU in the debugger; every safety output goes safe within the watchdog's window. |
| P-7 | The modules reach the MCU only by request: CAN (today's frames, R-26) or SPI with the same checks (counter, CRC, timeout). No module pin is an MCU reset, boot or debug pin. | Netlist check: the MCU's reset, boot straps and SWD reach only the debug connector and the MCU domain. HIL: garbage and stale frames (as `renode/test_pi_supervisor_hil.py`). |
| P-8 | The MCU watches each module: a heartbeat, and the request stream's freshness. On loss it falls back to local control (as today), then resets the module, then power-cycles it. | HIL: kill the CM5's controller, hang the Orin (stop its heartbeat); the MCU falls back within 30 ms (`PI_COMMAND_TIMEOUT_MS`), resets, then power-cycles, and reports each step. |
| P-9 | Tier-1 inputs (APPS, BSE, steering angle, brake and EBS pressure, SDC sense, BSPD state, DSMS, remote stop) wire to the MCU only. The modules get them from the MCU's frames. | Netlist check: these nets reach the MCU's ADC/GPIO and nothing in another domain. |
| P-10 | A powered-off domain neither loads nor back-powers a powered one: signals between domains go through parts rated for it (Ioff, or isolation). | Bench: each domain off in turn, the others on; measure the off domain's rails (under 0.3 V) and check every crossing signal still works. |
| P-11 | A module's CAN transceiver is in the module's domain; unpowered, it leaves the bus recessive and unloaded. The MCU's three transceivers are in the MCU domain. | Bench: power off the CM5 and Orin domains with traffic on DAQ; no error frames, the MCU's DAQ traffic continues. |
| P-12 | A module's brownout or crash never resets the MCU, and vice versa only by the MCU's choice. | Bench: brown out each module domain (sag its rail); the MCU's reset line doesn't move. |

## Block diagram

```mermaid
flowchart LR
    LV["LV input<br/>(GLV)"] --> PROT["input protection<br/>reverse, surge, eFuse"]

    subgraph MCUD["MCU domain (always on, boots first)"]
        REGM["MCU regulator"] --> MCU["MCU<br/>tier 1: safety authority"]
        WDT["independent watchdog"]
        ANA["analog front ends<br/>APPS, BSE, steering,<br/>pressures, SDC, BSPD"]
        OUT["safety output drivers<br/>DV relay, EBS, INV_EN x4,<br/>STEER_EN"]
        AUX["other outputs<br/>RTD buzzer, ASSI, alert,<br/>low sides x2"]
        IMU["IMU"]
        CANM["CAN FD transceivers<br/>ACC, INV, DAQ"]
        BSPD["BSPD (hardware)<br/>see Q3"]
    end

    subgraph NETD["network domain (MCU-switched)"]
        SW["Ethernet switch<br/>PTP"]
    end

    subgraph CM5D["CM5 domain (MCU-switched)"]
        CM5["Raspberry Pi CM5<br/>tiers 3 and 6: control,<br/>logger, updates"]
        CANC["CAN FD controller (SPI)<br/>+ transceiver: DAQ"]
        NV1["logger storage<br/>NVMe, PCIe x1"]
    end

    subgraph ORIND["Orin domain (MCU-switched)"]
        ORIN["Jetson Orin NX<br/>tiers 4 and 5: autonomy,<br/>perception"]
        CANO["transceiver: DAQ<br/>(the Orin's CAN)"]
        NV2["NVMe, PCIe x4"]
        GMSL["GMSL2 deserializer<br/>+ PoC"]
    end

    PROT --> REGM
    PROT -->|"switch, EN from MCU"| SW
    PROT -->|"switch, EN from MCU"| CM5
    PROT -->|"switch, EN from MCU"| ORIN

    ANA --> MCU
    MCU --> OUT
    WDT -.->|"removes safety outputs"| OUT
    MCU --> AUX
    IMU -->|SPI| MCU
    MCU --- CANM

    MCU -.->|"power, reset, watchdog"| CM5
    MCU -.->|"power, reset, watchdog"| ORIN
    CM5 -->|"SPI requests (P-7)"| MCU
    CM5 --- CANC
    ORIN --- CANO
    CANM ===|"DAQ bus: 0x010, 0x011, 0x012"| CANC
    CANM === CANO

    CM5 --- NV1
    ORIN --- NV2
    GMSL -->|"CSI-2"| ORIN
    CM5 ---|RGMII/SGMII| SW
    ORIN ---|RGMII/SGMII| SW

    VN["VectorNav<br/>(off board)"] -->|UART 1| MCU
    VN -->|"UART 2, PPS"| CM5
    CAM["ZED X class camera"] -->|"GMSL2 coax"| GMSL
    LIDAR["Ouster OS1"] ---|1000BASE-T| SW
    DBG["debug port"] --- SW
    PEDALS["pedal box"] --> ANA
    OUT --> SDC["shutdown circuit,<br/>EBS, inverters,<br/>steering actuator"]
```

## Interfaces

Every signal that leaves the board. Direction is the board's. "Domain" is who owns it.
"Group" is the connector group ([Connectors](#connectors)). "Source" is where the repo shows
the signal; **new** means nothing in the repo has it yet (it comes from a requirement above).
The KiCad sheet pins carry these names.

### Power

| ID | Name | Type | Dir | Domain | Group | Source |
|---|---|---|---|---|---|---|
| IF-1 | `LV_IN` | power, GLV | in | power | PWR | R-35; `renode/board.py` (12 V) |
| IF-2 | `LV_GND` | power return | in | power | PWR | R-35 |

### Tier 1: analog (the MCU's ADC)

| ID | Name | Type | Dir | Domain | Group | Source |
|---|---|---|---|---|---|---|
| IF-3 | `APPS1` | analog 0-5 V, 100K pull-down | in | MCU | FRONT | `hardware.md` ADS1018 AIN1, J1.12 |
| IF-4 | `APPS2` | analog 0-5 V, 100K pull-down | in | MCU | FRONT | `hardware.md` AIN0, J1.11 |
| IF-5 | `BSE` | analog 0-5 V, 100K pull-down | in | MCU | FRONT | `hardware.md` AIN2, J1.21 |
| IF-6 | `STEER_ANGLE` | analog 0-5 V | in | MCU | FRONT | `hardware.md` AIN3, J1.20 |
| IF-7 | `SENS_5V_A` | 5 V sensor supply, current-limited | out | MCU | FRONT | rev5 sensor supply; R-5 (APPS1, BSE) |
| IF-8 | `SENS_5V_B` | 5 V sensor supply, current-limited | out | MCU | FRONT | R-5 (APPS2, steering): a short on one leaves the other's sensors (Q8) |
| IF-9 | `BRAKE_PRESS_F` | analog 0.5-4.5 V | in | MCU | FRONT | **new**: R-6 |
| IF-10 | `BRAKE_PRESS_R` | analog 0.5-4.5 V | in | MCU | REAR | **new**: R-6 |
| IF-11 | `EBS_PRESS_1` | analog 0.5-4.5 V | in | MCU | REAR | **new**: R-15 (Q9) |
| IF-12 | `EBS_PRESS_2` | analog 0.5-4.5 V | in | MCU | REAR | **new**: R-15 (Q9) |
| IF-13 | `SDC_SENSE_NO` | analog, GLV level | in | MCU | ACC | `hardware.md` J1.2, Teensy A0 |
| IF-14 | `SDC_SENSE_COMMON` | analog, GLV level | in | MCU | ACC | `hardware.md` J1.3, Teensy A1 |
| IF-15 | `BSPD_HALL` | analog, current sensor | in | BSPD | ACC | `hardware.md` J1.15 (to the BSPD only) |
| IF-16 | `BSPD_RESET` | digital, button | in | BSPD | COCKPIT | `hardware.md` J1.4 (resets the latch in hardware) |
| IF-17 | `AIN_SPARE_1` | analog 0-5 V | in | MCU | FRONT | `hardware.md` J1.9, Teensy A11 |
| IF-18 | `AIN_SPARE_2` | analog 0-5 V | in | MCU | FRONT | `hardware.md` J1.10, A10 |
| IF-19 | `AIN_SPARE_3` | analog 0-5 V | in | MCU | REAR | `hardware.md` J1.22, A14-A17 |
| IF-20 | `AIN_SPARE_4` | analog 0-5 V | in | MCU | REAR | `hardware.md` J1.23 |
| IF-21 | `AIN_SPARE_5` | analog 0-5 V | in | MCU | REAR | `hardware.md` J1.30 |
| IF-22 | `AIN_SPARE_6` | analog 0-5 V | in | MCU | REAR | `hardware.md` J1.31 |

The BSPD's three state senses (`FAULT_HIGH`, `Hall_OK_HIGH`, `BSE_OK_HIGH`, Teensy A2/A6/A7)
are internal if the BSPD stays on this board ([Q3](#open-questions)); otherwise they become
three inputs in the ACC group.

### Tier 1: digital inputs

| ID | Name | Type | Dir | Domain | Group | Source |
|---|---|---|---|---|---|---|
| IF-23 | `DSMS_SENSE` | digital, GLV level | in | MCU | COCKPIT | `driverless.hpp` `Inputs::dsms_on`; DV DT.1.1.3 |
| IF-24 | `RES_GO` | digital (or the receiver's CAN, Q6) | in | MCU | REAR | `Inputs::go`; DV DD.3.2.2 |
| IF-25 | `RES_STOP_SENSE` | digital, the RES relay's state | in | MCU | REAR | `Inputs::remote_stop`; DV DT.3.3 |
| IF-26 | `EBS_STATE` | digital, armed/activated (or from IF-11/12) | in | MCU | REAR | `Inputs::ebs`; DV DT.3.2 (Q9) |
| IF-27 | `TS_ACTIVE_SENSE` | digital, from the ACU (backs up its CAN) | in | MCU | ACC | `Inputs::ts_active`; FSAE EV.10.4.2 |

### Tier 1: safety outputs (MCU only, P-4, P-5)

| ID | Name | Type | Dir | Domain | Group | Source |
|---|---|---|---|---|---|---|
| IF-28 | `DV_RELAY_COIL` | high side, relay coil (relay off board, Q4) | out | MCU | REAR | `Outputs::close_relay`; DV DT.4, DO.2.3 |
| IF-29 | `EBS_VALVE_1` | high side, solenoid | out | MCU | REAR | **new**: the EBS startup check, R-15 (Q9) |
| IF-30 | `EBS_VALVE_2` | high side, solenoid | out | MCU | REAR | **new**: R-15 (Q9) |
| IF-31 | `INV_EN_FL` | digital enable | out | MCU | FRONT | R-21 (Q7) |
| IF-32 | `INV_EN_FR` | digital enable | out | MCU | FRONT | R-21 |
| IF-33 | `INV_EN_RL` | digital enable | out | MCU | REAR | R-21 |
| IF-34 | `INV_EN_RR` | digital enable | out | MCU | REAR | R-21 |
| IF-35 | `STEER_EN` | digital enable | out | MCU | FRONT | R-16; `vcu_dv_actuators` steering enable |

### MCU: other outputs

| ID | Name | Type | Dir | Domain | Group | Source |
|---|---|---|---|---|---|---|
| IF-36 | `RTD_BUZZER` | high side | out | MCU | COCKPIT | `hardware.md` J1.26 `RTDBuzz`, Teensy 9 |
| IF-37 | `ASSI_YELLOW` | high side, lamps | out | MCU | REAR | `Outputs::light`; DV DT.1.4 |
| IF-38 | `ASSI_BLUE` | high side, lamps | out | MCU | REAR | `Outputs::light`; DV DT.1.4 |
| IF-39 | `DV_ALERT_SOUND` | high side | out | MCU | COCKPIT | `Outputs::alert_sound`; DV DT.1.4.2 |
| IF-40 | `LOWSIDE_1` | low side, pump/fan | out | MCU | REAR | `hardware.md` J1.13 |
| IF-41 | `LOWSIDE_2` | low side, pump/fan | out | MCU | REAR | `hardware.md` J1.25 |

### CAN

| ID | Name | Type | Dir | Domain | Group | Source |
|---|---|---|---|---|---|---|
| IF-42 | `CAN_ACC_H/L` | CAN FD transceiver, classic 500k today | bidir | MCU | ACC | `cars.toml` `buses.ACC` |
| IF-43 | `CAN_INV_H/L` | CAN FD transceiver, classic 500k (vendor devices) | bidir | MCU | FRONT, REAR, COCKPIT (dash) | `cars.toml` `buses.INV` |
| IF-44 | `CAN_DAQ_H/L` | CAN FD, 1M today; FD on the next car | bidir | MCU, CM5, Orin | FRONT, REAR, DEBUG | `cars.toml` `buses.DAQ`; `protocols/DESIGN.md` |
| IF-45 | `CAN_SPARE_H/L` | CAN FD, a fourth bus, not populated | bidir | MCU | DEBUG | Q11 |

Each bus has a switchable 120 ohm terminator on the board: whether the board is a bus end is [Q2](#open-questions).

### Ethernet and time

| ID | Name | Type | Dir | Domain | Group | Source |
|---|---|---|---|---|---|---|
| IF-46 | `ETH_LIDAR` | 1000BASE-T, automotive connector | bidir | network | SENSORS | `sim/AUTONOMY.md` (OS1, Ethernet) |
| IF-47 | `LIDAR_PWR` | power out, eFuse | out | network | SENSORS | R-31 |
| IF-48 | `LIDAR_SYNC` | PPS out to the OS1's sync input | out | CM5 | SENSORS | R-28 (only if PTP isn't enough) |
| IF-49 | `ETH_DEBUG` | 1000BASE-T | bidir | network | DEBUG | `car-computer.nix` (SSH, Foxglove 8765, offload 3000) |

### Camera

| ID | Name | Type | Dir | Domain | Group | Source |
|---|---|---|---|---|---|---|
| IF-50 | `GMSL2_CAM0` | GMSL2 coax (FAKRA), power over coax | bidir | Orin | SENSORS | R-30 |
| IF-51 | `GMSL2_CAM1` | GMSL2 coax, spare | bidir | Orin | SENSORS | `sim/AUTONOMY.md` (teams fit up to three cameras) |

### INS

| ID | Name | Type | Dir | Domain | Group | Source |
|---|---|---|---|---|---|---|
| IF-52 | `VN_UART1` | UART, 3.3 V | bidir | MCU | SENSORS | R-22 (ground speed for regen and TC) |
| IF-53 | `VN_UART2` | UART, 3.3 V (or SPI) | bidir | CM5 | SENSORS | `vectornav.nix` `uart`; R-29 |
| IF-54 | `VN_SYNC_OUT` | the VN's time pulse | in | CM5 | SENSORS | `car-computer.nix` `clockFromVectornav` (Q5) |
| IF-55 | `VN_PWR` | power out, eFuse | out | MCU | SENSORS | R-29 |

### USB and debug

| ID | Name | Type | Dir | Domain | Group | Source |
|---|---|---|---|---|---|---|
| IF-56 | `USB_TELEMETRY` | USB 2.0 host, VBUS out | bidir | CM5 | SENSORS | R-32 |
| IF-57 | `USB_CM5_BOOT` | USB 2.0 device (rpiboot) | bidir | CM5 | DEBUG | R-36 |
| IF-58 | `USB_ORIN_RECOVERY` | USB 2.0 device, with the recovery strap | bidir | Orin | DEBUG | R-36; `software/os` (jetpack-nixos flashing) |
| IF-59 | `UART_CM5_CONSOLE` | UART 3.3 V | bidir | CM5 | DEBUG | R-36 |
| IF-60 | `UART_ORIN_CONSOLE` | UART 3.3 V | bidir | Orin | DEBUG | R-36 |
| IF-61 | `SWD_MCU` | SWD + reset (or the chosen MCU's debug port) | bidir | MCU | DEBUG | R-36 |

61 interfaces. On the board, not at a connector: the module links (CM5 and Orin to the
switch, the CM5's SPI to the MCU, the MCU's power/reset/heartbeat lines to each module, the
deserializer's CSI-2 into the Orin), the IMU on the MCU's SPI, the NVMe slots.

### What rev5 had that this drops

- Teensy 36/37 (`CS2`/`CS3`, open drain to J1.8/J1.29): unused (`hardware.md`). Not carried.
- The ADS1018 and its TXB0104 level shifter: an implementation detail; R-4 states what it
  gave.

## Power

### The LV input

The repo doesn't state the car's LV range. What it has: the Renode HIL models GLV as 12 V
("the low voltage battery", `firmware/vcu/renode/board.py`), and the ACU reports GLV voltage
and current (`acu_glv_voltage`, `acu_glv_current` up to 8.25 A, `protocols/can/spec/messages.yaml`).
So 12 V nominal, range open ([Q1](#open-questions)).

Until Q1 is answered the board is drawn for **9-32 V continuous**, reverse-polarity
protected, with surge clamping on the input. That covers a 12 V lead-acid or 4S LiFePO4 pack
and a 24 V one, and every converter below starts from it.

### Rails

| Domain | Rail | From | Feeds | Notes |
|---|---|---|---|---|
| input | `LV_PROT` | `LV_IN` | every domain | reverse polarity, surge, an eFuse; measured by the MCU (R-35) |
| MCU | `VIN_MCU` | `LV_PROT` | the MCU's buck | its own branch, before any domain switch (P-1) |
| MCU | `5V_MCU` | buck | `3V3_MCU`, CAN transceivers' 5 V, the watchdog | |
| MCU | `3V3_MCU` | LDO from `5V_MCU` | the MCU, the IMU, the transceivers' I/O | |
| MCU | `VREF_ADC` | reference | the ADC, ratiometric with `SENS_5V_*` | R-4, R-5 |
| MCU | `SENS_5V_A` | tracking LDO | APPS1, BSE (IF-7) | current-limited, measured |
| MCU | `SENS_5V_B` | tracking LDO | APPS2, steering, pressures (IF-8) | current-limited, measured |
| MCU | `VN_PWR` | eFuse | the VectorNav (IF-55) | in the MCU domain: the MCU needs the INS (R-22) |
| MCU | `HS_LV` | `LV_PROT` via high sides | buzzer, ASSI, alert, DV relay coil, EBS valves | pass-through loads, not board power |
| network | `3V3_NET` | buck, enabled by the MCU | the switch, the PHYs | |
| network | `1V1_NET` | buck | the switch's core | value per the part chosen |
| network | `LIDAR_PWR` | eFuse (boost if the OS1 needs more than LV gives) | the OS1 (IF-47) | |
| CM5 | `5V_CM5` | buck, enabled by the MCU | the CM5 (5 V only), its USB VBUS | the CM5 makes its own 3.3 V and 1.8 V |
| CM5 | `3V3_NVME_CM5` | buck | the logger's NVMe | |
| Orin | `VIN_ORIN` | switch or buck, enabled by the MCU | the Orin NX module (5-20 V input) | direct from `LV_PROT` if Q1 keeps LV inside 5-20 V |
| Orin | `3V3_ORIN` | buck | carrier I/O | |
| Orin | `1V8_ORIN` | LDO | the deserializer's I/O, CSI | |
| Orin | `3V3_NVME_ORIN` | buck | the Orin's NVMe | |
| Orin | `1V2_GMSL` | buck/LDO | the deserializer's core | value per the part chosen |
| Orin | `POC_CAM` | buck, eFuse per link | the camera, over the coax | voltage per the camera |

20 rails (counting `HS_LV`, the switched LV for the loads).

### Sequencing

1. LV arrives. The MCU domain's buck starts on its own (no enable input, P-2). The
   watchdog and the MCU come out of reset when `3V3_MCU` is good.
2. Every safety output is off by hardware default (P-5); every domain switch is off (P-3).
3. The MCU self-tests: rails, sensor supplies, pedal inputs, SDC sense, the watchdog's trip.
   Only then does it run the car's state machine. It runs without any module: local
   control is today's car.
4. The MCU enables the network domain, then the CM5's, then the Orin's, each after the
   previous domain's power-good, and releases each module's reset once its rail is good.
5. Each module starts its heartbeat. The MCU hands control to a module's requests only by
   the existing rules (500 ms healthy, a lift: `pi-supervisor.md`).
6. Power-down (LV switched off, or the MCU deciding): the MCU asks each module to shut down
   (the CM5's and the Orin's shutdown request pins), waits a bounded time, then cuts the
   domains. Whether the logger gets hold-up energy to close its file on a sudden LV loss is
   [Q13](#open-questions).

### Power budget

Rough. Each figure is marked **datasheet** (the vendor's published number) or **estimate**
(typical for the class, to be replaced when the part is chosen). None was checked against a
datasheet in this stage except where it says so.

| Load | Domain | Typical | Peak | Basis |
|---|---|---|---|---|
| MCU | MCU | 0.3 W | 0.5 W | estimate (a Cortex-M7/R5 class part) |
| CAN transceivers x5 (MCU 3, CM5 1, Orin 1) | MCU / modules | 0.5 W | 1.2 W | estimate (~50-70 mA each dominant at 5 V) |
| IMU, watchdog, references | MCU | 0.1 W | 0.1 W | estimate |
| Pedal and pressure sensors (via `SENS_5V_*`) | MCU | 0.3 W | 0.5 W | estimate (~10 mA a sensor) |
| VectorNav (VN-300 class) | MCU | 1.5 W | 2 W | estimate |
| Ethernet switch and PHYs | network | 1.5 W | 2.5 W | estimate |
| Ouster OS1 | network | 18 W | 28 W | estimate (Ouster publishes 14-20 W typical; check the start-up peak) |
| CM5 | CM5 | 5 W | 12 W | estimate (Raspberry Pi specifies a 5 V 5 A supply for the CM5's carrier) |
| Logger NVMe | CM5 | 2 W | 5 W | estimate |
| Orin NX 16GB | Orin | 25 W | 40 W | datasheet power modes: 10, 15, 25 W, and 40 W MAXN Super on JetPack 6.2 (verify for the module bought) |
| Orin NVMe | Orin | 3 W | 7 W | estimate |
| GMSL2 deserializer | Orin | 1 W | 1.5 W | estimate |
| Camera over coax (ZED X class) | Orin | 3 W | 5 W | estimate |
| Conversion losses (~88%) | all | 7.5 W | 14 W | estimate |
| **Board and its sensors** | | **~68 W** | **~119 W** | |
| at 12 V | | ~5.7 A | ~9.9 A | |

The switched loads (pumps, buzzer, ASSI, DV relay, EBS valves) come on top, each through its
own high or low side; their currents are the loads' and set those drivers' ratings.

Against what the car has: the ACU's GLV current signal tops out at 8.25 A, below this
board's peak at 12 V. The LV battery's capacity and the GLV fuse need checking
([Q12](#open-questions)).

## Connectors

Grouped by where the harness goes. Counts are signals, before grounds and shields. A group
may become more than one connector; mixing power, analog and CAN in one connector is for
the next stage.

| Group | Goes to | Interfaces | Signals |
|---|---|---|---|
| PWR | the GLV supply (via the master switch and fuse) | IF-1, IF-2 | 2 (sized for ~10 A) |
| FRONT | pedal box, steering, front corners (front inverters on the hub cars, front brake pressure, the steering actuator) | IF-3 to IF-9, IF-17, IF-18, IF-31, IF-32, IF-35, IF-43 (INV), IF-44 (DAQ) | 16 |
| REAR | rear corners and the main hoop: rear inverters, pumps, rear brake, EBS, the DV relay, the remote-stop receiver, the ASSI | IF-10 to IF-12, IF-19 to IF-22, IF-24 to IF-26, IF-28 to IF-30, IF-33, IF-34, IF-37, IF-38, IF-40, IF-41, IF-43 (INV), IF-44 (DAQ) | 23 |
| ACC | the accumulator (ACU, BMS, precharge, charger) and the shutdown circuit's sense points | IF-13 to IF-15, IF-27, IF-42 | 6 |
| COCKPIT | the dash, the DSMS, the BSPD reset, the sounders | IF-16, IF-23, IF-36, IF-39, IF-43 (INV, the dash) | 6 |
| SENSORS | the VectorNav, the LiDAR, the camera, the telemetry radio | IF-46 to IF-48, IF-50 to IF-56 | Ethernet (M12 X-coded or an automotive Ethernet connector), 2 FAKRA, a VN connector (2 UARTs, sync, power), USB |
| DEBUG | the bench, reached without taking the board out | IF-44 (DAQ), IF-45, IF-49, IF-57 to IF-61 | Ethernet, 2 USB, a debug header (SWD, two consoles, the spare CAN) |

The INV and DAQ buses run to both FRONT and REAR, so the board is a pass-through point on
each (in on one, out on the other) or a bus end with termination: [Q2](#open-questions).

## Bring-up and HIL tests

### Bring-up, one domain at a time

1. **Bare board**: LV from a current-limited supply. Input protection: reverse polarity,
   the low and high ends of the input range, a surge.
2. **MCU domain alone** (modules not fitted): rails, the MCU over SWD, the watchdog's trip
   (P-6), every safety output's default (P-5), the analog front ends against a calibrated
   source (R-1, R-2, R-4), each CAN bus in loopback and to a USB adapter.
3. **Sequencing** (P-2, P-3): scope the start-up, then each domain's enable and PG, with
   dummy loads in the module sockets.
4. **Network domain**: the switch's ports, PTP between two bench hosts.
5. **CM5**: fit it, flash over `USB_CM5_BOOT`, boot NixOS (a new `software/os` host), its CAN
   on DAQ (the SPI CAN controller's driver), the logger's NVMe, PTP.
6. **Orin**: fit it, flash over `USB_ORIN_RECOVERY` (jetpack-nixos, a new carrier
   configuration in `software/os`), NVMe, its CAN, PTP, then the camera through the
   deserializer (the camera's driver and device tree).
7. **Partition checks**: P-1, P-8, P-10, P-11, P-12 on the assembled board.
8. **Netlist checks** (P-3, P-4, P-7, P-9): a script over KiCad's exported netlist, run in
   CI once the schematic has parts.

### HIL: the big sim on the board's connectors (tq #458)

The big sim (`sim/`, `nix run .#big-sim`) runs the car with the VCU's firmware as a Linux
program. #458 bridges its virtual buses to real CAN so a real board takes the SIL's place;
this board is its second target after rev5.

- **CAN**: the sim's `vcan_acc`, `vcan_inv`, `vcan_daq` bridged to USB CAN FD adapters on
  the board's ACC, INV and DAQ pins. The plant plays the inverters, BMS, ACU and sensor
  nodes, as it does for the SIL.
- **Analog and digital I/O**: a HIL I/O box (DACs and GPIO, driven by the sim) on FRONT,
  REAR, ACC and COCKPIT: the plant's pedal positions and brake pressures as voltages, the
  DSMS, Go, Stop, the EBS state; it reads back every safety output and lamp. Faults are
  injected at the connector as `firmware/vcu/renode/test_pedals_hil.py` does today
  (open, short to ground, to the sensor supply, to GLV).
- **The modules run their real programs**: the CM5 `ksu_daq_control` and the logger, the
  Orin the autonomy stack. The camera and LiDAR are the sim's (Zenoh, over the debug
  Ethernet) until a sensor sim feeds the real inputs.
- **Real time**: the board's MCU runs on its own clock, so the run is real time (not
  `--fast`), unless the MCU's firmware takes the sim's clock as the SIL does
  (`sil_main.cpp --clock-fds`); #458 decides.
- **What it runs**: every mission, and every fault the sim has (`--fault stack-silent`
  and the rest), each ending in the expected status; plus the partition faults only real
  hardware has: kill a module's power, hang a module, hold the MCU in reset (P-5, P-8).
  The pass criteria are the big sim's scorer and the requirement IDs above.

## Open questions

Each with a recommendation. These need the user.

1. **Q1. The LV system's voltage and range.** The repo has 12 V nominal (`renode/board.py`)
   and no range. Recommend: design for 9-32 V input, and confirm the battery (chemistry,
   cell count, max charge voltage).
2. **Q2. Where the board sits, and whether it's a bus end.** It sets the FRONT/REAR split
   and termination. Recommend: behind the firewall near the main hoop (short runs to the
   pack, the RES and the rear; the pedal box is the long run), with switchable termination
   per bus.
3. **Q3. The BSPD: on this board or its own?** Rev5 has it on the VCU board. It must stay
   non-programmable (EV.8). Recommend: its own small board in the ACC harness, so this board
   has no BSPD inspection burden; the MCU reads its three state lines.
4. **Q4. The DV relay: on the board or in the harness?** Recommend: in the harness (SDC
   current stays off this board); the board drives its coil (IF-28) and senses the SDC.
5. **Q5. The PTP grandmaster and time source.** Recommend: the CM5 as grandmaster,
   disciplined by the VectorNav's GNSS time and pulse (IF-54); the switch a transparent
   clock; the Orin and the OS1 follow.
6. **Q6. The remote stop's interface.** Discrete Go/Stop lines (IF-24, IF-25) or the
   receiver's CAN, and on which bus? Recommend: discrete lines to the MCU (no bus between
   the RES and the decision), Stop wired into the SDC as the rules have it.
7. **Q7. Inverter hard-wired enable.** Does the DTI HV500 and the AMK KW26 each take a
   hardware enable? Recommend: check both manuals; keep IF-31 to IF-34 either way (an AMK box
   needs fewer).
8. **Q8. Split sensor supplies.** Recommend two (IF-7, IF-8) so one shorted sensor can't take
   both APPS out at once; rev5 has one.
9. **Q9. The EBS's sensors and actuators.** Not designed (`driverless.md`, "Not done yet").
   The board reserves two pressure inputs, two valve outputs and a state input. Recommend
   fixing them with the EBS design.
10. **Q10. The module-to-MCU path: CAN only, or SPI too?** Recommend: keep the DAQ bus
    frames (R-26: no firmware change, the HIL works unchanged) and route a CM5-MCU SPI link
    as a second, private path for later.
11. **Q11. A fourth CAN bus.** The next car's DAQ is FD and busy (`pi-supervisor.md` lists
    bus load as open). Recommend: lay out a fourth FD channel (IF-45) for a private control
    bus between the MCU and the modules, unpopulated at first.
12. **Q12. The LV budget.** About 68 W typical and 120 W peak for this board and its
    sensors, ~10 A at 12 V, against the ACU's 8.25 A GLV current range. Recommend: check the
    LV battery and the GLV fuse, and run the Orin at 25 W.
13. **Q13. Hold-up on LV loss.** The logger's file on NVMe may be cut mid-write. Recommend:
    a small hold-up (supercap on the CM5 domain) sized to sync and unmount, about 1 s.
14. **Q14. KiCad version.** The project is saved in KiCad 8's format as asked; the Nix
    `kicad` is 10.0.7, and KiCad 10 rewrites the files in its format on save. Recommend:
    move the project to KiCad 10 (it's what the repo's Nix gives) unless someone needs 8.
