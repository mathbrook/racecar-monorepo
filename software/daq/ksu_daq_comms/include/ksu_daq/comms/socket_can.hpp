#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <string>
#include <thread>

namespace ksu_daq::comms {

// One classic CAN frame as received.
struct CanFrame {
  uint32_t id = 0;        // 11 or 29 bits, flags stripped
  bool extended = false;  // 29-bit identifier
  uint8_t len = 0;
  std::array<uint8_t, 8> data{};
  uint64_t rx_time_ns = 0;  // kernel receive time, CLOCK_REALTIME
};

struct SocketCanStats {
  uint64_t frames = 0;        // data frames handed to the handler
  uint64_t kernel_drops = 0;  // frames the socket queue dropped (SO_RXQ_OVFL)
  uint64_t reopens = 0;       // times the interface went away and came back
};

// Reads one SocketCAN interface on its own thread and calls the handler there for every
// data frame (RTR and error frames are skipped). The interface may be missing or down at
// start, or vanish later (a USB adapter unplugged): the reader keeps retrying until stopped.
class SocketCanReader {
 public:
  using Handler = std::function<void(const CanFrame&)>;

  SocketCanReader(std::string interface, Handler handler);
  ~SocketCanReader();  // stops and joins

  SocketCanReader(const SocketCanReader&) = delete;
  SocketCanReader& operator=(const SocketCanReader&) = delete;

  void start();
  void stop();

  // Lockstep instead (the sim's clock, software/autonomy's lockstep.hpp), with no thread of its
  // own: open() binds the socket now, and drain(n) reads on the caller's thread until n frames
  // have come since open(), then hands them to the handler in a canonical order: by identifier
  // (standard before extended), each identifier's frames in the order they came. The kernel's
  // interleaving of two senders' frames doesn't show. Each frame's rx_time_ns is stamp_ns (the sim's
  // time), or the wall clock if that's 0. open() is false if the interface can't be opened. A drain
  // that can't be completed (the frames don't all come within the timeout, a read fails, or the
  // socket's queue overflowed and dropped some) ends the program (exit 3), saying which bus and how
  // many of how many frames: every later step would be short of them.
  bool open();
  bool drain(uint64_t frames, std::chrono::milliseconds timeout = std::chrono::seconds(10), uint64_t stamp_ns = 0);
  uint64_t received() const { return received_; }  // since open()

  const std::string& interface() const { return interface_; }
  SocketCanStats stats() const;

 private:
  void run(std::stop_token stop);
  int open_socket() const;
  bool read_batch(int fd);

  std::string interface_;
  Handler handler_;
  std::jthread thread_;

  std::atomic<uint64_t> frames_{0};
  std::atomic<uint64_t> kernel_drops_{0};
  std::atomic<uint64_t> reopens_{0};
  uint32_t last_overflow_ = 0;  // the open socket's drop count so far; reader thread only
  int stepped_fd_ = -1;         // open(): lockstep
  uint64_t received_ = 0;
};

}  // namespace ksu_daq::comms

namespace ksu_daq::comms {

// Sends frames on one SocketCAN interface without ever blocking, so a real-time loop can
// call it: a frame that can't go now (interface missing or down, transmit queue full) is
// dropped and counted, and the interface is looked for again on the next send after a
// failure. Receives nothing.
class SocketCanSender {
 public:
  explicit SocketCanSender(std::string interface);
  ~SocketCanSender();

  SocketCanSender(const SocketCanSender&) = delete;
  SocketCanSender& operator=(const SocketCanSender&) = delete;

  bool send(uint32_t id, bool extended, const uint8_t* data, uint8_t len);

  const std::string& interface() const { return interface_; }
  uint64_t sent() const { return sent_.load(std::memory_order_relaxed); }
  uint64_t failed() const { return failed_.load(std::memory_order_relaxed); }
  // errno of the last failure, 0 once a send works again
  int last_error() const { return last_error_.load(std::memory_order_relaxed); }

 private:
  bool open_socket();

  std::string interface_;
  int fd_ = -1;
  std::atomic<uint64_t> sent_{0};
  std::atomic<uint64_t> failed_{0};
  std::atomic<int> last_error_{0};
};

}  // namespace ksu_daq::comms
