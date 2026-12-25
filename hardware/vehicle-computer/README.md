# Vehicle computer

The next car's computer board: a safety MCU, a Raspberry Pi CM5 and a Jetson Orin NX on one
board. [DESIGN.md](DESIGN.md) is the design: requirements, every interface, the block
diagram, the power tree, the partitioning rules, the connectors, bring-up and HIL tests, and
the open questions.

## Open it

    nix shell nixpkgs#kicad -c kicad hardware/vehicle-computer/vehicle-computer.kicad_pro

The files are in KiCad 8's format (version 20231120). Nix's `kicad` is 10.x: it opens them
and saves them in its own format (DESIGN.md, Q14).

Check it from the command line:

    cd hardware/vehicle-computer
    nix shell nixpkgs#kicad -c kicad-cli sch erc --severity-all vehicle-computer.kicad_sch
    nix shell nixpkgs#kicad -c kicad-cli sch export netlist -o /tmp/vc.net vehicle-computer.kicad_sch

ERC has no errors. It warns about every sheet pin's label (580: the blocks are empty, so
nothing inside is connected yet; the project sets `label_dangling` to a warning for this
stage, and it should go back to an error once the blocks have parts). Without KiCad's stock
footprint libraries configured (a bare `kicad-cli`), it also warns that the module
connectors' footprint libraries aren't found.

## What's in it

- `vehicle-computer.kicad_sch`: the root sheet, one hierarchical sheet per block: Power, MCU
  domain, CM5, Orin NX, Ethernet switch, GMSL2 deserializer, CAN transceivers, Analog and
  pedal inputs, IMU, Storage, Connectors. The sheets are joined by net labels on their pins.
- Each block's sheet is empty except its hierarchical labels, named after DESIGN.md's
  interfaces (`IF-*`) and the links between blocks. Multi-wire interfaces (an Ethernet
  port, a UART, a GMSL2 link) are one pin each until their parts are chosen.
- `vehicle_computer.kicad_sym` (`sym-lib-table`): the two module connectors, the only parts
  decided. Their pins are numbered, not named, and marked no-connect, until the pinouts
  are drawn from Raspberry Pi's CM5 datasheet and NVIDIA's Orin NX design guide.

## What's decided

- One board: the MCU (tier 1, the safety authority; the part is in a trade study), the CM5
  (vehicle control, the logger, updates), the Orin NX (autonomy, perception).
- The MCU's domain powers up first on its own regulator; only the MCU drives the safety
  outputs; the modules ask the MCU over CAN or SPI; the MCU switches and resets the modules.
- On the board: Ethernet switch with PTP, GMSL2 deserializer, CAN FD transceivers for every
  bus, an IMU, NVMe. The VectorNav stays, off the board.
- Module connectors: the CM5's two Hirose DF40C-100DS-0.4V
  (`Connector_Hirose_DF40:Hirose_DF40C-100DS-0.4V_2x50_P0.4mm`) and the Orin NX's 260-pin
  SO-DIMM (`Connector_PCBEdge:SODIMM-260_DDR4_H4.0-5.2_OrientationStd_Socket`; check the
  stack height against the module's mechanical drawing).

Nothing else is chosen. The rev5 VCU it replaces is `hardware/vcu/` (Altium, Git LFS).
