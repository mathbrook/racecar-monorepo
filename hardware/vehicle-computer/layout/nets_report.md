### High-speed classes (from the netlist)

| Class | Net-name regex | Nets | Pairs | Target | L1 w / gap | L3 w / gap |
|---|---|---|---|---|---|---|
| PCIE_CM5 | `^CM5_PCIE_(TX|RX|CLK)_[PN]$` | 6 | 3 | 85 ohm diff | 0.130 / 0.150 | 0.185 / 0.150 |
| PCIE_ORIN | `^ORIN_PCIE_(TX\d|RX\d|CLK)_[PN]C?$` | 26 | 13 | 85 ohm diff | 0.130 / 0.150 | 0.185 / 0.150 |
| USB2 | `^USB_(CM5_BOOT|ORIN_RECOVERY|TELEMETRY)_[PN]$` | 6 | 3 | 90 ohm diff | 0.115 / 0.150 | 0.160 / 0.150 |
| ETH_MDI | `^ETH_(CM5|ORIN|LIDAR|DEBUG)_TRD\d_[PN]$` | 32 | 16 | 100 ohm diff | 0.090 / 0.150 | 0.140 / 0.200 |
| ETH_SW | `^SW_P\d_[A-D]_[PN]$` | 32 | 16 | 100 ohm diff | 0.090 / 0.150 | 0.140 / 0.200 |
| CSI2 | `^ORIN_CSI\d_(D\d|CLK)_[PN]$` | 20 | 10 | 100 ohm diff | 0.090 / 0.150 | 0.140 / 0.200 |
| GMSL_COAX | `^(GMSL2_CAM\d|GMSL_SIO[AB]_[PN])$` | 6 | 0 | 50 ohm SE | 0.125 | 0.230 |

61 differential pairs.

### Differential pairs

| Class | Pairs (P net; N is the same name with _N / _NC) |
|---|---|
| PCIE_CM5 | CM5_PCIE_CLK_P, CM5_PCIE_RX_P, CM5_PCIE_TX_P |
| PCIE_ORIN | ORIN_PCIE_CLK_P, ORIN_PCIE_RX0_P, ORIN_PCIE_RX1_P, ORIN_PCIE_RX2_P, ORIN_PCIE_RX3_P, ORIN_PCIE_TX0_P, ORIN_PCIE_TX0_PC, ORIN_PCIE_TX1_P, ORIN_PCIE_TX1_PC, ORIN_PCIE_TX2_P, ORIN_PCIE_TX2_PC, ORIN_PCIE_TX3_P, ORIN_PCIE_TX3_PC |
| USB2 | USB_CM5_BOOT_P, USB_ORIN_RECOVERY_P, USB_TELEMETRY_P |
| ETH_MDI | ETH_CM5_TRD0_P, ETH_CM5_TRD1_P, ETH_CM5_TRD2_P, ETH_CM5_TRD3_P, ETH_DEBUG_TRD0_P, ETH_DEBUG_TRD1_P, ETH_DEBUG_TRD2_P, ETH_DEBUG_TRD3_P, ETH_LIDAR_TRD0_P, ETH_LIDAR_TRD1_P, ETH_LIDAR_TRD2_P, ETH_LIDAR_TRD3_P, ETH_ORIN_TRD0_P, ETH_ORIN_TRD1_P, ETH_ORIN_TRD2_P, ETH_ORIN_TRD3_P |
| ETH_SW | SW_P1_A_P, SW_P1_B_P, SW_P1_C_P, SW_P1_D_P, SW_P2_A_P, SW_P2_B_P, SW_P2_C_P, SW_P2_D_P, SW_P3_A_P, SW_P3_B_P, SW_P3_C_P, SW_P3_D_P, SW_P4_A_P, SW_P4_B_P, SW_P4_C_P, SW_P4_D_P |
| CSI2 | ORIN_CSI0_CLK_P, ORIN_CSI0_D0_P, ORIN_CSI0_D1_P, ORIN_CSI1_D0_P, ORIN_CSI1_D1_P, ORIN_CSI2_CLK_P, ORIN_CSI2_D0_P, ORIN_CSI2_D1_P, ORIN_CSI3_D0_P, ORIN_CSI3_D1_P |

### Current classes (IPC-2152)

Width = max(design current at dT 20 C, sustained current limit at dT 30 C), floor 0.25 mm. Outer 1 oz (35 um), inner 0.5 oz (15.2 um); 'L1+L6+L5' is the width of a pour repeated on both outer layers and L5, stitched (the cross-sections add).

| Class | Nets | Design A | Limit A | Outer w mm | Inner w mm | L1+L6+L5 w mm | Note |
|---|---|---|---|---|---|---|---|
| PWR_LV_IN | LV_A, LV_C, LV_IN, LV_PROT | 17.6 | trip | 25.68 | 59.13 | 10.55 (pour) | board input, 17.6 A worst case at 9 V; breaker trips 19-33 A in 1-1.7 ms. Pours, both outer layers, plus L5 |
| PWR_ORIN_STAGE | LV_ORIN, ORIN_BB_ISEN, ORIN_SW1, ORIN_SW2, VIN_ORIN | 10.0 | trip | 9.46 | 21.78 | 3.89 (pour) | U902 buck-boost: 6.8 A in at 9 V, 6 A out, inductor 10.0 A (10.9 A peak); eFuse 8.2 A min, latch-off 12 ms. Pours |
| PWR_ACT | ACT_IN, ACT_PWR | 3.1 | 8.6 | 5.01 | 11.54 | 2.06 (pour) | EBS valves + steering enable; 8.6 A if all three U607 channels sit in current limit |
| PWR_LOWSIDE | LOWSIDE_1_EXT, LOWSIDE_2_EXT | 1.5 | 9.5 | 5.96 | 13.72 | 2.45 (pour) | NCV8406B low sides; 9.5 A limit at 25 C, thermal shutdown above |
| PWR_SDC | SDC_BSPD_IN, SDC_BSPD_OUT | 5.0 | trip | 2.78 | 6.40 | 1.15 | shutdown circuit through K301; 5 A (K301's contact rating bounds the SDC) |
| PWR_LIDAR | LIDAR_PWR | 2.95 | trip | 1.10 | 2.52 | 0.45 | OS1: 2.95 A at 9.5 V, -40 C start; trip 4.1 A min, latch-off |
| PWR_HS_OUT | ASSI_BLUE_EXT, ASSI_YELLOW_EXT, EBS_VALVE_1_EXT, EBS_VALVE_2_EXT, STEER_EN_EXT | 1.5 | 2.85 | 0.74 | 1.69 | 0.31 | TPS4H160B-Q1 outputs (U607, U609), 2.85 A limit |
| PWR_CM5 | 3V3_NVME_CM5, 3V3_ORIN, 5V_CM5, HOLDUP_CM5, LV_HU | 3.4 | 4.1 | 1.41 | 3.24 | 0.58 | CM5 domain and the Orin's 3.3 V: 5V_CM5 3.4 A peak, hold-up 3.1 A at 7 V backup, LV_HU trips 4.1 A min |
| PWR_2A | 12V_AUX, 1V2_GMSL, 1V2_NET, 3V3_MCU, 3V3_NET, 5V_MCU, DV_ALERT_SOUND_EXT, DV_RELAY_COIL_EXT, FRONT_PWR, HOLDUP_MCU, LV_NET, RTD_BUZZER_EXT, VIN_MCU | 1.5 | 1.73 | 0.34 | 0.77 | 0.25 | 1.0-1.5 A rails and switched loads (U608 1.73 A limit, FRONT_PWR 1.0 A, 1.5 A bucks) |
| PWR_1A | 1V8_GMSL, 2V5_NET, 3V3_CM5, 5V_BSPD, 5V_ORIN, BSPD_SENS_5V, CM5_DAQ_VSUP, DAQ_VSUP, GSS_PWR, GSS_PWR_IN, INV_EN_FL_EXT, INV_EN_FR_EXT, INV_EN_RL_EXT, INV_EN_RR_EXT, LV_BSPD, POC_CAM0, POC_CAM1, SENS_5V_A, SENS_5V_B, USB_TELEMETRY_VBUS, VCMP, VDDA, VN_PWR, VTERM_GMSL | 0.6 | 0.6 | 0.25 | 0.25 | 0.25 | small rails and limited outputs, <= 0.6 A |

Switch nodes (7): GMSL_SW, HU_SW, ORIN_SW1, ORIN_SW2, U202_SW, U206_SW, U207_SW.

### Rooms

| Room | Parts | Designators |
|---|---|---|
| POWER_IN | 72 | C101-C116, C118-C128, C130, C133, D101-D104, L101, Q101-Q102, R101-R118, R120-R125, TP101-TP106, TP108, U101-U105 |
| MCU | 357 | C1-C26, C203-C221, C246, C249-C250, C501-C524, C601-C618, C701-C725, D1, D201, D501-D521, D601-D604, D701-D704, FB1, J4-J5, L201, L701-L702, Q601-Q602, R1-R2, R201-R206, R211, R217, R501-R542, R601-R652, R701-R713, SW701-SW704, TP202-TP206, TP210, TP501-TP521, TP601-TP620, TP701-TP710, U1-U2, U202-U205, U501-U503, U601-U609, U701-U705, Y1, Y701 |
| BSPD | 80 | C117, C201-C202, C301-C320, D105-D106, D301-D304, F101, K301, Q301, R119, R301-R324, TP107, TP201, TP301-TP314, U201, U301-U306 |
| CM5 | 156 | C129, C131, C232-C244, C247-C248, C801-C845, C847-C859, D202, D802-D803, J801, L203, L801-L802, Q103, Q801-Q805, R126, R212-R216, R219-R220, R801-R825, R827-R844, TP208-TP209, TP801-TP804, U106, U207-U208, U801-U807, Y801 |
| ORIN | 112 | C132, C134, C901-C959, D901-D903, J902, L901-L902, Q104, Q901-Q906, R127, R901-R925, R930, TP901-TP905, U107, U901-U905 |
| NETWORK | 169 | C222-C231, C245, C1001-C1085, D1001-D1006, L202, L1001, Q1001-Q1002, R207-R210, R218, R1001-R1038, T1001-T1004, TP207, TP1001-TP1005, U206, U209, U1001-U1007, Y1001 |
| GMSL2 | 66 | C1101-C1132, FB1101, L1101, R1101-R1118, TP1101-TP1108, U1101-U1105, Y1101 |
| CONNECTORS | 63 | C1201-C1215, D1201-D1207, J1201-J1217, L1201-L1206, R1201-R1210, R1212-R1214, U1201-U1205 |

1173 nets; 191 in a high-speed or current class, 982 default.
