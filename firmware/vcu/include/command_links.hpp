#pragma once
// The modules' command streams, on-board first, CAN as the backup (#582,
// docs/onboard-link.md).
//
// The vehicle computer's modules (the CM5, the Orin) and the MCU are on one
// board. Each module sends its commands to the MCU over an on-board link (the
// CM5's SPI, the Orin's UART) and the same frames, the same bytes, on the DAQ
// bus. The frames are the CAN codec's, with their own counter and CRC-8; a
// link only carries them (protocols/can codec/ksu_link.hpp).
//
// Each command stream (one message ID) is taken from one source at a time:
// - A frame counts only if its receiver would take it: the right length, its
//   CRC, no stray bits, and a counter newer than the last one admitted from
//   either source. A frozen or replayed frame, a duplicate, or the other
//   path's copy of a frame already admitted is dropped, and doesn't count as
//   that source delivering. So the receiver's counter check sees one sequence.
// - The stream starts on the on-board link (at power-up CAN waits failover_ms
//   for it). With no on-board link at all (a VCU built without one, the
//   current car), it is on CAN from the first frame, every frame as before.
// - It stays where it is while that source delivers. It moves to the other
//   only once its own has delivered nothing for failover_ms (1.5 periods) and
//   the other delivers a newer frame. The module sends the same sealed frame
//   on both, so the first after a switch carries on the sequence.
// - It doesn't go back while the new one delivers: a link that comes and goes
//   can't make the stream alternate. A stream quiet everywhere for its
//   stale_after has ended (its receiver already treats it as gone); its next
//   frame, from either source, starts it afresh.
// - Every switch is counted, logged, and reported (vcu_command_links).
// The receivers' checks and timeouts (the Pi supervisor's, the driverless
// system's) don't change: a dead module still means local control or the EBS,
// whatever path it died on.
#include <stddef.h>
#include <stdint.h>

#include <ksu_can.hpp>
#include <ksu_link.hpp>

#include "parameters.hpp"

// The stack's commands on-board only needs an on-board link to carry them: a
// build without one would drop every dv_* frame
#if !DV_COMMANDS_CAN_BACKUP && !defined(VCU_ONBOARD_LINKS)
#error "DV_COMMANDS_CAN_BACKUP false needs the Orin's link (VCU_ONBOARD_LINKS)"
#endif

namespace links {

enum Module : uint8_t { CM5 = 0, ORIN = 1 };
constexpr size_t MODULES = 2;
inline const char *module_name(Module m) { return m == CM5 ? "cm5" : "orin"; }

// vcu_command_links' choices
enum Source : uint8_t { NONE = 0, ONBOARD = 1, CAN = 2 };
inline const char *source_name(Source s) {
  return s == ONBOARD ? "on-board" : s == CAN ? "CAN" : "none";
}

enum Stream : uint8_t { PI_CEILING = 0, PI_MOTORS = 1, DV_DRIVE = 2, DV_REGEN = 3 };
constexpr size_t STREAMS = 4;

// The stream a frame ID is, or -1 for any other frame
inline int stream_of(uint32_t id) {
  namespace c = ksu::can;
  switch (id) {
  case c::pi_torque_command::kId: return PI_CEILING;
  case c::pi_motor_torque_command::kId: return PI_MOTORS;
  case c::dv_drive_command::kId: return DV_DRIVE;
  case c::dv_regen_command::kId: return DV_REGEN;
  default: return -1;
  }
}
inline const char *stream_name(Stream s) {
  static const char *const names[STREAMS] = {
      "pi_torque_command", "pi_motor_torque_command", "dv_drive_command",
      "dv_regen_command"};
  return names[s];
}
// Which module's link a stream comes over: the controls (the Pi's role) on
// the CM5, the autonomy stack on the Orin
inline Module module_of(Stream s) {
  return s == PI_CEILING || s == PI_MOTORS ? CM5 : ORIN;
}

// The jitter a frame may arrive with, either path, that the failover still
// absorbs before the receiver's timeout
constexpr uint16_t FAILOVER_JITTER_MS = 4;

// A source is quiet after 1.5 of the message's periods without a frame it
// counts. The switch comes with the other source's next frame, a period
// later at most, plus jitter: within stale_after, so the receiver never sees
// the stream go stale. Not one period: a frame a millisecond late on the
// link would then hand the stream to CAN's copy of it (docs/onboard-link.md)
template <class M> constexpr uint16_t failover_ms() {
  static_assert(M::kEveryMs > 0 && M::kStaleAfterMs > 0,
                "a command stream has a rate and a timeout");
  static_assert(M::kEveryMs + M::kEveryMs / 2 + M::kEveryMs +
                        FAILOVER_JITTER_MS <=
                    M::kStaleAfterMs,
                "the failover, the next frame and the jitter must fit in "
                "stale_after");
  return uint16_t(M::kEveryMs + M::kEveryMs / 2);
}

// What a frame is worth before its receiver sees it: whether the receiver
// would take its layout (length, CRC, no stray bits), and its counter
struct Check {
  bool ok = false;
  uint8_t counter = 0;
};
namespace detail {
template <class M> Check check(const uint8_t *d, uint8_t len) {
  namespace c = ksu::can;
  Check r;
  r.ok = len == M::kLength && c::crc_ok<M>(d, len) &&
         c::unused_bits_clear<M>(d, len);
  if (r.ok)
    r.counter = c::counter_of<M>(d, len);
  return r;
}
template <class M> constexpr uint8_t counter_mask() {
  return uint8_t(ksu::can::detail::mask(M::kSignals[M::kCounterSignal].length));
}
} // namespace detail
inline Check check(Stream s, const uint8_t *d, uint8_t len) {
  namespace c = ksu::can;
  switch (s) {
  case PI_CEILING: return detail::check<c::pi_torque_command>(d, len);
  case PI_MOTORS: return detail::check<c::pi_motor_torque_command>(d, len);
  case DV_DRIVE: return detail::check<c::dv_drive_command>(d, len);
  case DV_REGEN: return detail::check<c::dv_regen_command>(d, len);
  }
  return {};
}

// One command stream's choice of source
class Arbiter {
public:
  // counter_mask: the frames' counter's (a newer one is 1 to half of it on)
  Arbiter(uint16_t failover_ms, uint16_t ended_ms, uint8_t counter_mask)
      : failover(failover_ms), ended(ended_ms), mask(counter_mask) {}

  // Whether there's an on-board link to prefer (else CAN from the first
  // frame), and whether CAN may carry the stream at all
  void configure(bool onboard_link, bool can_allowed) {
    onboard = onboard_link;
    can_ok = can_allowed;
  }

  // A frame of the stream arrived from `src` at now, as check() found it.
  // Whether it goes on to the stream's receiver
  bool admit(Source src, const Check &c, uint32_t now) {
    if (src == CAN && !can_ok)
      return false;
    if (!onboard && src == CAN) {
      // No link for this stream: CAN is all there is, every frame to the
      // receiver as before, to fault on if it's bad
      if (c.ok) {
        heard[CAN] = true;
        last_ms[CAN] = now;
        if (current != CAN)
          take(CAN, now);
      }
      return true;
    }
    if (current != NONE && now - last_ms[current] > ended) {
      // The stream ended where it was: the next counter starts it afresh
      previous = current;
      current = NONE;
      has_counter = false;
    }
    if (!c.ok) {
      if (rejected_ < 255)
        rejected_++;
      return false;
    }
    if (has_counter) {
      const uint8_t ahead = uint8_t((c.counter - counter) & mask);
      if (ahead == 0 || ahead > mask / 2)
        return false; // a duplicate, a replay or the other path's late copy
    }
    heard[src] = true;
    last_ms[src] = now;
    if (current == NONE) {
      // At power-up only, CAN gives the link failover_ms to speak first
      if (src == CAN && !started) {
        if (!waiting) {
          waiting = true;
          waiting_since = now;
        }
        if (now - waiting_since < failover)
          return false;
      }
    } else if (current != src && !quiet(current, now)) {
      return false; // the one in use is delivering: never mixed
    }
    if (current != src)
      take(src, now);
    counter = c.counter;
    has_counter = true;
    return true;
  }

  Source source() const { return current; }
  uint8_t switches() const { return switched; }
  // Frames turned down for their layout (length, CRC, stray bits)
  uint8_t rejected() const { return rejected_; }
  // The last change of source: from, to (NONE to something is the stream
  // starting), and when; seq counts them
  struct Change {
    Source from = NONE, to = NONE;
    uint32_t at_ms = 0;
    uint32_t seq = 0;
  };
  const Change &last_change() const { return change; }

private:
  bool quiet(Source s, uint32_t now) const {
    return !heard[s] || now - last_ms[s] > failover;
  }
  void take(Source to, uint32_t now) {
    const Source from = current != NONE ? current : previous;
    if (from != NONE && from != to && switched < 255)
      switched++;
    change = {current, to, now, change.seq + 1};
    current = to;
    previous = to;
    waiting = false;
    started = true;
  }

  uint16_t failover, ended;
  uint8_t mask;
  bool onboard = false, can_ok = true;
  Source current = NONE, previous = NONE;
  bool heard[3] = {};
  uint32_t last_ms[3] = {};
  bool started = false, waiting = false;
  uint32_t waiting_since = 0;
  bool has_counter = false;
  uint8_t counter = 0; // the last admitted, either source
  uint8_t switched = 0, rejected_ = 0;
  Change change;
};

// The MCU's end of an on-board link: its transport (an SPI slave, a UART),
// for the VCU to read packets from and hand its replies to. On the board it's
// the HAL's (link_ports.hpp, docs/onboard-link.md "Hardware"); in the SIL a
// socket
class Port {
public:
  virtual ~Port() = default;
  // The next packet that's come in, if any: true with its status (OK, or why
  // it was turned down)
  virtual bool receive(ksu::link::Status &status, ksu::link::Packet &out) = 0;
  // The VCU's replies since the last: SPI arms them for the next exchange,
  // a UART sends them now
  virtual void send(const ksu::link::Builder &replies) = 0;
  // Packets it had no room for (saturating)
  virtual uint8_t dropped() const { return 0; }
};

// Every stream's arbiter, the links' health, and the replies for each link
class CommandLinks {
public:
  CommandLinks()
      : arb{make<ksu::can::pi_torque_command>(),
            make<ksu::can::pi_motor_torque_command>(),
            make<ksu::can::dv_drive_command>(),
            make<ksu::can::dv_regen_command>()} {
    configure();
  }

  // The module's link, or none. A stream whose module has no link is on
  // CAN from its first frame, as before the links
  void attach(Module m, Port *p) {
    port[m] = p;
    configure();
  }
  bool attached(Module m) const { return port[m] != nullptr; }

  // Every packet waiting on the links: each command frame in them, to
  // deliver(stream, frame) if its arbiter takes it
  template <class F> void receive(uint32_t now, F &&deliver) {
    for (size_t m = 0; m < MODULES; m++) {
      if (port[m] == nullptr)
        continue;
      ksu::link::Status s;
      while (port[m]->receive(s, packet)) {
        stats[m].count(s, packet);
        if (s == ksu::link::Status::IDLE)
          continue;
        if (s != ksu::link::Status::OK) {
          if (bad[m] < 255)
            bad[m]++;
          continue;
        }
        heard[m] = true;
        heard_ms[m] = now;
        for (size_t i = 0; i < packet.count; i++) {
          const ksu::link::Frame &f = packet.frames[i];
          const int st = stream_of(f.id);
          if (st < 0)
            continue; // nothing else is taken over a link
          if (module_of(Stream(st)) != Module(m)) {
            if (misrouted < 255)
              misrouted++;
            continue;
          }
          if (admit(Stream(st), ONBOARD, f.data, f.len, now))
            deliver(Stream(st), f.data, f.len);
        }
      }
    }
  }

  // A command frame from the DAQ bus: whether it goes on to its receiver
  bool admit_can(Stream s, const uint8_t *d, uint8_t len, uint32_t now) {
    return admit(s, CAN, d, len, now);
  }

  // A frame the VCU sent on the DAQ bus: a copy for the links that want it
  void reply(uint32_t id, const uint8_t *d, uint8_t len) {
    namespace c = ksu::can;
    const bool cm5 = id == c::vcu_pi_status::kId ||
                     id == c::vcu_command_links::kId;
    const bool orin = id == c::vcu_dv_status::kId ||
                      id == c::vcu_motor_torque_commands::kId ||
                      id == c::vcu_command_links::kId;
    if (cm5 && port[CM5] != nullptr)
      replies[CM5].add(uint16_t(id), d, len);
    if (orin && port[ORIN] != nullptr)
      replies[ORIN].add(uint16_t(id), d, len);
  }
  // The replies so far out on each link (each pass of the loop)
  void flush() {
    for (size_t m = 0; m < MODULES; m++) {
      if (port[m] == nullptr)
        continue;
      port[m]->send(replies[m]);
      replies[m].clear();
    }
  }

  const Arbiter &arbiter(Stream s) const { return arb[s]; }
  // A good packet from the module within LINK_UP_MS
  bool up(Module m, uint32_t now) const {
    return heard[m] && now - heard_ms[m] <= LINK_UP_MS;
  }
  uint8_t bad_packets(Module m) const { return bad[m]; }
  uint8_t misrouted_frames() const { return misrouted; }
  const ksu::link::Stats &link_stats(Module m) const { return stats[m]; }
  uint8_t switches() const { return sum([](const Arbiter &a) { return a.switches(); }); }
  // Command frames turned down for their layout, any stream
  uint8_t rejected_frames() const { return sum([](const Arbiter &a) { return a.rejected(); }); }
  // Packets the links' ports had no room for
  uint8_t dropped_packets() const {
    unsigned n = 0;
    for (const Port *p : port)
      n += p != nullptr ? p->dropped() : 0;
    return uint8_t(n > 255 ? 255 : n);
  }

  static constexpr uint32_t LINK_UP_MS = 50;

private:
  template <class M> static Arbiter make() {
    return Arbiter(failover_ms<M>(), M::kStaleAfterMs, detail::counter_mask<M>());
  }
  template <class G> uint8_t sum(G &&get) const {
    unsigned n = 0;
    for (const Arbiter &a : arb)
      n += get(a);
    return uint8_t(n > 255 ? 255 : n);
  }
  void configure() {
    for (size_t s = 0; s < STREAMS; s++) {
      const bool dv = s == DV_DRIVE || s == DV_REGEN;
      arb[s].configure(port[module_of(Stream(s))] != nullptr,
                       !dv || DV_COMMANDS_CAN_BACKUP);
    }
  }
  bool admit(Stream s, Source src, const uint8_t *d, uint8_t len,
             uint32_t now) {
    return arb[s].admit(src, check(s, d, len), now);
  }

  Arbiter arb[STREAMS];
  Port *port[MODULES] = {};
  ksu::link::Builder replies[MODULES];
  ksu::link::Packet packet;
  ksu::link::Stats stats[MODULES];
  bool heard[MODULES] = {};
  uint32_t heard_ms[MODULES] = {};
  uint8_t bad[MODULES] = {};
  uint8_t misrouted = 0;
};

} // namespace links
