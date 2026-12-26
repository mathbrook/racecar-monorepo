# Chassis rules digest (FSAE 2027 V1.0, Driverless Supplement 2027)

Every chassis, cockpit and driver requirement the spaceframe design can be checked against,
paraphrased in a line with its rule number (the rules are SAE copyright: read the PDFs for
the exact text). "Check" is the function in `rules.py`; "manual" means it can't be decided
from the geometry (SES documentation, fasteners, welds, inspection) and goes on the SES
checklist. The 2027 steel-tube SES (v1.2) was read for the sizes, the inputs it asks for and
its reviewer guidance; where a check follows SES guidance rather than a rule, the rule
column says so.

A check returns **pass**, **fail** or **review** (an input isn't specified, or the rule
needs judgement). A design is *legal* when nothing fails. Coordinates: x forward, y left,
z up, mm, origin on the ground under the front axle (the same as the suspension hardpoints, #495).

Frame-agnostic where the rules are: hoops, helmet, cockpit templates, attenuator, wheels,
driver and packaging read features (hoop tops, SIS heights, named chains and bays) that a
monocoque description can fill too; tube sizes, bends and F.6 triangulation apply to a tube
frame and return review for anything else (F.7 Equivalence, #497).

Readings the checker takes where the rules leave room (check with the officials if they
matter):

- **Envelopes are convex hulls.** The Primary Structure Envelope (F.1.11, tangent planes on
  the primary tubes) is the convex hull of the primary members' end nodes (tube radius
  ignored); the Rollover Protection Envelope (F.1.13) is taken as the same hull, which
  already contains the hoop-top planes. The Major Structure (T.1.3.1) is that hull without
  the main hoop bracing and the main hoop above the upper SIS.
- **F.5.6.4 helmet line.** "Top of the hoop" is the top surface on the hoop's centreline;
  the helmet is the template's 300 mm head circle. The main hoop height is solved for a
  60 mm clearance (50 required).
- **F.6.2.3.b "more than 100 mm above the top of the upper SIS".** Measured from the upper
  bulkhead support's centreline where it meets the front hoop (95 mm in rev 2, whose front
  box is 470 mm high for the T.1.2 template over its floor tubes). Measured from the
  support's top surface it is 108 mm: over 100 on that reading, which would need the extra
  load path to the main hoop. Check with the officials.
- **F.5.2.3 / F.1.17 triangulation.** A side bay is triangulated when it has k - 3
  diagonals, k counting its corners and every boundary node where another structural tube
  joins. A node that only carries a suspension bracket (a pickup put mid-tube) doesn't
  count. The main hoop brace's lower support path (foot -> the rear upper pickup's node ->
  rs_bot -> main hoop bottom, rev 2) is a bent member supported at the bends by same-size
  tubes (F.6.6.2.c, F.5.2.3); the support rails' bends at the rocker and pickup stations
  are supported by size-C cross tubes.
- **T.1.1 cockpit opening.** "Until it meets the two of" is read as: the template goes down
  to the lower of (25 mm below the lowest SIS top, 320 mm above the cockpit floor). Every
  tube whose centre is above that height is an obstacle in plan view; the template may
  slide fore and aft.
- **T.1.2 internal cross section.** Swept in 5 mm stations from behind the steering column to
  100 mm behind the pedal face, moving vertically between stations only through free space.
  The rules give no ceiling; the template is kept under the Component Envelope top
  (F.1.15) so it can't pass over the frame. The octagon is what must pass (the R50 notches
  only remove material). The seat and components aren't modelled as obstacles.
- **T.1.3.2 feet.** The driver's shoes and shins (capsules) must be under the highest and
  inside the widest tube crossing each station ahead of the front hoop.
- **T.2.5 lap belt angle** is the line from the mount to its tangent on the hip circle;
  **T.2.6.1 shoulder belt angle** runs from the top of the shoulder circle to the bar's
  top-rear edge.
- **F.11.1.3 "below the shoulder belt mount"**: the bar's centreline height.
- **F.11.4.2 pack clearance** ignores the floor tubes the pack sits on (its mounts need no
  clearance, and the rule names front, side and rear structure).
- **F.11.2 pack side protection** is the side impact structure when the pack sits between
  the hoops (rev 2: behind the seat), else the rear bay's rails (rev 1); either way size B
  upper, lower and diagonals to min(upper SIS top, pack top).
- **F.11.2.4 / F.5.16**: TS parts below 350 mm other than the pack pass when they sit inside
  the rear box and its side bays are triangulated size-C tube (the inverters and the HV box
  in rev 2); otherwise review.
- **T.1.8 stepped firewall** (pack behind the seat): a panel between the seat back and the
  pack up to a lid 15 mm over the pack, the lid back to the main hoop, the main hoop panel
  above. A sight line is blocked when it passes through any panel; the pack container
  must not touch a panel.
- **Non-primary tubes** (role `non_primary`, 1.0 x 0.035): floor and box-top diagonals and
  crosses not named by a rule, the damper nodes' tubes, the X over the pack and the main
  hoop's plane diagonal. Not sized by F.3.2.1 and left out of the Primary Structure hull.
- **IN.11.2.2 tilt** is checked rigid: atan(half track / CG height) > 60 deg, the half track
  weighted front/rear by the weight split. Tire and spring compliance aren't modelled.
- **DT.2.4.2.a** (driverless sensors) has only a figure: read as the convex hull of the frame
  and the four tires (front edge at the chassis, not the nose). **.b** (the aero device
  zones of T.7.5-T.7.7) is checked with boxes.
- **V.1.1.c keep-out zones** are checked for the frame and the packaged parts; the
  suspension links belong to #495.
- **Suspension pickups** (not a rule; the SES asks for harness and suspension loads at
  triangulated nodes) are reviewed: a pickup within 40 mm of a node (its clevis tab: the
  lower wishbones' stand on their tube, the upper ones' and the toe links' on the side, the
  rockers 25 mm above the top rail, the dampers' inner eyes beside the centreline node)
  passes, one put mid-tube is listed with its tube (bracket, bending), one farther than
  60 mm from any tube gets a node and two placeholder stub tubes and is listed as needing
  structure. Stubs don't count toward triangulation.
- **SES guidance used as checks**: the 25 mm TS-to-driver air gap (T.1.6), size B behind the
  main hoop when the pack is there (F.11.2), the rear bulkhead top edge in the 290-345 mm
  zone, braces for bent tubes at least as big as the tube and within 30 deg (F.5.2.3).
- **3D driver body** (capsules for legs, torso, arms, head) is an ESTIMATE from the
  template's proportions, used for clashes, T.1.3 and the heat gap; it is not a rules object.

The rule table, regenerated by `python -m kmslap.chassis.rules`:

<!-- digest -->
| Rule | Requirement (paraphrased) | Check |
|---|---|---|
| V.1.2 | Wheelbase at least 1525 mm | `wheelbase` |
| V.1.3.2 | Smaller track at least 75% of the larger | `track_ratio` |
| V.1.3.1/IN.11.2.2 | Track and CG keep the car from rolling on the 60 deg tilt table (tallest driver) | `tilt` |
| V.1.4.2 | Lowest point of the lower Side Impact Structure at most 90 mm above the ground (should 75) | `ground_clearance` |
| V.4.1 | Wheels at least 203.2 mm (8 in) diameter | `wheel_size` |
| V.1.1.c | Nothing in the keep-out zones 75 mm ahead of and behind each tire, between its planes | `keepout` |
| F.3.2.1/F.3.4.1 | Each Primary Structure tube meets the size its role requires (I, A, OD, wall) | `tube_sizes` |
| F.3.2.1/F.3.5 | Aluminium tubing only where the table permits (never main hoop, its bracing, shoulder bar) | `aluminium` |
| F.5.2.1 | Bend radius at the centreline at least 3 x tube OD | `bend_radius` |
| F.5.2.3 | Bent primary tubes (other than the hoops) supported at the bend by a same-size tube to a node, within 30 deg of the bend's plane | `bent_support` |
| F.5.6.1 | A Main Hoop and a Front Hoop | `hoops_exist` |
| F.5.6.3 | Roll hoop bends below the braces (front and side view) triangulated at a side-view node | `hoop_bends` |
| F.5.6.4.a | Helmet of the 95th-percentile template >= 50 mm below the main hoop top - front hoop top line | `helmet_hoops` |
| F.5.6.4.b-c | Helmet >= 50 mm from the main hoop top - rear brace foot line; not behind the main hoop if the braces go forward | `helmet_braces` |
| F.5.6.6 | Template: hip circle centre >= 915 mm from the rearmost pedal face (pedals forward, seat back) | `hip_to_pedal` |
| F.5.7.3/F.5.8.2 | Each hoop runs from the lowest frame member on one side, up, over and down the other | `hoops_to_bottom` |
| F.5.7.4/T.1.4.4 | Front hoop top no lower than the steering wheel top (and every control) in any position | `fh_above_wheel` |
| F.5.7.5 | Front hoop rear surface at most 250 mm ahead of the steering wheel rim's front (straight ahead) | `fh_to_wheel` |
| F.5.7.6/F.6.3.5 | Front hoop above the upper SIS < 20 deg from vertical; > 10 deg rearward needs rear braces | `fh_incline` |
| F.5.8.1 | Main hoop: one uncut, continuous, closed-section steel tube of size A | `mh_single` |
| F.5.8.3 | Main hoop in side view: < 10 deg from vertical above the upper SIS; below, not rearward > 10 deg | `mh_incline` |
| F.5.8.4 | Main hoop legs >= 380 mm apart (inside) where they meet the bottom tubes | `mh_width` |
| F.5.9.2-3 | Two main hoop braces, one per side, on the side the hoop leans toward (either if vertical) | `mh_braces_dir` |
| F.5.9.4 | Main hoop braces attached at most 160 mm below the main hoop's top surface | `mh_brace_height` |
| F.5.9.5 | Included angle between the main hoop and its braces at least 30 deg | `mh_brace_angle` |
| F.5.9.6/F.6.3.6 | Main and front hoop braces straight, without bends | `braces_straight` |
| F.5.14 | Steering rack outside (above/below) the Primary Structure protected from frontal impact | `steering_protection` |
| F.5.15 | A brace or frame tube alongside the driver at neck height needs a tube or plate against the shoulders | `neck_tube` |
| F.6.1/F.6.2.1 | Front bulkhead of closed-section size-B tube; its supports size C | `fb_present` |
| F.6.2.3 | Bulkhead supported back to the upper and lower SIS at the front hoop: upper, lower and a triangulating diagonal per side; upper within 50 mm of the bulkhead top, <= 50 mm below the SIS top | `fb_support` |
| F.6.3.2-4 | Two forward front hoop braces to the bulkhead or a triangulated node, <= 50 mm below the hoop top | `fh_braces` |
| F.6.4.3-6 | Side impact: >= 3 tubes per side; upper joins the hoops with its top edge 290-345 mm above the lower SIS's lowest bottom; lower joins the hoop bottoms; diagonals fully triangulate | `side_impact` |
| F.6.5.1-2 | Shoulder harness bar: one uncut size-A steel tube on the main hoop both sides; bent bars braced >= 30 deg | `shoulder_bar` |
| F.6.6.2 | Main hoop brace feet supported back to the main hoop's upper and lower SIS nodes, triangulated | `mh_brace_support` |
| F.8.1.1/F.8.2.1 | Impact attenuator ahead of the bulkhead on an anti-intrusion plate (1.5 mm steel, 4 mm Al) | `aip` |
| F.8.2.2 | AIP profile covers the bulkhead (tube centrelines if welded, outside if bolted/bonded) | `aip_profile` |
| F.8.4.2 | Custom IA: >= 200 long, >= 100 high x 200 wide for 200 mm ahead of the bulkhead | `ia_size` |
| F.8.4.3 | Bulkhead outside > 400 x 350 or Standard Honeycomb IA: diagonal / X-brace (size C) or AIP test | `fb_diagonal` |
| F.8.5.6-7 | IA bottom leading edge <= 175 mm above the lower SIS's lowest point; IA centred on the bulkhead | `ia_position` |
| F.8.6.3 | Pedal box at full travel >= 25 mm from the AIP rear face and the bulkhead | `pedal_clearance` |
| F.11.1.1 | Every tractive battery pack inside the Primary Structure | `pack_in_primary` |
| F.11.1.3 | Packs, motors (inboard) and motor controllers mounted below the shoulder belt mount | `ts_below_shoulder` |
| F.11.1.4 | Inboard Tractive System parts in the Rollover Protection Envelope (or F.5.16 protection) | `ts_in_rollover` |
| F.11.2.1-3 | Pack side protection Equivalent to the SIS up to min(upper SIS height, pack top); not the container | `pack_side` |
| F.11.2.4 | TS parts other than the pack below 350 mm from the ground protected by F.5.16 structure | `ts_low` |
| F.11.3.1-5 | Rear bulkhead protects the TS: SIS-Equivalent within 100 mm of the pack (else F.5.16); top edge in the SIS zone; top above bottom; supported back to the SIS at the main hoop; diagonal / X in rear view | `rear_bulkhead` |
| F.11.3.6 | Inboard TS parts and mounts forward of the rear bulkhead's rear plane | `ts_ahead_of_rb` |
| F.11.4.2 | Pack should have >= 25 mm total clearance to the front, side and rear impact structures | `pack_clearance` |
| T.1.1 | Cockpit opening template passes down to 25 mm below the SIS top / 320 mm above the cockpit floor | `cockpit_opening` |
| T.1.2 | Internal cross-section template passes from behind the steering column to 100 mm behind the pedals | `internal_section` |
| T.1.3.1 | Driver's hips completely inside the Major Structure | `hips_in_major` |
| T.1.3.2 | Feet and legs ahead of the front hoop not above or outside the structural tubing (side, front view) | `feet_inside` |
| T.1.4.3 | Hands operate the controls inside the SIS and the planes through the uppermost SIS members | `controls_inside` |
| T.1.5.1 | Seat's lowest point no lower than the top of the lowest structural tube (or SIS tube underneath) | `seat_low` |
| T.1.6/SES | TS heat sources >= 25 mm air gap from where the driver sits (convection, T.1.6.3.b) | `heat_gap` |
| T.1.8.1-2 | Firewall between the driver (and harness) and every TS part / lithium battery / coolant; no line of sight below 100 mm above the helmet bottom | `firewall_los` |
| T.1.8.4-5 | EV firewall: aluminium on the TS side, grounded; the pack container not part of it | `firewall_material` |
| T.2.3.1 | Reclined position (> 30 deg): 6 or 7 point harness with anti-sub quick adjusters or two pairs | `harness_type` |
| T.2.5.4-5 | Lap belt side view angle 45-65 deg (upright) or 60-80 deg (reclined) | `lap_angle` |
| T.2.6.1-2 | Shoulder belts: from the shoulders back to the bar between 10 deg up and 20 deg down; mounts 175-235 mm apart | `shoulder_belt` |
| T.2.8.3-6 | Head restraint inside the rollover envelope, <= 25 mm from the helmet, nothing within 25 mm of it | `head_restraint` |
| F.1.17/SES (pickups) | Suspension pickups on frame nodes or triangulated members (design practice; the SES asks for loads at triangulated nodes) | `pickups` |
| DT.2.4.2 | Driverless sensors/cameras inside the chassis + tires volume, or where aero devices may go | `dv_sensors` |
| F.2 | SES submitted and every reviewer comment resolved; built as documented | manual |
| F.3.4.2-3 | SES material properties; welded inserts thicker, smaller OD, welded both ends | manual |
| F.3.4.4 | Structural welds not mechanically reshaped (no grinding flush) | manual |
| F.5.2.2 | Bends smooth, no crimping or wall failure | manual |
| F.5.2.4 | Multiple tubes in place of a bend mitred, no open ends in load paths | manual |
| F.5.3 | Holes >= 4 mm in regulated tubing in the SES; open ends capped (hoop bottoms excepted) | manual |
| F.5.4 | Primary-structure bolts: removable bolt and nut, Critical Fasteners, tab e/D >= 1.5 | manual |
| F.5.5 | Bonded joints documented, adhesive values halved | manual |
| F.5.7.7-8 | Non-steel front hoop: 4 mm inspection hole; no concave top (a 'should') | manual |
| F.5.9.7 | Braces carry the hoop's loads into the Major Structure | manual |
| F.5.10 | Head Restraint Protection member, if used: at the brace nodes, size B, not loaded by the restraint | manual |
| F.5.11 | External items on the main hoop / braces: tabs at the brace node or calculated; motor, suspension, pack mounts never on the brace spans | manual |
| F.5.12-13 | Removable bracing: double lug / sleeved butt joints, fastener sizes, 2 mm plates | manual |
| F.5.16 | Component protection: triangulated size-C structure or Equivalent where specified | manual |
| F.6.6.3 | Main hoop brace feet mitred to the lower brace support tubes | manual |
| F.8.1.2 | IA / AIP attachments carry off-axis loads | manual |
| F.8.2.3 | AIP attachment: welds >= 25 mm (1:1 if interrupted) or 8 x M8 Critical Fasteners 50 mm apart, 15 kN | manual |
| F.8.5.1-5 | IA attachment method documented; bond / weld / bolt strengths | manual |
| F.8.6.1-2 | Only the IA, fasteners and light bodywork ahead of the AIP; wing mounts fold aft, tabs <= 25 mm | manual |
| F.8.7-8.8 | Front impact verification (non-crushable items + IA peak) and the IA Data report | manual |
| F.11.1.2 | Upright-mounted motors: wiring interlocked, kept in the envelope between the hoops (EV.4.1.3) | manual |
| F.11.4.3 | Non-crushable items behind the rear bulkhead can't come through it | manual |
| T.1.3.3-4 | Moving suspension/steering parts and sharp edges in the cockpit shielded, covers removable | manual |
| T.1.4.1-2 | Accelerator returns to 0%, has a positive stop; jammable mechanisms covered | manual |
| T.1.6 | Heat insulation: conduction (8 mm or no contact), radiation (0.4 mm metal shield) | manual |
| T.1.7 | Floor closeout from the foot area to the firewall, gaps <= 3 mm | manual |
| T.1.8.3, 1.8.6 | Firewall non-permeable, rigid, nonflammable, tightly mounted, sealed, grommets | manual |
| T.2.2 | Harness to SFI 16.1/16.5 or FIA 8853/2016, labels in date, unmodified | manual |
| T.2.4 | Harness tabs 1.6 mm, 15/30 kN pullout/tearout, >= two 6 mm fasteners, eyebolt rules | manual |
| T.2.5.1-3, 2.5.6-8 | Lap belts under the hip bones, straight runs, pivoting mounts, 10 mm bolts | manual |
| T.2.6.3-4 | Shoulder belts wrapped or bolted per the four methods, 10 mm bolts | manual |
| T.2.7 | Anti-sub belt mounting geometry and fasteners (SES: separate from the lap mounts, below the seat) | manual |
| T.2.8.5, 2.8.7 | Head restraint attachment loads (900 N / 300 N) and padding spec | manual |
| T.2.9 | 12 mm SFI padding where the helmet could touch the frame | manual |
| V.2.2 | Driver's field of view >= 100 deg each side | manual |
| V.3 | Suspension travel >= 50 mm, steering stops, free play (#495) | manual |
