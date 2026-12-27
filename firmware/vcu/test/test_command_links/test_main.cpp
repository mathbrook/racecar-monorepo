// The modules' command streams on the on-board links, CAN their backup
// (command_links.hpp, docs/onboard-link.md, #582): the arbiter's rules on
// their own, then through the whole firmware with the stack on a link.
#include <sim_test_main.hpp>

#include <command_links.hpp>
#include <link_ports.hpp>
#include <driverless.hpp>
#include <sim_car.hpp>

#include <cstring>
#include <deque>
#include <vector>

using links::Arbiter;
using links::CAN;
using links::Check;
using links::NONE;
using links::ONBOARD;
using M = ksu::can::dv_drive_command;

namespace {

constexpr uint16_t FAILOVER = links::failover_ms<M>();

Arbiter dv_arbiter(bool onboard = true, bool can_ok = true) {
  Arbiter a(FAILOVER, M::kStaleAfterMs, 0x0F);
  a.configure(onboard, can_ok);
  return a;
}

Check good(uint8_t counter) { return {true, uint8_t(counter & 0x0F)}; }
const Check BAD{false, 0};

// A module sending one stream on both paths, the same sealed frame on each,
// every 10 ms, into an Rx through the arbiter. `frozen`: the link repeats
// its last frame instead; `can_first`: CAN's copy lands first; `late_ms`:
// the link's copy lands this much later than CAN's
struct Module {
  ksu::can::Tx<M> tx;
  ksu::can::Rx<M> rx;
  Arbiter arb = dv_arbiter();
  bool onboard = true, can = true, frozen = false;
  uint32_t late_ms = 0;
  uint32_t now = 0;
  bool always_valid = true; // valid() never dropped once it was
  bool was_valid = false;
  uint8_t last[8] = {}, late[8] = {};
  bool late_pending = false;
  uint32_t late_at = 0;

  void offer(links::Source src, const uint8_t *d) {
    if (arb.admit(src, links::check(links::DV_DRIVE, d, 8), now))
      rx.on_frame(d, 8, now);
  }
  void run(uint32_t ms) {
    for (uint32_t end = now + ms; now < end; now++) {
      if (late_pending && now >= late_at) {
        late_pending = false;
        offer(ONBOARD, late);
      }
      if (now % 10 == 0) {
        uint8_t d[8];
        tx.encode(d);
        if (onboard) {
          const uint8_t *on = frozen ? last : d;
          if (late_ms == 0) {
            offer(ONBOARD, on);
          } else {
            memcpy(late, on, 8);
            late_pending = true;
            late_at = now + late_ms;
          }
        }
        if (can)
          offer(CAN, d);
        if (!frozen)
          memcpy(last, d, 8);
      }
      const bool v = rx.valid(now);
      if (was_valid && !v)
        always_valid = false;
      was_valid = was_valid || v;
    }
  }
};

} // namespace

TEST_CASE("the failover bound fits in each command's stale_after, with jitter") {
  CHECK(links::failover_ms<ksu::can::pi_torque_command>() == 15);
  CHECK(links::failover_ms<ksu::can::dv_drive_command>() == 15);
  // 15 ms quiet, the next CAN frame (10 ms) and the jitter allowance: 29 ms
  CHECK(FAILOVER + M::kEveryMs + links::FAILOVER_JITTER_MS <=
        ksu::can::pi_torque_command::kStaleAfterMs);
}

TEST_CASE("check(): what the receiver would take") {
  uint8_t d[8];
  ksu::can::Tx<M> tx;
  tx.set_counter(5);
  tx.encode(d);
  const Check c = links::check(links::DV_DRIVE, d, 8);
  CHECK(c.ok);
  CHECK(c.counter == 5);
  CHECK_FALSE(links::check(links::DV_DRIVE, d, 7).ok); // short
  d[0] ^= 1;
  CHECK_FALSE(links::check(links::DV_DRIVE, d, 8).ok); // CRC
}

TEST_CASE("with no on-board link a stream is on CAN from its first frame, "
          "every frame as before") {
  Arbiter a = dv_arbiter(false);
  CHECK(a.admit(CAN, good(0), 0));
  CHECK(a.source() == CAN);
  CHECK(a.admit(CAN, BAD, 10)); // a bad one goes on, to be counted
  CHECK(a.admit(CAN, good(0), 20)); // a repeat too: the receiver judges it
  CHECK(a.switches() == 0);
}

TEST_CASE("on-board first; CAN's copies dropped while it delivers") {
  Module m;
  m.run(1000);
  CHECK(m.arb.source() == ONBOARD);
  CHECK(m.arb.switches() == 0);
  CHECK(m.rx.valid(m.now));
  CHECK(m.rx.bad_frames() == 0); // never mixed: the counter saw one sequence
}

TEST_CASE("the link a few ms behind CAN: still on-board, CAN's copy first is "
          "no switch") {
  Module m;
  m.late_ms = 3;
  m.run(1000);
  CHECK(m.arb.source() == ONBOARD);
  CHECK(m.arb.switches() == 0);
  CHECK(m.rx.bad_frames() == 0);
}

TEST_CASE("the link dies: CAN within the bound, and the stream never stale") {
  Module m;
  m.run(500);
  m.onboard = false;
  const uint32_t died = m.now;
  m.run(100);
  CHECK(m.arb.source() == CAN);
  CHECK(m.arb.switches() == 1);
  CHECK(m.arb.last_change().from == ONBOARD);
  CHECK(m.arb.last_change().at_ms - died <= FAILOVER + M::kEveryMs);
  // The CAN frame after the switch carried on the counter's sequence
  CHECK(m.rx.bad_frames() == 0);
  CHECK(m.always_valid);

  SUBCASE("it comes back: the stream stays on CAN, no alternating") {
    m.onboard = true;
    m.run(1000);
    CHECK(m.arb.source() == CAN);
    CHECK(m.arb.switches() == 1);
    CHECK(m.always_valid);
  }
  SUBCASE("then CAN dies with the link back: on-board again, one more switch") {
    m.onboard = true;
    m.run(100);
    m.can = false;
    m.run(100);
    CHECK(m.arb.source() == ONBOARD);
    CHECK(m.arb.switches() == 2);
    CHECK(m.always_valid);
    CHECK(m.rx.bad_frames() == 0);
  }
}

TEST_CASE("the link freezes on one valid frame: not delivering, CAN takes "
          "over") {
  Module m;
  m.run(500);
  m.frozen = true;
  m.run(200);
  CHECK(m.arb.source() == CAN);
  CHECK(m.arb.switches() == 1);
  CHECK(m.rx.bad_frames() == 0); // the repeats never reached the receiver
  CHECK(m.always_valid);
}

TEST_CASE("a late copy from the link after a switch back is dropped, not a "
          "counter fault") {
  Arbiter a = dv_arbiter();
  CHECK(a.admit(ONBOARD, good(1), 0));
  CHECK(a.admit(ONBOARD, good(2), 10));
  // The link stalls; CAN takes over with 4, 5
  CHECK_FALSE(a.admit(CAN, good(3), 20));
  CHECK(a.admit(CAN, good(4), 30));
  CHECK(a.source() == CAN);
  CHECK(a.admit(CAN, good(5), 40));
  // The link's queue drains after the stall: all old, none admitted, and
  // none counts as the link delivering
  CHECK_FALSE(a.admit(ONBOARD, good(3), 41));
  CHECK_FALSE(a.admit(ONBOARD, good(4), 41));
  CHECK_FALSE(a.admit(ONBOARD, good(5), 41));
  // CAN dies; the link's next newer frame takes it back
  CHECK(a.admit(ONBOARD, good(6), 60));
  CHECK(a.source() == ONBOARD);
  CHECK_FALSE(a.admit(CAN, good(6), 61)); // CAN's late copy: dropped
}

TEST_CASE("CAN dead, on-board fine: nothing changes") {
  Module m;
  m.can = false;
  m.run(1000);
  CHECK(m.arb.source() == ONBOARD);
  CHECK(m.arb.switches() == 0);
  CHECK(m.always_valid);
}

TEST_CASE("both dead: the stream goes stale, as it always did") {
  Module m;
  m.run(500);
  m.onboard = m.can = false;
  m.run(M::kStaleAfterMs + 1);
  CHECK_FALSE(m.rx.valid(m.now));

  SUBCASE("a stream that ended takes the first source back at once") {
    m.can = true;
    m.run(10);
    CHECK(m.arb.source() == CAN); // no wait after a restart
    CHECK(m.arb.switches() == 1);
  }
}

TEST_CASE("at power-up CAN waits failover_ms for the link") {
  Arbiter a = dv_arbiter();
  CHECK_FALSE(a.admit(CAN, good(0), 0));
  CHECK_FALSE(a.admit(CAN, good(1), 10));
  CHECK(a.admit(ONBOARD, good(1), 12)); // the link spoke in time
  CHECK(a.source() == ONBOARD);

  Arbiter b = dv_arbiter();
  CHECK_FALSE(b.admit(CAN, good(0), 0));
  CHECK_FALSE(b.admit(CAN, good(1), 10));
  CHECK(b.admit(CAN, good(2), 20)); // it didn't
  CHECK(b.source() == CAN);
  CHECK(b.switches() == 0); // starting isn't a switch
}

TEST_CASE("bad frames are dropped and counted, from either source") {
  Arbiter a = dv_arbiter();
  CHECK(a.admit(ONBOARD, good(0), 0));
  CHECK_FALSE(a.admit(CAN, BAD, 1));
  CHECK_FALSE(a.admit(ONBOARD, BAD, 10));
  CHECK_FALSE(a.admit(ONBOARD, BAD, 20));
  CHECK(a.rejected() == 3);
  // Bad frames on-board aren't hearing from it: CAN takes over
  CHECK(a.admit(CAN, good(3), 26));
  CHECK(a.source() == CAN);
}

TEST_CASE("CAN not allowed for a stream: on-board only") {
  Arbiter a = dv_arbiter(true, false);
  CHECK(a.admit(ONBOARD, good(0), 0));
  CHECK_FALSE(a.admit(CAN, good(1), 100));
  CHECK(a.source() == ONBOARD);
}

// --- Through the firmware -------------------------------------------------

namespace {

// The MCU's end of a UART, in memory: the stack's bytes in, the VCU's out,
// both through the real packets
struct FakeUart : links::Port {
  std::deque<uint8_t> in;
  ksu::link::UartReader reader;
  std::vector<ksu::link::Packet> replies;

  bool receive(ksu::link::Status &s, ksu::link::Packet &out) override {
    while (!in.empty()) {
      const uint8_t b = in.front();
      in.pop_front();
      if (reader.feed(b, s, out))
        return true;
    }
    return false;
  }
  void send(const ksu::link::Builder &b) override {
    if (b.empty())
      return;
    uint8_t wire[ksu::link::kMaxUart];
    const size_t n = ksu::link::uart_packet(b, 0, wire);
    ksu::link::UartReader r;
    ksu::link::Status s;
    ksu::link::Packet p;
    for (size_t i = 0; i < n; i++)
      if (r.feed(wire[i], s, p) && s == ksu::link::Status::OK)
        replies.push_back(p);
  }
  void put(const uint8_t *d, size_t n) { in.insert(in.end(), d, d + n); }
};

// The stack on the Orin: dv_drive_command on its link and on CAN, the
// same frame
struct LinkedStack {
  ksu::can::Tx<ksu::can::dv_drive_command> tx;
  FakeUart uart;
  bool link = true, can = true, garbage = false;
  double torque_nm = 0;
  uint8_t seq = 0;

  void send() {
    tx.msg.dv_torque_request = torque_nm;
    can_message m;
    m.id = ksu::can::dv_drive_command::kId;
    m.length = tx.encode(m.buf.byte);
    if (link) {
      ksu::link::Builder b;
      b.add(uint16_t(m.id), m.buf.byte, m.length);
      uint8_t wire[ksu::link::kMaxUart];
      const size_t n = ksu::link::uart_packet(b, seq++, wire);
      if (garbage)
        wire[3] ^= 0x40; // a corrupted byte: the packet's CRC fails
      uart.put(wire, n);
    }
    if (can)
      sim::bus(TEENSY_CAN3).inject(m);
  }
  void run(sim::Car &car, uint32_t ms) {
    for (uint32_t i = 0; i < ms; i++) {
      if (sim::now() % 10 == 0) {
        send();
        car.vectornav(0, 0, 0);
      }
      car.run_for(1);
    }
  }
};

void stage_and_drive(sim::Car &car, LinkedStack &stack) {
  car.drive_to_ts_active();
  auto &hw = car.vcu.dv_hardware;
  hw.mission = dv::Mission::ACCELERATION;
  hw.dsms_on = true;
  hw.ebs = dv::Ebs::ARMED;
  hw.dsb_ok = true;
  hw.brakes_engaged = true;
  hw.steering_ok = true;
  stack.run(car, 200 + dv::READY_BEFORE_GO_MS);
  hw.go = true;
  stack.run(car, 50);
  hw.go = false;
  stack.run(car, RTD_BUZZER_DURATION_MS + 200 + dv::DRIVING_HOLD_MS);
}

ksu::can::vcu_command_links links_status() {
  ksu::can::vcu_command_links m;
  REQUIRE(sim::last_sent(sim::bus(TEENSY_CAN3), &m));
  return m;
}

int dv_state() {
  ksu::can::vcu_dv_status m;
  REQUIRE(sim::last_sent(sim::bus(TEENSY_CAN3), &m));
  return m.vcu_dv_state;
}

} // namespace

TEST_CASE("the stack on the Orin's link drives; the link dies mid-run and "
          "CAN carries on with no Emergency") {
  sim::Car car;
  LinkedStack stack;
  car.vcu.links.attach(links::ORIN, &stack.uart);
  stage_and_drive(car, stack);
  REQUIRE(dv_state() == int(dv::Status::DRIVING));
  CHECK(car.vcu.links.arbiter(links::DV_DRIVE).source() == ONBOARD);
  CHECK(links_status().vcu_link_orin_up);
  // The VCU's replies on the link: the status the stack reads
  bool heard_status = false;
  for (const auto &p : stack.uart.replies)
    for (size_t i = 0; i < p.count; i++)
      heard_status |= p.frames[i].id == ksu::can::vcu_dv_status::kId;
  CHECK(heard_status);

  SUBCASE("link dead: CAN, still Driving") {
    stack.link = false;
    stack.run(car, 1000);
    CHECK(dv_state() == int(dv::Status::DRIVING));
    CHECK(car.vcu.links.arbiter(links::DV_DRIVE).source() == CAN);
    const auto s = links_status();
    CHECK(s.vcu_link_dv_drive_source == CAN);
    CHECK(s.vcu_link_switches == 1);
    CHECK_FALSE(s.vcu_link_orin_up);
  }
  SUBCASE("garbage on the link: turned down, counted, CAN carries on") {
    stack.garbage = true;
    stack.run(car, 1000);
    CHECK(dv_state() == int(dv::Status::DRIVING));
    CHECK(car.vcu.links.arbiter(links::DV_DRIVE).source() == CAN);
    CHECK(links_status().vcu_link_orin_bad > 0);
  }
  SUBCASE("CAN dead, the link fine: nothing changes") {
    stack.can = false;
    stack.run(car, 1000);
    CHECK(dv_state() == int(dv::Status::DRIVING));
    CHECK(car.vcu.links.arbiter(links::DV_DRIVE).source() == ONBOARD);
    CHECK(links_status().vcu_link_switches == 0);
  }
  SUBCASE("both dead: the stack is silent, Emergency") {
    stack.link = stack.can = false;
    stack.run(car, ksu::can::dv_drive_command::kStaleAfterMs + 20);
    ksu::can::vcu_dv_status m;
    REQUIRE(sim::last_sent(sim::bus(TEENSY_CAN3), &m));
    CHECK_FALSE(m.vcu_dv_relay_closed); // the VCU opens the circuit
    car.vcu.dv_hardware.ebs = dv::Ebs::ACTIVATED; // the EBS answers
    stack.run(car, 50);
    CHECK(dv_state() == int(dv::Status::EMERGENCY));
    REQUIRE(sim::last_sent(sim::bus(TEENSY_CAN3), &m));
    CHECK(m.vcu_dv_reason == int(dv::Reason::STACK_SILENT));
  }
}

TEST_CASE("a command on the other module's link is dropped and counted") {
  sim::Car car;
  LinkedStack stack;
  stack.can = false;
  // The stack's frames arriving on the CM5's link
  car.vcu.links.attach(links::CM5, &stack.uart);
  stack.run(car, 500);
  CHECK(car.vcu.links.misrouted_frames() > 0);
  CHECK(car.vcu.links.arbiter(links::DV_DRIVE).source() == NONE);
}

// --- The board's ends (link_ports.hpp), without the hardware -------------

TEST_CASE("SPI slave: the master's block in, the replies one exchange late") {
  links::SpiSlavePort port;
  uint8_t f[8];
  ksu::can::Tx<ksu::can::pi_torque_command> tx;
  const uint8_t n = tx.encode(f);
  ksu::link::Builder mosi;
  mosi.add(ksu::can::pi_torque_command::kId, f, n);
  uint8_t block[ksu::link::kSpiBlock];
  ksu::link::spi_block(mosi, 0, block);

  // Nothing to say yet: an empty packet goes back
  ksu::link::Packet p;
  CHECK(ksu::link::from_spi_block(port.on_exchange(block), p) ==
        ksu::link::Status::OK);
  CHECK(p.count == 0);
  ksu::link::Status s;
  REQUIRE(port.receive(s, p));
  CHECK(s == ksu::link::Status::OK);
  CHECK(p.frames[0].id == ksu::can::pi_torque_command::kId);

  // The loop's replies ride the next exchange, once
  ksu::link::Builder replies;
  const uint8_t status[8] = {1, 2, 3, 4, 5, 6, 7, 8};
  replies.add(ksu::can::vcu_pi_status::kId, status, 8);
  port.send(replies);
  replies.clear();
  replies.add(ksu::can::vcu_command_links::kId, status, 8);
  port.send(replies); // a newer one before the exchange: it wins
  CHECK(ksu::link::from_spi_block(port.on_exchange(block), p) ==
        ksu::link::Status::OK);
  REQUIRE(p.count == 1);
  CHECK(p.frames[0].id == ksu::can::vcu_command_links::kId);
  CHECK(ksu::link::from_spi_block(port.on_exchange(block), p) ==
        ksu::link::Status::OK);
  CHECK(p.count == 0);

  // A corrupted block is passed on as such, for the VCU to count
  block[4] ^= 0xFF;
  port.on_exchange(block);
  while (port.receive(s, p) && s == ksu::link::Status::OK) {
  }
  CHECK(s == ksu::link::Status::BAD_CRC);
}

namespace {
// The board's DMA, in memory: what it's sending reads straight from the
// port's buffer until it's done
const uint8_t *dma_src = nullptr;
size_t dma_n = 0;
bool fake_transmit(const uint8_t *d, size_t n, void *) {
  dma_src = d;
  dma_n = n;
  return true;
}
} // namespace

TEST_CASE("UART: bursts in, whole packets out; a busy transmit leaves the "
          "wire alone") {
  links::UartPort port(fake_transmit);
  uint8_t f[8];
  ksu::can::Tx<ksu::can::dv_drive_command> tx;
  ksu::link::Builder b;
  b.add(ksu::can::dv_drive_command::kId, f, tx.encode(f));
  uint8_t wire[ksu::link::kMaxUart];
  const size_t n = ksu::link::uart_packet(b, 3, wire);
  // In two bursts, split mid-packet
  port.on_rx_bytes(wire, n / 2);
  ksu::link::Status s;
  ksu::link::Packet p;
  CHECK_FALSE(port.receive(s, p));
  port.on_rx_bytes(wire + n / 2, n - n / 2);
  REQUIRE(port.receive(s, p));
  CHECK(s == ksu::link::Status::OK);
  CHECK(p.seq == 3);

  // The first packet out: what's on the wire decodes to it
  port.send(b);
  REQUIRE(dma_src != nullptr);
  const std::vector<uint8_t> first(dma_src, dma_src + dma_n);
  CHECK(first.back() == 0);
  // Another while the DMA is still sending: dropped, the bytes untouched
  ksu::link::Builder other;
  const uint8_t junk[8] = {9, 9, 9, 9, 9, 9, 9, 9};
  other.add(ksu::can::vcu_dv_status::kId, junk, 8);
  port.send(other);
  CHECK(port.busy() == 1);
  CHECK(std::vector<uint8_t>(dma_src, dma_src + dma_n) == first);
  ksu::link::UartReader r;
  bool whole = false;
  for (uint8_t byte : first)
    whole = r.feed(byte, s, p) || whole;
  CHECK(whole);
  CHECK(s == ksu::link::Status::OK);
  CHECK(p.frames[0].id == ksu::can::dv_drive_command::kId);
  // Done: the next one goes
  port.on_tx_done();
  port.send(other);
  CHECK(port.busy() == 1);
}

TEST_CASE("SPI: idle blocks take no room; a full ring counts its drops") {
  links::SpiSlavePort port;
  uint8_t idle[ksu::link::kSpiBlock] = {};
  for (int i = 0; i < 20; i++)
    port.on_exchange(idle);
  ksu::link::Status s;
  ksu::link::Packet p;
  CHECK_FALSE(port.receive(s, p));
  CHECK(port.dropped() == 0);
  uint8_t block[ksu::link::kSpiBlock];
  ksu::link::spi_block(ksu::link::Builder(), 0, block);
  for (int i = 0; i < 10; i++)
    port.on_exchange(block);
  CHECK(port.dropped() == 3); // 7 fit in a ring of 8
}
