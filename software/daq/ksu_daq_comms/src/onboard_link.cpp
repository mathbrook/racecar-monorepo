#include "ksu_daq/comms/onboard_link.hpp"

#include <poll.h>
#include <spdlog/spdlog.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <thread>

#include "ksu_link.hpp"  // protocols/can's codec

namespace ksu_daq::comms {

OnboardLink::OnboardLink(std::string path, Transport transport, std::string name)
    : path_(std::move(path)), name_(std::move(name)), transport_(transport) {}

OnboardLink::~OnboardLink() {
  if (fd_ >= 0) {
    ::close(fd_);
  }
}

bool OnboardLink::connect(std::chrono::milliseconds timeout) {
  const auto until = std::chrono::steady_clock::now() + timeout;
  sockaddr_un addr{};
  addr.sun_family = AF_UNIX;
  if (path_.size() >= sizeof(addr.sun_path)) {
    spdlog::error("{}: the path {} is too long for a socket", name_, path_);
    return false;
  }
  std::strncpy(addr.sun_path, path_.c_str(), sizeof(addr.sun_path) - 1);
  for (;;) {
    const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
      return false;
    }
    if (::connect(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == 0) {
      fd_ = fd;
      return true;
    }
    ::close(fd);
    if (std::chrono::steady_clock::now() >= until) {
      spdlog::error("{}: no MCU at {}: {}", name_, path_, std::strerror(errno));
      return false;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
}

void OnboardLink::add(uint32_t id, const uint8_t* data, uint8_t len) {
  queued_.push_back(uint8_t(id));
  queued_.push_back(uint8_t(id >> 8));
  queued_.push_back(len);
  queued_.insert(queued_.end(), data, data + len);
  ++queued_frames_;
}

bool OnboardLink::send() {
  ksu::link::Builder b;
  for (size_t i = 0; i < queued_.size();) {
    const uint16_t id = uint16_t(queued_[i] | (queued_[i + 1] << 8));
    const uint8_t len = queued_[i + 2];
    if (!b.add(id, &queued_[i + 3], len)) {
      spdlog::warn("{}: a packet's full, frame {:#x} dropped", name_, id);
    }
    i += 3 + len;
  }
  queued_.clear();
  const size_t frames = queued_frames_;
  queued_frames_ = 0;
  if (fd_ < 0 || fault_ == Fault::kDead) {
    return false;
  }
  if (transport_ == Transport::kUart && frames == 0) {
    return false;  // a UART sends only what there is
  }
  uint8_t raw[ksu::link::kMaxPacket];
  size_t n = 0;
  if (fault_ == Fault::kFrozen && !last_.empty()) {
    n = last_.size();  // the same packet again: its frames' counters stand still
    std::memcpy(raw, last_.data(), n);
  } else {
    n = b.packet(seq_++, raw);
    last_.assign(raw, raw + n);
  }
  if (fault_ == Fault::kGarbage) {
    raw[n - 1] ^= 0x5A;  // the packet's CRC broken
  }
  uint8_t out[ksu::link::kMaxUart > ksu::link::kSpiBlock ? ksu::link::kMaxUart : ksu::link::kSpiBlock] = {};
  if (transport_ == Transport::kSpi) {
    std::memcpy(out, raw, n);
    n = ksu::link::kSpiBlock;
  } else {
    n = ksu::link::cobs_encode(raw, n, out);
  }
  for (size_t done = 0; done < n;) {
    const ssize_t w = ::send(fd_, out + done, n - done, MSG_NOSIGNAL);
    if (w < 0 && errno == EINTR) {
      continue;
    }
    if (w <= 0) {
      spdlog::error("{}: write: {}", name_, std::strerror(errno));
      ::close(fd_);
      fd_ = -1;
      return false;
    }
    done += size_t(w);
  }
  ++sent_;
  return true;
}

void OnboardLink::packet_in(const uint8_t* data, size_t n, const Handler& handler) {
  ++received_;
  ksu::link::Packet p;
  ksu::link::Status s;
  if (transport_ == Transport::kSpi) {
    s = ksu::link::from_spi_block(data, p);
  } else {
    uint8_t raw[ksu::link::kMaxPacket];
    const size_t len = ksu::link::cobs_decode(data, n, raw, sizeof(raw));
    s = len == 0 ? ksu::link::Status::BAD_COBS : ksu::link::decode(raw, len, p);
  }
  if (s == ksu::link::Status::IDLE) {
    return;
  }
  if (s != ksu::link::Status::OK) {
    ++bad_;
    return;
  }
  ++good_;
  if (fault_ == Fault::kDead) {
    return;  // read, so the clock's counts hold, and ignored
  }
  for (size_t i = 0; i < p.count; ++i) {
    CanFrame f;
    f.id = p.frames[i].id;
    f.len = uint8_t(std::min<size_t>(p.frames[i].len, f.data.size()));
    std::memcpy(f.data.data(), p.frames[i].data, f.len);
    handler(f);
  }
}

bool OnboardLink::read_some(bool block) {
  if (fd_ < 0) {
    return false;
  }
  if (block) {
    pollfd pfd{fd_, POLLIN, 0};
    if (::poll(&pfd, 1, 100) <= 0) {
      return false;
    }
  }
  uint8_t buf[4096];
  const ssize_t r = ::recv(fd_, buf, sizeof(buf), MSG_DONTWAIT);
  if (r <= 0) {
    if (r == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
      spdlog::error("{}: the MCU's end closed", name_);
      ::close(fd_);
      fd_ = -1;
    }
    return false;
  }
  in_.insert(in_.end(), buf, buf + r);
  return true;
}

void OnboardLink::process(const Handler& handler, uint64_t until_packets) {
  size_t i = 0;
  for (; i < in_.size() && received_ < until_packets; ++i) {
    const uint8_t byte = in_[i];
    if (transport_ == Transport::kSpi) {
      rx_.push_back(byte);
      if (rx_.size() == ksu::link::kSpiBlock) {
        packet_in(rx_.data(), rx_.size(), handler);
        rx_.clear();
      }
    } else if (byte != 0) {
      rx_.push_back(byte);
    } else if (!rx_.empty()) {
      packet_in(rx_.data(), rx_.size(), handler);
      rx_.clear();
    }
  }
  // What's past the count is a later step's: kept for then
  in_.erase(in_.begin(), in_.begin() + ptrdiff_t(i));
}

void OnboardLink::drain(uint64_t packets, const Handler& handler, std::chrono::milliseconds timeout) {
  const auto until = std::chrono::steady_clock::now() + timeout;
  process(handler, packets);
  while (received_ < packets) {
    if (fd_ < 0 || std::chrono::steady_clock::now() >= until) {
      spdlog::critical("{}: the sim's clock can't go on: {} of {} packets received", name_, received_, packets);
      std::exit(3);
    }
    if (read_some(true)) {
      process(handler, packets);
    }
  }
}

void OnboardLink::poll(const Handler& handler) {
  while (read_some(false)) {
  }
  process(handler, UINT64_MAX);
}

}  // namespace ksu_daq::comms
