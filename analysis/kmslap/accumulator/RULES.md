# Accumulator rules digest (FSAE 2027 V1.0)

Every requirement on the tractive battery and its container that a design can be
checked against, paraphrased in a line with its rule number (the rules are SAE
copyright: read the PDF for the exact text). "Check" is the function in `rules.py`;
"manual" means it can't be decided from a design description (SES documentation,
inspection items, routing) and goes on the SES/ESF checklist instead.

A check returns **pass**, **fail**, or **review** (an input isn't specified yet, or the
rule needs engineering judgement such as an Equivalent composite). A layout is *legal*
when nothing fails. `example_design.toml` shows the inputs that settle every review item.

Readings the checker makes where the rules leave room (check these with the officials
if they matter):

- **Module, not segment.** The 2027 rules put the 120 V / 6 MJ / 12 kg limits on each
  *Module* (EV.5.1.1, Module defined in EV.1.2), and F.10.2.3 separately limits the mass
  inside internal walls to 12 kg on each side. Module mass here is cells + holders +
  busbars + the BMS board on it; the compartment mass adds the liner.
- **EV.8.5.2 cell temperature limit.** "The maximum cell temperature limit stated in the
  cell data sheet" is read as the continuous-discharge limit (COSMX: 45 C, intermittent
  70 C). Using the intermittent limit would be a looser reading.
- **EV.8.5.5 "equally distributed".** Read as each Module having >= 20% of its cells
  monitored.
- **EV.7.5.5 table edges.** Exactly 100 V and 200 V aren't assigned a row; they take the
  larger spacing. The EV.7.5.7 PCB table's band edges likewise take the higher band. The
  PCB voltage defaults to the pack maximum (TS-to-GLV across the BMS isolation barrier).
- **EV.7.6.3 / 7.6.5 per-cell fusing.** Parallel cells need individual protection. With
  fusible links (wire bonds, fuse-link busbars) or cell-internal devices, the series fuse
  must be <= 1/3 of the links' summed rating, so each link is rated >= 3 x fuse / p. The
  layout reports that minimum; the main fuse is sized at min(p x cell continuous, the
  current 80 kW draws at nominal voltage).
- **EV.3.3.2 600 V.** Checked at series x the datasheet's max cell voltage (COSMX 4.28 V:
  140s = 599.2 V passes, 144s = 616.3 V fails). Charger overshoot and measurement
  accuracy aren't added.
- **EV.3.3.1 80 kW.** A design passes with a power limit <= 80 kW set (the layout
  assumes 80 kW in the VCU/inverter), or when the cells can't deliver more than 80 kW.
- **F.10.3.1 crush loads** are an input (`rated_g`): the checker reports the loads the
  heaviest Module's structure must carry (mass x 40/40/20 g).
- **F.10.5.6/7 attachment**: corner method (>= 8 points, each 1/4 x pack mass x 40 g) or
  load-based (points by pack mass, 15 kN each).

<!-- digest -->
| Rule | Requirement (paraphrased) | Check |
|---|---|---|
| EV.3.3.2 | No two points may exceed 600 V DC (pack at the cells' max voltage) | `pack_voltage` |
| EV.3.3.1 | Energy Meter power must not exceed 80 kW | `power_limit` |
| EV.5.1.1/V | Each Module: static voltage 120 V DC max | `module_voltage` |
| EV.5.1.1/E | Each Module: 6 MJ max (max stack voltage x nominal capacity) | `module_energy` |
| EV.5.1.1/m | Each Module: 12 kg max | `module_mass` |
| EV.5.2.2 | Conductive container: Module/cell poles insulated from its walls, rated for max TS voltage | `pole_insulation` |
| EV.5.2.3 | Each Module insulated (nonflammable, not air) from the others and on top | `module_insulation` |
| EV.5.3.1 | Maintenance Plugs split the pack into sections within the Module limits, both poles | `maintenance_plugs` |
| EV.5.4.1 | At least one fuse and two Isolation Relays in the pack | `ir_and_fuse` |
| EV.5.4.2 | Isolation Relays normally open and opening both poles | `ir_type` |
| EV.5.4.4 | IRs and fuses separated from the cells by an insulating nonflammable barrier | `ir_compartment` |
| EV.5.5.1 | MSD present, more than 350 mm above the ground | `msd` |
| EV.5.6.1 | Precharge to >= 90% of TS voltage before the second IR closes, ended by voltage feedback | `precharge` |
| EV.5.6.3 | Discharge circuit always active with the SDC open, unfused, rated for max TS voltage >= 15 s | `discharge` |
| EV.5.7 | Voltage Indicator on the vehicle side of the IRs, hard-wired (no software) | `voltage_indicator` |
| EV.5.8.4 | TSMPs present, current-limit resistor by max TS voltage (5/10/15 kOhm) | `tsmp` |
| EV.7.5.5 | TS and GLV in one enclosure: insulating barrier, or spacing 10/20/30 mm by voltage | `ts_glv_enclosure` |
| EV.7.5.7 | TS and GLV on one board: clearance and creepage by voltage (table) | `pcb_separation` |
| EV.7.6.2 | Main fuse: DC voltage >= TS max, continuous <= what it protects, interrupt > short-circuit current | `main_fuse` |
| EV.7.6.3 | Each parallel cell (or string) individually overcurrent-protected | `parallel_protection` |
| EV.7.6.4 | Whole-pack conductors sized for what the individual protection can pass, or separately fused | `pack_conductors` |
| EV.8.3.2 | BMS galvanically isolated at each Module-to-Module boundary | `bms_isolation` |
| EV.8.4.1 | BMS measures every cell's voltage (one per directly-paralleled group) | `voltage_taps` |
| EV.8.4.2 | Cell voltage kept inside the datasheet window, measurement accuracy included | `voltage_window` |
| EV.8.4.3 | Voltage sense wires fused at the cell tab, fuse rated >= max Module voltage | `sense_ocp` |
| EV.8.5.2 | Cell temperature kept below min(datasheet max, 60 C), accuracy included | `temp_limit` |
| EV.8.5.4 | Temperature measured at (or <= 10 mm along the busbar from) the cell's negative terminal | `temp_location` |
| EV.8.5.5 | Lithium cells: >= 20% of cells temperature-monitored, evenly distributed | `temp_coverage` |
| F.10.1.1 | Container nonflammable (metal, or UL94-V0/FAR25) and built for deceleration in every direction | `nonflammable` |
| F.10.1.4 | Non-steel/aluminum container or Module structure: properties established at 60 C | `props_at_60c` |
| F.10.2.1 | Floor: steel >= 1.25 mm, aluminum >= 3.2 mm, or Equivalent | `floor` |
| F.10.2.2 | Walls (internal and external), covers, lids: steel >= 0.9 mm, aluminum >= 2.3 mm, or Equivalent | `walls` |
| F.10.2.3 | Internal walls surround each Module, reach the lid, and enclose <= 12 kg on each side | `internal_walls` |
| F.10.2.4 | Stacked Modules: each layer has a load path to the chassis not through another layer | `layer_load_path` |
| F.10.2.5 | Wall/floor joints: welds (interrupted >= 1:1, each > 25 mm) or Equivalent fasteners/bonds | `joints` |
| F.10.2.6 | Covers and lids mechanically attached with Positive Locking | `lid_locking` |
| F.10.3.1 | Module structure keeps cells from being crushed at 40 g long., 40 g lat., 20 g vert. | `module_crush` |
| F.10.3.2 | Modules mechanically attached to the container (not by the lid), for 40/40/20 g, Positive Locking | `module_attachment` |
| F.10.4 | Holes: minimum area, <= 25% of each Module face; airflow holes round (no slots), <= 10 mm | `holes` |
| F.10.5.6/7 | Container attachment: corners (>= 8, 1/4 pack mass at 40 g each) or load-based count, 15 kN each | `container_attachment` |
| EV.4.3.1 | Container removable, completely closed at all times | `closed` |
| EV.4.3.3 | Container that may vent gas has a vent or pressure relief (no line of sight to the driver) | `vent` |
| F.10.1.2 | Container design documented in the SES (materials, drawings, fasteners, Module masses and positions) | manual |
| F.10.1.3 | Container and mounts approved at SES review and Technical Inspection | manual |
| F.10.1.5 | Credited adhesive bonds characterised at 60 C (a 'should') | manual |
| F.10.1.6 | No pop rivets in the container (a 'should') | manual |
| F.10.3.4-6 | Module structure properties by testing a spare structure or by cross-section properties in the SES | manual |
| F.10.4.3.c | Airflow holes: no line of sight to the driver, firewall on or off | manual |
| F.10.5.1-4 | Container attachment documented, to Major Structure between triangulated nodes; Critical Fasteners; 2 mm steel backing plates on composite | manual |
| F.10.5.8 | Attachment fasteners/brackets checked in shear, bending, tearout, pullout; >= 50 mm apart; brackets with no gap to a Module | manual |
| F.11.1.1 | Pack inside the Primary Structure, mounted below the upper Side Impact member | manual |
| F.11.2 | Pack protected by side-impact-Equivalent structure that isn't the container | manual |
| F.11.4.2 | 25 mm clearance around the pack to non-crushable items (a 'should') | manual |
| EV.4.3.5 | Pressure relief valves: no line of sight to the driver | manual |
| EV.5.1.3 | Every container and pack component (spares too) identical to the ESF/SES design | manual |
| EV.5.2.4 | No soldered joints in the high current path (BMS sense wires excepted) | manual |
| EV.5.2.5 | Every wire in the container rated for max TS voltage | manual |
| EV.5.3.2 | Maintenance plug features: tool-less, positive locking, keyed, reachable without moving parts | manual |
| EV.5.4.3 | IRs open: no HV outside the container, full galvanic isolation | manual |
| EV.5.5.1.c-g | MSD visible from behind, operable in 10 s without tools or bodywork, marked 'MSD'; interlocked | manual |
| EV.5.7.3-4 | Voltage Indicator on at >= 60 V, off below 50 V, visible, labelled | manual |
| EV.5.8.1-3 | TSMP location, housing, 4 mm shrouded red jacks marked HV+/HV- | manual |
| EV.7.1 | Covers: no TS contact with the 100 mm x 6 mm probe; moisture protection (IP65 recommended) | manual |
| EV.7.3-7.4 | TS wiring ratings and marking, strain relief, connections and positive locking | manual |
| EV.7.5.1-5.4 | TS/GLV galvanic separation; only the allowed GLV parts in the container | manual |
| EV.7.5.6, 7.5.8 | Spacing clearly defined, restrained, shown on team-built boards | manual |
| EV.7.6.6 | Reduced-ampacity conductors over 150 mm fused within 150 mm of the source | manual |
| EV.8.3.4-7 | BMS fault detection, SDC opening, BMS light | manual |
| EV.8.5.7 | Temperature sensor isolation (sensor-cell or in the sensing circuit) | manual |
