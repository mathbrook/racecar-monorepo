# The on-board command links (#582)

The vehicle computer puts the MCU, the CM5 and the Orin on one board (hardware/vehicle-computer).
The user's decision, 2026-12-27: "pointless to use CAN to talk between them if they're all on one
board, but still connect all to CAN". So the modules' commands to the MCU go over on-board links
first, and the DAQ bus stays connected on all three as the sensor and telemetry bus and as the
commands' backup path.

| Stream | ID | Sender | On-board link | Replies on that link |
|---|---|---|---|---|
| `pi_torque_command` | 0x010 | the controls (the Pi's role, on the CM5) | CM5: SPI1, the CM5 the master | `vcu_pi_status`, `vcu_command_links` |
| `pi_motor_torque_command` | 0x011 | the controls | CM5 | |
| `dv_drive_command` | 0x012 | the autonomy stack (the Orin) | Orin: a UART | `vcu_dv_status`, `vcu_motor_torque_commands`, `vcu_command_links` |
| `dv_regen_command` | 0x013 | the autonomy stack | Orin | |

Everything else stays on CAN: the sensors, the inverters, the BMS, the logger's view of it all.

```mermaid
flowchart LR
    subgraph board["vehicle computer"]
        CM5["CM5: controls<br/>(ksu_daq_control)"]
        ORIN["Orin: autonomy stack<br/>(ksu_autonomy_driver)"]
        subgraph MCU["MCU (VCU firmware)"]
            ARB["per stream: on-board first,<br/>CAN after 15 ms quiet<br/>(command_links.hpp)"]
            RX["the same receivers as before:<br/>Pi supervisor, dv_command Rx<br/>(CRC, counter, stale_after)"]
        end
    end
    CM5 -- "SPI1: 128-byte blocks, 1 kHz,<br/>full duplex" --> ARB
    ORIN -- "UART: COBS packets, 100 Hz" --> ARB
    CM5 -. "the same frames<br/>(DAQ CAN, backup)" .-> ARB
    ORIN -. "the same frames<br/>(DAQ CAN, backup)" .-> ARB
    ARB --> RX
    MCU -- "status replies" --> CM5
    MCU -- "status replies" --> ORIN
```

## Framing: one codec, two transports

The frames are the CAN codec's, unchanged: the ID, the payload, and for these messages their own
rolling counter and CRC-8 (protocols/can, `protect:`). A link carries them in a packet
(`protocols/can/codec/ksu_link.hpp`, header-only, built by the MCU, the car computer and the sim
alike):

```
packet   0xA5 | seq | n (bytes of records) | records | CRC-16/CCITT-FALSE (LE, over all before it)
record   id (2 bytes, LE) | len | data[len]          (len up to 64: CAN FD's largest frame)
```

- **SPI** (the CM5's SPI1): every exchange is a fixed 128-byte block each way, the packet at its
  start and zeros after. The master (the CM5) clocks one exchange each millisecond (1 kHz;
  128 bytes is 1 Mbit/s, about 100 µs a block at 10 MHz), whether or not it has a command, so the
  MCU's replies get out. The MCU is the slave: its DMA sends the block it armed before the
  exchange, so its replies answer the exchange before (full duplex, one block late). A block of
  all 0 or all 1 is idle (nobody drove MISO), not an error.
- **UART** (the Orin's): the packet COBS-encoded, ended by a 0 byte. The stack sends one packet
  per 10 ms period (its two commands); the MCU sends its replies as it makes them.

The packet's CRC-16 is the link's own: it turns down a corrupted or misaligned transfer before
any frame is looked at. It doesn't replace the frames' CRC-8 and counter, which the MCU checks
exactly as it does a CAN frame's. `seq` counts a sender's packets for the link's statistics only.

## Which source the MCU takes: the arbitration

Safety-relevant. `firmware/vcu/include/command_links.hpp`, tested in `test/test_command_links`.

Each command stream (one message ID) is taken from one source at a time:

1. **Only a frame the receiver would take counts.** Its length, its CRC-8, no stray bits, and a
   counter newer than the last one admitted, from either source (1 to half the counter's range
   on; the receiver itself then holds it to `kMaxLost`). A frozen or replayed frame, a duplicate,
   the other path's copy of a frame already admitted, or a late one drained from a link's queue
   after a stall is dropped, and doesn't count as its source delivering. A frozen link is a
   quiet link. Frames turned down for their layout are counted (`vcu_link_rejected`); with a link
   they no longer reach the receiver (its own rejected count doesn't see them).
2. **It starts on the on-board link.** At power-up a CAN frame arriving first is held back for
   `failover_ms` to give the link its chance. A stream whose module has no link at all (the
   current car, a Teensy VCU) is on CAN from its first frame, every frame to the receiver as
   before.
3. **It stays where it is while that source delivers.** Frames from the source not in use are
   dropped, so the two are never mixed: the receiver's counter check sees one sequence.
4. **It fails over only when its source has gone quiet**: nothing that counts for `failover_ms`
   (1.5 periods: 15 ms for every 100 Hz command), and a newer frame from the other source
   arrives. The switch comes at most one period later, so within `failover_ms` + `every`
   (25 ms) of the last frame. With `FAILOVER_JITTER_MS` (4 ms) on top that's 29 ms, within each
   stream's `stale_after` (30 ms for the Pi's, 50 ms for the stack's); a `static_assert` holds
   this for each. The module sends the very same sealed frame on both paths, so the first frame
   after a switch carries on the counter the receiver knows: no gap, no re-settling.
5. **It doesn't go back while the new source delivers.** A link that comes and goes can't make a
   stream alternate. It moves back only when the new source goes quiet in turn and the link
   delivers a counter newer than the last admitted.
6. **A stream quiet everywhere for its `stale_after` has ended** (its receiver already treats it as
   gone); its next frame, from whichever source delivers first, starts it afresh at once.
7. A frame on the other module's link (a `dv_*` frame on the CM5's) is dropped and counted.

**Why 1.5 periods, not 1.** The Pi stream's margin is the thin one: 25 ms worst case against its
30 ms, 5 ms of jitter. A one-period threshold (10 ms) would give it 10 ms, but then a link frame a
millisecond late, with CAN's copy of it first, would hand the stream to CAN with nothing wrong.
That's no hazard (CAN carries the same checked frames) but it makes the switch meaningless as a
fault signal. And the Pi stream's timeout is benign: it drops the VCU to local control with a
ramp, not the EBS. The stack's (dv) streams, whose timeout is the EBS, have 25 ms of margin.

Every switch is counted and logged: `vcu_command_links` (0x0D1, 10 Hz, on the DAQ bus and in
both links' replies) has each stream's source (none, on-board, CAN), each link up (a good packet
within 50 ms), the switches, each link's bad packets, and the misrouted frames. The SIL prints each
change (`[ 12.345] dv_drive_command: on-board -> CAN`).

**The watchdogs and timeouts don't change.** The Pi supervisor's 30 ms and its settling, the
driverless system's 50 ms (the DV relay opens, Emergency): a dead module still means local
control or the EBS, whatever path it died on.

### In driverless mode: failover allowed (`DV_COMMANDS_CAN_BACKUP`)

The stack's commands may fail over to CAN mid-run, and the run goes on. The reasons:

- DO.2.2 makes the remote stop the only *wireless* source of commands during a run. The DAQ bus
  is wired, on the car, like the link: the rule is met either way.
- The frames on CAN carry the same counter, CRC-8 and timeout as on the link, and the
  arbitration never mixes them. The safety argument (a stale or corrupt stream opens the
  circuit within 50 ms) holds on either path; a failover doesn't weaken it.
- Stopping on a failover would turn the loss of one of two redundant paths into an EBS stop at
  speed, which is itself a hazard (and a DNF), for a fault that doesn't touch command integrity.
- The failover is visible: `vcu_command_links` on the bus and in the Orin's replies, so the
  stack (or the team, on telemetry) can choose to end the run with `dv_abort`.

The alternative, a safe stop on any failover in Driving, is one switch:
`DV_COMMANDS_CAN_BACKUP false` (parameters.hpp) makes the stack's streams on-board only, so a dead
link is a silent stack and the EBS. **Question for the user:** keep the failover in driverless
mode (recommended), or stop on it?

## The modules' side

Both send on the link first and mirror the same frame on CAN, configurable:

- `ksu_daq_control --link PATH [--can-mirror N]` (the CM5, SPI): an exchange every tick on the
  sim's clock (1 kHz), every control period on the wall clock; `vcu_pi_status` taken from the
  link while it's fresh (50 ms), from CAN otherwise.
- `ksu_autonomy_driver --link PATH [--can-mirror N]` (the Orin, UART): its two commands in one
  packet each 10 ms; `vcu_dv_status` and `vcu_motor_torque_commands` from the link while it's
  fresh.
- `--can-mirror 1` (the default) mirrors every command frame on CAN; `0` none, no backup. Nothing
  between: a mirror of every Nth frame leaves gaps in the counter, which is no backup.

The host side is `software/daq/ksu_daq_comms` `onboard_link.hpp` (the same packets, here over a
Unix socket in the sim; on the car a spidev or ttyTHS device, not wired yet).

## What changes on the current car (the Teensy, no links)

Nothing in how its commands are taken: with no link attached every stream is on CAN from its first
frame and every frame goes to its receiver as before. Two things are new:
- The Pi's commands (0x010, 0x011) are taken as standard 11-bit frames only, as the stack's always
  were: an extended frame with the same number is no longer a Pi command.
- `vcu_command_links` (0x0D1) goes out on the DAQ bus at 10 Hz (its sources reading CAN, its links
  down), one more frame in a second.

`DV_COMMANDS_CAN_BACKUP false` on a build without the Orin's link would drop every `dv_*` frame,
so it's a compile error unless the build says it has the links (`VCU_ONBOARD_LINKS`).

## Hardware: what's real and what's stubbed

- **Real, tested natively:** the packets (`ksu_link.hpp`, `protocols/can` `nix build .#codec-test`),
  the arbitration and the VCU's receive and reply paths (`command_links.hpp`), and the MCU's ends
  between the DMA and the VCU (`link_ports.hpp`: `SpiSlavePort`, triple-buffered TX blocks handed
  to the DMA at the end of each exchange, idle blocks kept out of its ring; `UartPort`, RX bursts
  from a circular DMA, a COBS transmit through the board's DMA function, none started until the
  last is done, `on_tx_done()`). The ISR and the loop share atomics only (release/acquire on the
  ring's indices and the armed block); packets a full ring drops are counted (`vcu_link_dropped`).
- **Not written yet:** the STM32H7's register and DMA set-up that calls into them. The VCU still
  builds for the Teensy 4.1 (the current car, no links). For the board:
  - SPI1 as a slave, mode 0, 8-bit, hardware NSS input; RX and TX DMA (through the DMAMUX) of 128
    bytes, re-armed in the end-of-transfer interrupt with the block `SpiSlavePort::on_exchange()`
    returns. Pins as the board session gave them (tq #582 note, from sheet 04_2: `CM5_SPI_CS` PA15,
    `CM5_SPI_MISO` PB4 through U805's Ioff buffer, `CM5_SPI_MOSI` PD7, `CM5_SPI_SCK` PG11; all four
    are SPI1 on AF5). The four `CM5_SPI_*` labels are on 04_2; the pin-to-net mapping wasn't
    re-checked from the binary SchDoc.
  - The Orin's UART: instance, pins and baud TBD (#581, after #576 frees pins). Circular RX DMA with
    the idle-line interrupt into `UartPort::on_rx_bytes()`, TX DMA from `UartPort`'s buffer. At
    1.8 V on the Orin's side through an Ioff level shifter, plus an attention GPIO and a spare.

## In the sim

`big-sim` gives the SIL VCU both links by default (`--no-links` for CAN only): the SIL listens on
two Unix sockets (`vcu-sil --link-cm5 PATH --link-orin PATH`) carrying the very bytes the wire
would, SPI's blocks and the UART's COBS packets. On the sim's clock (`--fast`) each link's packets
are counted like a bus's frames (`link_cm5=N`, `link_orin=N` in the ticks and acks), so each step
sees exactly the packets sent before it and runs stay deterministic.

The faults (`big-sim --mission NAME --fault F[@SEC]`, SEC into Driving, default 2):

| Fault | What the stack does | Expected |
|---|---|---|
| `link-dead` | stops its UART | the VCU takes its commands off CAN within the bound; the run passes as it would |
| `link-garbage` | breaks every packet's CRC | the same: bad packets are counted, CAN takes over |
| `link-frozen` | repeats its last packet, valid in every way | the same: a counter that stands still isn't delivering |
| `can-dead` | stops its CAN mirror | nothing changes: the stream stays on the link |
| `links-dead` | stops both | a silent stack: Emergency, reason stack silent, the EBS within 200 ms |

big-sim checks the VCU's log for the switch (or its absence, for `can-dead`).
