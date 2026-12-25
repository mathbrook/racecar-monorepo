#pragma once

// The sim's clock in lockstep, over Zenoh (sim/AUTONOMY.md, "The clock"). The plant owns the clock
// (`Clock`); every other program of the sim is a member (`Member`) and steps only when the clock
// says, so a member still working on a step holds the clock back, and a run is the same run
// however fast the machine is.
//
//   ksu/<run>/clock               the tick: "STEP T_NS IF=N IF=N ..." (the plant, every step)
//   ksu/<run>/clock/ack/<name>    a member's ack: "STEP NEXT_NS IF=N ..." (after its step)
//   ksu/<run>/clock/member/<name> a member's liveliness token: there while it runs
//
// T_NS is the sim's time (ns since the Unix epoch: the run's start plus the steps). The IF=N on a
// tick are every CAN frame sent so far on each interface, by everyone; on an ack, the frames that
// member has sent so far. A member drains each CAN socket to the tick's count (less what that
// socket sent itself) before it steps, so it sees exactly the frames sent before the step, in a
// canonical order (by identifier), whatever the kernel's timing. NEXT_NS is when the
// member next wants to step: the clock waits only for members due at a tick.
//
// A member that dies (its session closes, so its token goes) leaves the clock at once; one that
// doesn't answer for `dead_after` is dropped too, loudly: the run goes on without it, so the VCU
// still sees a dead stack go silent.

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "ksu_autonomy/liveliness.hpp"
#include "ksu_autonomy/transport.hpp"

namespace ksu_autonomy::lockstep {

// Frames sent on each CAN interface, by its name
using FrameCounts = std::map<std::string, uint64_t>;

constexpr uint64_t kStepNs = 1'000'000;  // the plant's step: 1 ms

struct Tick {
  uint64_t step = 0;
  uint64_t t_ns = 0;
  FrameCounts frames;  // every frame sent on each interface before this step's members run
};

struct Ack {
  uint64_t step = 0;
  uint64_t next_ns = 0;  // when it next wants to step
  FrameCounts sent;      // the frames it has sent so far
};

std::string encode(const Tick& tick);
std::string encode(const Ack& ack);
std::optional<Tick> decode_tick(std::string_view text);
std::optional<Ack> decode_ack(std::string_view text);

// The plant's side. Not thread safe: one thread ticks and waits.
class Clock {
 public:
  Clock(const Session& session, std::vector<std::string> members, std::chrono::milliseconds dead_after);
  ~Clock();
  Clock(const Clock&) = delete;
  Clock& operator=(const Clock&) = delete;

  // Waits until every member has joined, up to the timeout. The ones still missing, if any.
  std::vector<std::string> wait_for_members(std::chrono::milliseconds timeout);

  // Every frame sent so far on each interface: the members' last acks and the owner's own
  FrameCounts frames(const FrameCounts& own_sent) const;

  // Starts a step: publishes the tick, with frames(own_sent)
  void tick(uint64_t step, uint64_t t_ns, const FrameCounts& own_sent);

  // Waits for every member due at the last tick to ack it, or to leave. The members dropped
  // for not answering within dead_after, and those that left, since the last call.
  struct Waited {
    std::vector<std::string> left, timed_out;
  };
  Waited wait();

 private:
  struct Member {
    bool joined = false, gone = false;
    uint64_t next_ns = 0;
    uint64_t acked_step = UINT64_MAX;  // none yet
    FrameCounts sent;
  };
  struct State {
    std::mutex mutex;
    std::condition_variable changed;
    std::map<std::string, Member> members;
    std::vector<std::string> left;
  };

  const Session& session_;
  std::shared_ptr<State> state_;  // shared with the callbacks
  std::chrono::milliseconds dead_after_;
  uint64_t step_ = 0, t_ns_ = 0;
  bool ticked_ = false;
  std::optional<zenoh::Subscriber<void>> acks_;
  std::optional<LivelinessWatcher> tokens_;
};

// A member's side: wait for the next tick due, step, ack.
class Member {
 public:
  Member(Session& session, std::string name);
  ~Member();
  Member(const Member&) = delete;
  Member& operator=(const Member&) = delete;

  // Joins the clock (declares its token): once its CAN sockets are open, before the first tick
  void join();

  // The next tick it's due at (its time at or past the last ack's next_ns), or nothing after the
  // timeout
  std::optional<Tick> next(std::chrono::milliseconds timeout);

  // Done with the step: what it's sent so far, and when it next wants to step
  void ack(const Tick& tick, uint64_t next_ns, const FrameCounts& sent);

  const std::string& name() const { return name_; }

 private:
  struct State {
    std::mutex mutex;
    std::condition_variable ready;
    std::optional<Tick> latest;
  };
  Session& session_;
  std::string name_;
  std::shared_ptr<State> state_;
  uint64_t next_ns_ = 0;
  std::optional<uint64_t> done_step_;
  std::optional<zenoh::Subscriber<void>> ticks_;
  std::optional<zenoh::LivelinessToken> token_;
};

// Follows the clock without holding it back: a recorder, to stamp with the sim's time.
class Follower {
 public:
  explicit Follower(const Session& session);
  ~Follower();
  // The latest tick's time, 0 before the first
  uint64_t t_ns() const;

 private:
  struct State {
    std::atomic<uint64_t> t_ns{0};
  };
  std::shared_ptr<State> state_;
  std::optional<zenoh::Subscriber<void>> ticks_;
};

}  // namespace ksu_autonomy::lockstep
