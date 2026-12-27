// The VCU firmware as a Linux program, on SocketCAN.
//
// Runs the real control logic (the same sim::Car the tests use) in real time
// at 1 kHz, bridging its three buses to (virtual) CAN interfaces. Watch it
// with candump, flash it with tools/ota/flash.py.
//
//   tools/sil/setup_vcan.sh            # once, needs root
//   pio run -e sil
//   .pio/build/sil/program --healthy-ts
//   candump vcan_daq
//
// Other repos take it from the flake instead: nix build .#sil (or
// .#sil-4wd_dti), bin/vcu-sil, built without PlatformIO (nix/sil.nix).
//
// With --clock-fds IN OUT it runs on the big sim's clock in lockstep
// instead of the wall clock (the racecar repo's sim/AUTONOMY.md, "The
// clock"): a millisecond per tick read from IN, as fast as the sim goes.
// Only this harness steps differently; the firmware's logic is the same.
// Each tick says how many frames are on each bus so far, and the SIL reads
// exactly those before it ticks the VCU, in a canonical order (by ID), so
// a run is the same run each time. It answers on OUT when it's done.
//
// With --link-cm5 PATH / --link-orin PATH the modules' on-board links
// (docs/onboard-link.md) are Unix sockets it listens on: the CM5's SPI
// (fixed blocks, one each way per exchange) and the Orin's UART (COBS
// packets), carrying the bytes the wire would. On the clock each counts
// its packets as a bus counts frames (link_cm5=N, link_orin=N).
#include <command_links.hpp>
#include <sim_car.hpp>
#include <sim_inputs.hpp>

#include <algorithm>
#include <cerrno>
#include <cinttypes>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <fcntl.h>
#include <linux/can.h>
#include <linux/can/raw.h>
#include <net/if.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace {

volatile sig_atomic_t stop = 0;

class SocketCan {
public:
  explicit SocketCan(const std::string &ifname) : name(ifname) {
    fd = socket(PF_CAN, SOCK_RAW, CAN_RAW);
    if (fd < 0)
      die("socket");

    ifreq ifr{};
    strncpy(ifr.ifr_name, ifname.c_str(), IFNAMSIZ - 1);
    if (ioctl(fd, SIOCGIFINDEX, &ifr) < 0)
      die("no such interface (run tools/sil/setup_vcan.sh?)");

    sockaddr_can addr{};
    addr.can_family = AF_CAN;
    addr.can_ifindex = ifr.ifr_ifindex;
    if (bind(fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) < 0)
      die("bind");

    fcntl(fd, F_SETFL, O_NONBLOCK);
  }
  ~SocketCan() { close(fd); }

  // Everything waiting on the interface, into the VCU's RX queue
  void receive_into(sim::Bus &bus) {
    for (const auto &m : collect())
      bus.inject(m);
  }

  // ...or to the simulated driver and sensors
  void receive_into(sim::SimInputs &inputs, uint32_t now_ms) {
    for (const auto &m : collect())
      inputs.on_frame(m, now_ms);
  }

  // Lockstep: the next receive takes exactly the frames that make
  // `on_bus` on the interface (everyone's, less this socket's own), and
  // waits for them
  void expect(uint64_t on_bus) { expected = on_bus - sent; }
  uint64_t frames_sent() const { return sent; }
  const std::string &interface() const { return name; }

  // One frame of the SIL's own (sim_inputs.hpp's SIM_VCU_OUTPUTS): dropped
  // if the interface is busy, the next one's 10 ms behind
  void send_frame(uint32_t id, const uint8_t data[8]) {
    can_frame f{};
    f.can_id = id;
    f.can_dlc = 8;
    memcpy(f.data, data, 8);
    if (write(fd, &f, sizeof(f)) == sizeof(f))
      sent++;
    else if (errno != EAGAIN && errno != ENOBUFS)
      die("write");
  }

  // Everything the VCU sent this loop, out on the interface
  void send_from(sim::Bus &bus) {
    for (const auto &m : bus.tx)
      pending.push_back(m);
    bus.tx.clear();

    while (!pending.empty()) {
      const can_message &m = pending.front();
      can_frame f{};
      f.can_id = m.id | (m.is_extended ? CAN_EFF_FLAG : 0);
      f.can_dlc = m.length;
      memcpy(f.data, m.buf.byte, 8);
      if (write(fd, &f, sizeof(f)) != sizeof(f)) {
        if (errno == EAGAIN || errno == ENOBUFS)
          break; // queue full, try again next loop
        die("write");
      }
      sent++;
      pending.pop_front();
    }
    // Like a real controller, drop the oldest if we're hopelessly behind
    while (pending.size() > 4096)
      pending.pop_front();
  }

private:
  std::string name;
  int fd;
  std::deque<can_message> pending;
  uint64_t sent = 0, received = 0;
  int64_t expected = -1; // lockstep: frames to have received by the next collect

  // What's come in: everything waiting, or in lockstep exactly what's
  // expected, by ID (each ID's frames in their order)
  std::vector<can_message> collect() {
    std::vector<can_message> out;
    can_message m;
    if (expected < 0) {
      while (receive(&m))
        out.push_back(m);
      return out;
    }
    int waited_ms = 0;
    while (int64_t(received) < expected) {
      if (receive(&m)) {
        out.push_back(m);
        continue;
      }
      pollfd p{fd, POLLIN, 0};
      if (poll(&p, 1, 100) == 0 && (waited_ms += 100) >= 10000) {
        // Every later tick would be short of it too: the lockstep run
        // can't go on
        fprintf(stderr,
                "%s: the sim's clock can't go on: %" PRIu64 " of %" PRId64
                " frames received in 10 s\n",
                name.c_str(), received, expected);
        exit(3);
      }
    }
    expected = -1;
    std::stable_sort(out.begin(), out.end(),
                     [](const can_message &a, const can_message &b) {
                       return std::pair(a.is_extended, a.id) <
                              std::pair(b.is_extended, b.id);
                     });
    return out;
  }

  bool receive(can_message *m) {
    can_frame f;
    if (read(fd, &f, sizeof(f)) != sizeof(f))
      return false;
    received++;
    m->is_extended = f.can_id & CAN_EFF_FLAG;
    m->id = f.can_id & (m->is_extended ? CAN_EFF_MASK : CAN_SFF_MASK);
    m->length = f.can_dlc;
    memcpy(m->buf.byte, f.data, 8);
    return true;
  }

  [[noreturn]] void die(const char *what) {
    fprintf(stderr, "%s: %s: %s\n", name.c_str(), what, strerror(errno));
    exit(1);
  }
};

// The MCU's end of an on-board link: a Unix socket the module connects to,
// SPI's blocks or the UART's COBS packets on it (command_links.hpp's Port)
class SocketLink : public links::Port {
public:
  SocketLink(const std::string &path, bool spi, std::string link_name)
      : name(std::move(link_name)), spi(spi) {
    listener = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    if (listener < 0 || path.size() >= sizeof(addr.sun_path))
      die("socket");
    strncpy(addr.sun_path, path.c_str(), sizeof(addr.sun_path) - 1);
    unlink(path.c_str());
    if (bind(listener, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) < 0 ||
        listen(listener, 1) < 0)
      die("bind");
  }
  ~SocketLink() {
    if (conn >= 0)
      close(conn);
    close(listener);
  }

  // Lockstep: the next collect takes exactly the packets that make
  // `on_link` (both ends', less this end's own)
  void expect(uint64_t on_link) { expected = int64_t(on_link - sent); }
  uint64_t frames_sent() const { return sent; }
  const std::string &interface() const { return name; }

  // What's come in, into the queue for receive(): everything waiting, or in
  // lockstep exactly what's expected. SPI answers each block it's read with
  // the replies armed before it, as the slave's DMA would
  void collect() {
    int waited_ms = 0;
    for (;;) {
      take_bytes();
      if (expected < 0 || int64_t(received) >= expected)
        break;
      pollfd p{conn >= 0 ? conn : listener, POLLIN, 0};
      if (poll(&p, 1, 100) == 0 && (waited_ms += 100) >= 10000) {
        fprintf(stderr,
                "%s: the sim's clock can't go on: %" PRIu64 " of %" PRId64
                " packets received in 10 s\n",
                name.c_str(), received, expected);
        exit(3);
      }
      accept_module();
      read_bytes();
    }
    expected = -1;
  }

  bool receive(ksu::link::Status &status, ksu::link::Packet &out) override {
    if (queue.empty())
      return false;
    status = queue.front().first;
    out = queue.front().second;
    queue.pop_front();
    return true;
  }

  void send(const ksu::link::Builder &b) override {
    if (b.empty())
      return;
    uint8_t raw[ksu::link::kMaxPacket];
    const size_t n = b.packet(0, raw);
    if (spi) {
      // Armed for the next exchange: the latest of each frame
      ksu::link::Packet p;
      if (ksu::link::decode(raw, n, p) == ksu::link::Status::OK)
        for (size_t i = 0; i < p.count; i++)
          armed[p.frames[i].id] = p.frames[i];
      return;
    }
    if (conn < 0)
      return;
    uint8_t wire[ksu::link::kMaxUart];
    const size_t w = ksu::link::uart_packet(b, seq++, wire);
    write_all(wire, w);
  }

private:
  void accept_module() {
    if (conn >= 0)
      return;
    conn = accept4(listener, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
    if (conn >= 0)
      printf("%s: the module's connected\n", name.c_str());
  }
  void read_bytes() {
    if (conn < 0)
      return;
    uint8_t buf[4096];
    const ssize_t r = read(conn, buf, sizeof(buf));
    if (r > 0)
      in.insert(in.end(), buf, buf + r);
    else if (r == 0) {
      printf("%s: the module's gone\n", name.c_str());
      close(conn);
      conn = -1;
    }
  }
  // Bytes into packets, up to the expected count (what's past it is a
  // later step's)
  void take_bytes() {
    if (expected < 0) {
      accept_module();
      for (size_t before = SIZE_MAX; before != in.size();) {
        before = in.size();
        read_bytes();
      }
    }
    size_t i = 0;
    for (; i < in.size() && (expected < 0 || int64_t(received) < expected);
         i++) {
      const uint8_t byte = in[i];
      ksu::link::Status st;
      ksu::link::Packet p;
      if (spi) {
        block[fill++] = byte;
        if (fill < ksu::link::kSpiBlock)
          continue;
        fill = 0;
        received++;
        st = ksu::link::from_spi_block(block, p);
        queue.emplace_back(st, p);
        answer();
      } else if (uart.feed(byte, st, p)) {
        received++;
        queue.emplace_back(st, p);
      }
    }
    in.erase(in.begin(), in.begin() + ptrdiff_t(i));
  }
  // SPI: the slave's block for the exchange just done
  void answer() {
    ksu::link::Builder b;
    for (const auto &[id, f] : armed)
      b.add(id, f.data, f.len);
    armed.clear();
    uint8_t out[ksu::link::kSpiBlock];
    ksu::link::spi_block(b, seq++, out);
    write_all(out, sizeof(out));
  }
  void write_all(const uint8_t *d, size_t n) {
    for (size_t done = 0; conn >= 0 && done < n;) {
      const ssize_t w = ::send(conn, d + done, n - done, MSG_NOSIGNAL);
      if (w > 0) {
        done += size_t(w);
        continue;
      }
      if (w < 0 && (errno == EAGAIN || errno == EINTR)) {
        pollfd p{conn, POLLOUT, 0};
        poll(&p, 1, 100);
        continue;
      }
      close(conn);
      conn = -1;
      return;
    }
    if (conn >= 0)
      sent++;
  }
  [[noreturn]] void die(const char *what) {
    fprintf(stderr, "%s: %s: %s\n", name.c_str(), what, strerror(errno));
    exit(1);
  }

  std::string name;
  bool spi;
  int listener = -1, conn = -1;
  std::vector<uint8_t> in;
  uint8_t block[ksu::link::kSpiBlock] = {};
  size_t fill = 0;
  ksu::link::UartReader uart;
  std::deque<std::pair<ksu::link::Status, ksu::link::Packet>> queue;
  std::map<uint16_t, ksu::link::Frame> armed;
  uint8_t seq = 0;
  uint64_t sent = 0, received = 0;
  int64_t expected = -1;
};

uint32_t monotonic_ms() {
  timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return uint32_t(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

const char *state_name(state s) {
  switch (s) {
  case STARTUP: return "STARTUP";
  case TRACTIVE_SYSTEM_DISABLED: return "TRACTIVE_SYSTEM_DISABLED";
  case TRACTIVE_SYSTEM_ENERGIZED: return "TRACTIVE_SYSTEM_ENERGIZED";
  case TRACTIVE_SYSTEM_ENABLED: return "TRACTIVE_SYSTEM_ENABLED";
  case READY_TO_DRIVE: return "READY_TO_DRIVE";
  case TRACTIVE_SYSTEM_FAULT: return "TRACTIVE_SYSTEM_FAULT";
  }
  return "?";
}

void usage(const char *argv0) {
  fprintf(stderr,
          "usage: %s [--acc IF] [--inv IF] [--daq IF] [--driver IF]\n"
          "          [--healthy-ts] [--version HEX] [--verbose]\n"
          "          [--clock-fds IN OUT] [--link-cm5 PATH] [--link-orin PATH]\n"
          "\n"
          "  --acc/--inv/--daq  interfaces for the three buses\n"
          "                     (default vcan_acc, vcan_inv, vcan_daq)\n"
          "  --driver IF        take the pedals, steering and BSPD from\n"
          "                     sim_inputs.hpp's frames on IF (vcan_sim);\n"
          "                     without it they sit released\n"
          "  --healthy-ts       pretend to be a happy ACU and inverter, so\n"
          "                     the VCU energizes (and refuses OTA). Without\n"
          "                     it the SIL fakes nothing on CAN: every other\n"
          "                     board comes from the buses, as on the car\n"
          "  --version HEX      firmware version to report before any update\n"
          "  --verbose          echo the firmware's own log output\n"
          "  --clock-fds IN OUT step on the big sim's clock in lockstep, not\n"
          "                     the wall clock: says \"ready\" on OUT once its\n"
          "                     buses are open, then for each tick line on\n"
          "                     IN (STEP T_NS IF=N ...: the frames on each\n"
          "                     bus so far) reads those frames, steps a\n"
          "                     millisecond and answers STEP NEXT_NS IF=SENT\n"
          "                     (ksu_autonomy_clock_pipe runs it so)\n"
          "  --link-cm5 PATH    the CM5's on-board link (SPI blocks) on a\n"
          "                     Unix socket at PATH; --link-orin PATH the\n"
          "                     Orin's (UART, COBS). The commands come over\n"
          "                     them first, CAN their backup\n"
          "                     (docs/onboard-link.md)\n",
          argv0);
}

} // namespace

int main(int argc, char **argv) {
  std::string acc_if = "vcan_acc", inv_if = "vcan_inv", daq_if = "vcan_daq";
  std::string driver_if;
  bool healthy_ts = false, verbose = false;
  uint32_t version = 0x00000001;
  int clock_in = -1, clock_out = -1;
  std::string link_cm5, link_orin;

  for (int i = 1; i < argc; i++) {
    std::string a = argv[i];
    auto next = [&]() -> const char * {
      if (i + 1 >= argc) {
        usage(argv[0]);
        exit(2);
      }
      return argv[++i];
    };
    if (a == "--acc") acc_if = next();
    else if (a == "--inv") inv_if = next();
    else if (a == "--daq") daq_if = next();
    else if (a == "--driver") driver_if = next();
    else if (a == "--healthy-ts") healthy_ts = true;
    else if (a == "--version") version = strtoul(next(), nullptr, 16);
    else if (a == "--verbose") verbose = true;
    else if (a == "--link-cm5") link_cm5 = next();
    else if (a == "--link-orin") link_orin = next();
    else if (a == "--clock-fds") {
      clock_in = atoi(next());
      clock_out = atoi(next());
    }
    else {
      usage(argv[0]);
      return 2;
    }
  }

  signal(SIGINT, [](int) { stop = 1; });
  signal(SIGTERM, [](int) { stop = 1; });
  setvbuf(stdout, nullptr, _IOLBF, 0);

  SocketCan acc(acc_if), inv(inv_if), daq(daq_if);
  std::unique_ptr<SocketCan> driver;
  if (!driver_if.empty())
    driver = std::make_unique<SocketCan>(driver_if);
  sim::SimInputs inputs;
  // The modules' on-board links, if any
  std::unique_ptr<SocketLink> cm5, orin;
  if (!link_cm5.empty())
    cm5 = std::make_unique<SocketLink>(link_cm5, true, "link_cm5");
  if (!link_orin.empty())
    orin = std::make_unique<SocketLink>(link_orin, false, "link_orin");
  SocketLink *const link_ends[] = {cm5.get(), orin.get()};

  // Lockstep: the ticks in and the acks out, and the sim's time at the
  // first tick, its 0 ms
  FILE *ticks = nullptr, *acks = nullptr;
  if (clock_in >= 0) {
    ticks = fdopen(clock_in, "r");
    acks = fdopen(clock_out, "w");
    if (ticks == nullptr || acks == nullptr) {
      fprintf(stderr, "--clock-fds %d %d: %s\n", clock_in, clock_out,
              strerror(errno));
      return 2;
    }
  }
  uint64_t first_tick_ns = 0;
  bool ticked = false;
  SocketCan *const sockets[] = {&acc, &inv, &daq, driver.get()};

  const uint32_t start = monotonic_ms();
  auto car = std::make_unique<sim::Car>();
  car->board.install(boot::SLOT_A, std::vector<uint8_t>(1000, 0x5A), version);
  car->board.power_on();
  sim::set_echo_log(verbose);
  const auto attach_links = [&] {
    car->vcu.links.attach(links::CM5, cm5.get());
    car->vcu.links.attach(links::ORIN, orin.get());
  };
  attach_links();
  uint32_t link_changes_seen[links::STREAMS] = {};
  printf("VCU SIL up: acc=%s inv=%s daq=%s driver=%s, firmware %08x\n",
         acc_if.c_str(), inv_if.c_str(), daq_if.c_str(),
         driver ? driver_if.c_str() : "none", version);

  size_t transitions_seen = 0;
  uint32_t last_fake = 0;
  bool driver_fresh = false;
  uint32_t last_outputs = 0;

  if (acks != nullptr) {
    fprintf(acks, "ready\n");
    fflush(acks);
  }

  uint64_t tick_step = 0, tick_ns = 0;
  while (!stop) {
    uint32_t now = monotonic_ms() - start;
    if (ticks != nullptr) {
      // The next tick: its step, its time, and the frames on each bus so
      // far, each socket to read its share before the VCU ticks
      char *line = nullptr;
      size_t size = 0;
      const ssize_t n = getline(&line, &size, ticks);
      if (n < 0) {
        free(line);
        break; // the clock's gone
      }
      char *rest = line;
      tick_step = strtoull(rest, &rest, 10);
      tick_ns = strtoull(rest, &rest, 10);
      std::map<std::string, uint64_t> on_bus;
      for (char *word = strtok(rest, " \n"); word != nullptr;
           word = strtok(nullptr, " \n")) {
        if (char *eq = strrchr(word, '='))
          on_bus[std::string(word, eq)] = strtoull(eq + 1, nullptr, 10);
      }
      free(line);
      for (SocketCan *s : sockets)
        if (s != nullptr)
          s->expect(on_bus[s->interface()]);
      for (SocketLink *l : link_ends)
        if (l != nullptr)
          l->expect(on_bus[l->interface()]);
      if (!ticked) {
        first_tick_ns = tick_ns;
        ticked = true;
      }
      now = uint32_t((tick_ns - first_tick_ns) / 1000000);
    }
    sim::set_now(now);

    if (healthy_ts && now - last_fake >= 100) {
      car->make_ts_healthy();
      last_fake = now;
    }

    acc.receive_into(car->acc());
    inv.receive_into(car->inv());
    daq.receive_into(car->daq());
    for (SocketLink *l : link_ends)
      if (l != nullptr)
        l->collect();
    if (driver) {
      driver->receive_into(inputs, now);
      inputs.apply(*car, now);
      const bool now_fresh = inputs.fresh(now);
      if (now_fresh != driver_fresh) {
        driver_fresh = now_fresh;
        printf("[%7.3f] driver inputs %s\n", now / 1000.0,
               now_fresh ? "heard" : "lost, pedals released");
      }
    }

    const size_t reboots = car->board.reboots;
    car->tick();

    acc.send_from(car->acc());
    inv.send_from(car->inv());
    daq.send_from(car->daq());
    // What the VCU's Driverless System pins would do, to the stub hardware
    if (driver && now - last_outputs >= 10) {
      uint8_t d[8];
      sim::encode_outputs(car->vcu.dv_out, d);
      driver->send_frame(sim::SIM_VCU_OUTPUTS, d);
      last_outputs = now;
    }

    // Each command stream's source as it changes (command_links.hpp)
    for (size_t i = 0; i < links::STREAMS; i++) {
      const auto &c = car->vcu.links.arbiter(links::Stream(i)).last_change();
      if (c.seq == link_changes_seen[i])
        continue;
      link_changes_seen[i] = c.seq;
      printf("[%7.3f] %s: %s -> %s\n", c.at_ms / 1000.0,
             links::stream_name(links::Stream(i)), links::source_name(c.from),
             links::source_name(c.to));
    }

    for (; transitions_seen < car->transitions.size(); transitions_seen++) {
      const auto &t = car->transitions[transitions_seen];
      printf("[%7.3f] state -> %s\n", t.at_ms / 1000.0, state_name(t.to));
    }

    // The updater asked for a reboot, and the board has run the bootloader
    // policy: start the VCU over as whatever firmware it picked, keeping
    // the flash, like the real thing coming back up
    if (car->board.reboots != reboots) {
      const uint8_t slot = car->board.running_slot();
      const uint32_t new_version = car->board.running_version();
      const bool trial = car->board.trial;
      printf("[%7.3f] %s, rebooting into %08x (slot %c%s)\n", now / 1000.0,
             car->board.activations ? "update activated" : "reset requested",
             new_version, "AB"[slot], trial ? ", trial" : "");

      std::vector<uint8_t> chip = std::move(car->chip.bytes);
      car = std::make_unique<sim::Car>();
      sim::set_now(now);
      car->chip.bytes = std::move(chip);
      car->board.resume(slot, new_version);
      car->board.trial = trial;
      sim::set_echo_log(verbose);
      attach_links();
      for (uint32_t &seen : link_changes_seen)
        seen = 0;
      transitions_seen = 0;
    }

    // Lockstep: done with the tick; the next one a millisecond on
    if (acks != nullptr) {
      fprintf(acks, "%" PRIu64 " %" PRIu64, tick_step, tick_ns + 1000000);
      for (SocketCan *s : sockets)
        if (s != nullptr)
          fprintf(acks, " %s=%" PRIu64, s->interface().c_str(),
                  s->frames_sent());
      for (SocketLink *l : link_ends)
        if (l != nullptr)
          fprintf(acks, " %s=%" PRIu64, l->interface().c_str(),
                  l->frames_sent());
      fprintf(acks, "\n");
      fflush(acks);
      continue;
    }

    // Sleep to the next millisecond
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    ts.tv_nsec = (ts.tv_nsec / 1000000 + 1) * 1000000;
    if (ts.tv_nsec >= 1000000000) {
      ts.tv_sec++;
      ts.tv_nsec -= 1000000000;
    }
    clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, nullptr);
  }

  printf("bye\n");
  return 0;
}
