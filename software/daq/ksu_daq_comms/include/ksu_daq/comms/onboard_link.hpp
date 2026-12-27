#pragma once

// A module's end of its on-board link to the MCU (#582, firmware/vcu/docs/onboard-link.md): the
// CM5's SPI (the module the master) or the Orin's UART, carrying the same frames as the DAQ bus in
// protocols/can's link packets (codec/ksu_link.hpp). The module sends its commands here first and
// mirrors them on CAN; the MCU's replies (its status frames) come back here.
//
// On the car the transport is a spidev or a ttyTHS device (not wired yet: the board's first
// revision, hardware/vehicle-computer #581). In the big sim it's a Unix stream socket the SIL VCU
// listens on, carrying the very bytes the wire would: SPI's fixed blocks, one each way per exchange,
// or the UART's COBS packets. With the sim's clock, drain() reads exactly the packets sent before
// the step, as SocketCanReader::drain does frames (software/autonomy lockstep.hpp: the link's name is
// counted on the clock like a CAN interface).

#include <chrono>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "ksu_daq/comms/socket_can.hpp"

namespace ksu_daq::comms {

class OnboardLink {
 public:
  enum class Transport { kSpi, kUart };
  // Injected faults, for the sim: dead (nothing goes out; what comes in is read and ignored),
  // garbage (every packet's CRC broken on the way out), or frozen (the last packet sent before it,
  // valid in every way, sent again and again in place of new ones)
  enum class Fault { kNone, kDead, kGarbage, kFrozen };
  using Handler = std::function<void(const CanFrame&)>;

  // `name`: the link on the sim's clock (link_cm5, link_orin)
  OnboardLink(std::string path, Transport transport, std::string name);
  ~OnboardLink();
  OnboardLink(const OnboardLink&) = delete;
  OnboardLink& operator=(const OnboardLink&) = delete;

  // Connects, retrying until the timeout (the MCU's end may come up later). False if it didn't
  bool connect(std::chrono::milliseconds timeout);
  bool connected() const { return fd_ >= 0; }

  // A frame for the next send()
  void add(uint32_t id, const uint8_t* data, uint8_t len);
  // SPI: one exchange, the master's block out, the frames added since the last (none: an empty
  // packet, which still clocks the MCU's replies out). UART: the frames added since the last, if
  // any. False if nothing went (no connection, the dead fault)
  bool send();
  uint64_t sent() const { return sent_; }  // packets (SPI: blocks) written, for the clock

  // Lockstep: reads until `packets` have come since connect(), each packet's frames to the handler
  // in order. Exits the program (3) if they don't come within the timeout, as a CAN drain does
  void drain(uint64_t packets, const Handler& handler, std::chrono::milliseconds timeout = std::chrono::seconds(10));
  // The wall clock: whatever's waiting
  void poll(const Handler& handler);

  void set_fault(Fault f) { fault_ = f; }
  Fault fault() const { return fault_; }
  const std::string& name() const { return name_; }
  uint64_t good() const { return good_; }  // packets in, decoded
  uint64_t bad() const { return bad_; }    // packets in, turned down

 private:
  bool read_some(bool block);  // bytes into in_
  // in_'s bytes into packets, until `until_packets` have come since connect()
  void process(const Handler& handler, uint64_t until_packets);
  void packet_in(const uint8_t* data, size_t n, const Handler& handler);

  std::string path_, name_;
  Transport transport_;
  int fd_ = -1;
  Fault fault_ = Fault::kNone;
  std::vector<uint8_t> queued_;  // records: id (2), len, data
  size_t queued_frames_ = 0;
  uint8_t seq_ = 0;
  uint64_t sent_ = 0, received_ = 0, good_ = 0, bad_ = 0;
  std::vector<uint8_t> last_;  // the last packet sent, as it was (for the frozen fault)
  std::vector<uint8_t> in_;    // read, not yet taken
  std::vector<uint8_t> rx_;  // SPI: a partial block; UART: a partial packet (COBS)
};

}  // namespace ksu_daq::comms
