#include "ksu_daq/comms/socket_can.hpp"

#include <spdlog/spdlog.h>

#include <linux/can.h>
#include <linux/can/raw.h>
#include <net/if.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <utility>
#include <vector>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>

namespace ksu_daq::comms {

namespace {

constexpr int kBatch = 32;
// Short enough that stop() returns promptly, long enough to cost nothing on an idle bus
constexpr auto kReadTimeout = std::chrono::milliseconds(100);
constexpr auto kRetryInterval = std::chrono::seconds(1);
constexpr int kReceiveBuffer = 1 << 20;

uint64_t realtime_now_ns() {
  timespec ts{};
  clock_gettime(CLOCK_REALTIME, &ts);
  return static_cast<uint64_t>(ts.tv_sec) * 1'000'000'000u + static_cast<uint64_t>(ts.tv_nsec);
}

// Errors after which the socket is useless and the interface has to be found again
bool needs_reopen(int err) {
  return err == ENETDOWN || err == ENODEV || err == ENXIO || err == EBADF;
}

}  // namespace

SocketCanReader::SocketCanReader(std::string interface, Handler handler)
    : interface_(std::move(interface)), handler_(std::move(handler)) {}

SocketCanReader::~SocketCanReader() {
  stop();
  if (stepped_fd_ >= 0) {
    close(stepped_fd_);
  }
}

bool SocketCanReader::open() {
  if (stepped_fd_ < 0) {
    stepped_fd_ = open_socket();
    received_ = 0;
    // Room for whatever comes between drains, past net.core.rmem_max where it's allowed (the
    // big sim's private namespace): a dropped frame would never be drained
    const int big = 8 << 20;
    if (stepped_fd_ >= 0) {
      setsockopt(stepped_fd_, SOL_SOCKET, SO_RCVBUFFORCE, &big, sizeof(big));
    }
  }
  if (stepped_fd_ < 0) {
    spdlog::error("{}: can't open it: {}", interface_, std::strerror(errno));
  }
  return stepped_fd_ >= 0;
}

bool SocketCanReader::drain(uint64_t frames, std::chrono::milliseconds timeout, uint64_t stamp_ns) {
  if (stepped_fd_ < 0) {
    return false;
  }
  // A frame that never comes would leave every later step short of it: the lockstep run can't go
  // on, and says why rather than wait out each step's timeout
  const auto fatal = [&](const std::string& why) {
    spdlog::critical("{}: the sim's clock can't go on: {} ({} of {} frames received)", interface_, why, received_,
                     frames);
    spdlog::shutdown();
    std::fflush(nullptr);
    std::_Exit(3);
  };
  std::vector<CanFrame> got;
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  while (received_ < frames) {
    can_frame raw{};
    iovec iov{&raw, sizeof(raw)};
    alignas(cmsghdr) char control[CMSG_SPACE(sizeof(timespec)) + CMSG_SPACE(sizeof(uint32_t))];
    msghdr msg{};
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = control;
    msg.msg_controllen = sizeof(control);
    const ssize_t n = recvmsg(stepped_fd_, &msg, MSG_DONTWAIT);
    if (n < 0) {
      if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
        fatal(std::string("read failed: ") + std::strerror(errno));
      }
      const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
      if (left.count() <= 0) {
        fatal(fmt::format("the rest didn't come within {} ms", timeout.count()));
      }
      pollfd p{stepped_fd_, POLLIN, 0};
      poll(&p, 1, int(left.count()));
      continue;
    }
    // The socket's queue overflowing (SO_RXQ_OVFL) loses frames for good
    for (cmsghdr* c = CMSG_FIRSTHDR(&msg); c != nullptr; c = CMSG_NXTHDR(&msg, c)) {
      if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SO_RXQ_OVFL) {
        uint32_t dropped = 0;
        std::memcpy(&dropped, CMSG_DATA(c), sizeof(dropped));
        if (dropped > 0) {
          fatal(fmt::format("its receive queue overflowed, {} frames dropped", dropped));
        }
      }
    }
    ++received_;
    if (n != sizeof(can_frame) || (raw.can_id & (CAN_ERR_FLAG | CAN_RTR_FLAG)) != 0) {
      continue;
    }
    CanFrame frame;
    frame.extended = (raw.can_id & CAN_EFF_FLAG) != 0;
    frame.id = raw.can_id & (frame.extended ? CAN_EFF_MASK : CAN_SFF_MASK);
    frame.len = std::min<uint8_t>(raw.len, 8);
    std::copy_n(raw.data, frame.len, frame.data.begin());
    frame.rx_time_ns = stamp_ns != 0 ? stamp_ns : realtime_now_ns();
    got.push_back(frame);
  }
  std::stable_sort(got.begin(), got.end(), [](const CanFrame& a, const CanFrame& b) {
    return std::pair(a.extended, a.id) < std::pair(b.extended, b.id);
  });
  for (const auto& frame : got) {
    frames_.fetch_add(1, std::memory_order_relaxed);
    handler_(frame);
  }
  return true;
}

void SocketCanReader::start() {
  thread_ = std::jthread([this](std::stop_token stop) { run(stop); });
}

void SocketCanReader::stop() {
  if (thread_.joinable()) {
    thread_.request_stop();
    thread_.join();
  }
}

SocketCanStats SocketCanReader::stats() const {
  return {frames_.load(std::memory_order_relaxed), kernel_drops_.load(std::memory_order_relaxed),
          reopens_.load(std::memory_order_relaxed)};
}

int SocketCanReader::open_socket() const {
  const unsigned int index = if_nametoindex(interface_.c_str());
  if (index == 0) {
    return -1;
  }
  const int fd = socket(PF_CAN, SOCK_RAW | SOCK_CLOEXEC, CAN_RAW);
  if (fd < 0) {
    return -1;
  }

  const int on = 1;
  timeval timeout{};
  timeout.tv_usec = std::chrono::duration_cast<std::chrono::microseconds>(kReadTimeout).count();
  // Kernel receive timestamps and the socket's own drop counter, delivered with each frame
  setsockopt(fd, SOL_SOCKET, SO_TIMESTAMPNS, &on, sizeof(on));
  setsockopt(fd, SOL_SOCKET, SO_RXQ_OVFL, &on, sizeof(on));
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
  setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &kReceiveBuffer, sizeof(kReceiveBuffer));

  sockaddr_can addr{};
  addr.can_family = AF_CAN;
  addr.can_ifindex = static_cast<int>(index);
  if (bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
    const int err = errno;
    close(fd);
    errno = err;
    return -1;
  }
  return fd;
}

void SocketCanReader::run(std::stop_token stop) {
  bool opened_before = false;
  bool warned = false;

  while (!stop.stop_requested()) {
    const int fd = open_socket();
    if (fd < 0) {
      if (!warned) {
        spdlog::warn("{}: not available ({}), retrying every {} s", interface_, std::strerror(errno),
                     kRetryInterval.count());
        warned = true;
      }
      for (auto waited = std::chrono::milliseconds(0); waited < kRetryInterval && !stop.stop_requested();
           waited += kReadTimeout) {
        std::this_thread::sleep_for(kReadTimeout);
      }
      continue;
    }

    if (opened_before) {
      reopens_.fetch_add(1, std::memory_order_relaxed);
    }
    opened_before = true;
    warned = false;
    spdlog::info("{}: reading", interface_);

    last_overflow_ = 0;
    while (!stop.stop_requested() && read_batch(fd)) {
    }
    close(fd);
    if (!stop.stop_requested()) {
      spdlog::warn("{}: lost the interface, reopening", interface_);
    }
  }
}

bool SocketCanReader::read_batch(int fd) {
  constexpr size_t kControl = CMSG_SPACE(sizeof(timespec)) + CMSG_SPACE(sizeof(uint32_t));

  std::array<can_frame, kBatch> frames{};
  std::array<iovec, kBatch> iov{};
  std::array<mmsghdr, kBatch> msgs{};
  alignas(cmsghdr) std::array<std::array<char, kControl>, kBatch> control{};

  for (int i = 0; i < kBatch; ++i) {
    iov[i] = {&frames[i], sizeof(can_frame)};
    msgs[i].msg_hdr.msg_iov = &iov[i];
    msgs[i].msg_hdr.msg_iovlen = 1;
    msgs[i].msg_hdr.msg_control = control[i].data();
    msgs[i].msg_hdr.msg_controllen = control[i].size();
  }

  // MSG_WAITFORONE: block (up to the socket timeout) for the first frame, then take
  // whatever else is already queued
  const int n = recvmmsg(fd, msgs.data(), kBatch, MSG_WAITFORONE, nullptr);
  if (n < 0) {
    const int err = errno;
    if (err == EAGAIN || err == EWOULDBLOCK || err == EINTR) {
      return true;
    }
    if (!needs_reopen(err)) {
      spdlog::error("{}: read failed: {}", interface_, std::strerror(err));
      std::this_thread::sleep_for(kReadTimeout);
    }
    return !needs_reopen(err);
  }

  for (int i = 0; i < n; ++i) {
    const can_frame& raw = frames[i];
    if (msgs[i].msg_len != sizeof(can_frame) || (raw.can_id & (CAN_ERR_FLAG | CAN_RTR_FLAG)) != 0) {
      continue;
    }

    CanFrame frame;
    frame.extended = (raw.can_id & CAN_EFF_FLAG) != 0;
    frame.id = raw.can_id & (frame.extended ? CAN_EFF_MASK : CAN_SFF_MASK);
    frame.len = std::min<uint8_t>(raw.len, 8);
    std::copy_n(raw.data, frame.len, frame.data.begin());

    for (cmsghdr* c = CMSG_FIRSTHDR(&msgs[i].msg_hdr); c != nullptr; c = CMSG_NXTHDR(&msgs[i].msg_hdr, c)) {
      if (c->cmsg_level != SOL_SOCKET) {
        continue;
      }
      if (c->cmsg_type == SO_TIMESTAMPNS) {
        timespec ts{};
        std::memcpy(&ts, CMSG_DATA(c), sizeof(ts));
        frame.rx_time_ns = static_cast<uint64_t>(ts.tv_sec) * 1'000'000'000u + static_cast<uint64_t>(ts.tv_nsec);
      } else if (c->cmsg_type == SO_RXQ_OVFL) {
        // A running count for this socket
        uint32_t dropped = 0;
        std::memcpy(&dropped, CMSG_DATA(c), sizeof(dropped));
        if (dropped > last_overflow_) {
          kernel_drops_.fetch_add(dropped - last_overflow_, std::memory_order_relaxed);
          last_overflow_ = dropped;
        }
      }
    }
    if (frame.rx_time_ns == 0) {
      frame.rx_time_ns = realtime_now_ns();
    }

    frames_.fetch_add(1, std::memory_order_relaxed);
    handler_(frame);
  }
  return true;
}

}  // namespace ksu_daq::comms

namespace ksu_daq::comms {

SocketCanSender::SocketCanSender(std::string interface) : interface_(std::move(interface)) {}

SocketCanSender::~SocketCanSender() {
  if (fd_ >= 0) {
    close(fd_);
  }
}

bool SocketCanSender::open_socket() {
  const unsigned int index = if_nametoindex(interface_.c_str());
  if (index == 0) {
    return false;
  }
  fd_ = socket(PF_CAN, SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC, CAN_RAW);
  if (fd_ < 0) {
    return false;
  }
  // Transmit only: no filters, so nothing queues up to be read
  setsockopt(fd_, SOL_CAN_RAW, CAN_RAW_FILTER, nullptr, 0);

  sockaddr_can addr{};
  addr.can_family = AF_CAN;
  addr.can_ifindex = static_cast<int>(index);
  if (bind(fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
    const int err = errno;
    close(fd_);
    fd_ = -1;
    errno = err;
    return false;
  }
  return true;
}

bool SocketCanSender::send(uint32_t id, bool extended, const uint8_t* data, uint8_t len) {
  if (fd_ < 0 && !open_socket()) {
    last_error_.store(errno != 0 ? errno : ENODEV, std::memory_order_relaxed);
    failed_.fetch_add(1, std::memory_order_relaxed);
    return false;
  }

  can_frame frame{};
  frame.can_id = extended ? ((id & CAN_EFF_MASK) | CAN_EFF_FLAG) : (id & CAN_SFF_MASK);
  frame.len = std::min<uint8_t>(len, 8);
  std::copy_n(data, frame.len, frame.data);
  if (::send(fd_, &frame, sizeof(frame), MSG_DONTWAIT) != static_cast<ssize_t>(sizeof(frame))) {
    const int err = errno;
    last_error_.store(err, std::memory_order_relaxed);
    failed_.fetch_add(1, std::memory_order_relaxed);
    if (needs_reopen(err)) {
      close(fd_);
      fd_ = -1;
    }
    return false;
  }
  last_error_.store(0, std::memory_order_relaxed);
  sent_.fetch_add(1, std::memory_order_relaxed);
  return true;
}

}  // namespace ksu_daq::comms
