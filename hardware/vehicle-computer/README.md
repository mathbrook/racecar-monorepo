# Vehicle computer

The next car's computer board: a safety MCU (STM32H723ZGT6), a Raspberry Pi CM5, a Jetson
Orin NX and the BSPD on one board. [DESIGN.md](DESIGN.md) is the design: requirements, every
interface, the block diagram, the MCU's pin budget, the BSPD, the front node's interface,
the power tree, the partitioning rules, the connectors, bring-up and HIL tests, the
decisions log and the open questions.

## Open it

    nix shell nixpkgs#kicad -c kicad hardware/vehicle-computer/vehicle-computer.kicad_pro

The files are in KiCad 10's format (schematic version 20260306, nixpkgs' 10.0.7).

Check it from the command line:

    cd hardware/vehicle-computer
    nix shell nixpkgs#kicad -c kicad-cli sch erc --severity-all --format json -o /tmp/vc-erc.json vehicle-computer.kicad_sch
    nix shell nixpkgs#python3 -c python3 tools/erc_check.py /tmp/vc-erc.json
    nix shell nixpkgs#kicad -c kicad-cli sch export netlist -o /tmp/vc.net vehicle-computer.kicad_sch

ERC has no errors. KiCad sets rule severities per project, not per sheet, so
`label_dangling` stays a warning while most sheets hold only their interface pins;
`tools/erc_check.py` fails on any error and on a dangling label or unconnected pin on the
sheets that have parts (MCU domain, BSPD). The remaining warnings are the empty sheets'
labels, labels joined to a single pin, and, with a bare `kicad-cli`, the stock symbol and
footprint libraries not being configured.

## What's in it

- `vehicle-computer.kicad_sch`: the root sheet, one hierarchical sheet per block: Power, MCU
  domain, CM5, Orin NX, Ethernet switch, GMSL2 deserializer, CAN transceivers, Analog and
  pedal inputs, IMU, Storage, Connectors, BSPD. The sheets are joined by net labels on their
  pins.
- `mcu_domain.kicad_sch`: the STM32H723ZGT6 (stock symbol) with its supply pins, decoupling,
  VDDA ferrite, VREF+ (VREFBUF), VCAPs, the 25 MHz HSE crystal, the SWD header (J4), NRST
  and the BOOT0 jumper (J5). Every peripheral pin carries its interface's label: a first-pass
  pin assignment, to check in STM32CubeMX.
- `bspd.kicad_sch`: the BSPD, drawn in full as a hardware island (DESIGN.md P-13): its own
  LDO from `LV_PROT`, LM2901 comparators for the 5 kW current, hard braking and every
  input's open/short, the 0.5 s persistence timer, a CD4013 latch, the relay whose
  normally-open contact is in the shutdown circuit, and buffered read-only state lines to the
  MCU. The current and braking thresholds are TBD.
- The other sheets are empty except their hierarchical labels, named after DESIGN.md's
  interfaces (`IF-*`) and the links between blocks. Multi-wire interfaces (an Ethernet
  port, a GMSL2 link) are one pin each until their parts are chosen.
- `vehicle_computer.kicad_sym` (`sym-lib-table`): the two module connectors. Their pins are
  numbered, not named, and marked no-connect, until the pinouts are drawn from Raspberry
  Pi's CM5 datasheet and NVIDIA's Orin NX design guide.
- `tools/erc_check.py`: the ERC gate above.

## What's decided

See DESIGN.md's "Decided" and "Decisions log". In short: one board, partitioned, the MCU
first and in charge of every safety output; the BSPD on the board but independent of the
MCU; the pedals from a front node over CAN FD, with an analog fallback group; LV 9-32 V;
module connectors: the CM5's two Hirose DF40C-100DS-0.4V and the Orin NX's 260-pin SO-DIMM.
The rev5 VCU it replaces is `hardware/vcu/` (Altium, Git LFS).
