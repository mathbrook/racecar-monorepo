#include "ksu_autonomy/lockstep.hpp"

#include <gtest/gtest.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <memory>
#include <thread>

using namespace ksu_autonomy;
using namespace ksu_autonomy::lockstep;
using namespace std::chrono_literals;

namespace {

// The clock's owner listens, its members connect: the big sim's shape, on loopback only
struct Net {
  SessionOptions owner, member;
  explicit Net(const std::string& name, int port_offset) {
    owner.run = name + "-" + std::to_string(::getpid());
    owner.scout = false;
    owner.lossless = true;
    owner.listen = {"tcp/127.0.0.1:" + std::to_string(30000 + (::getpid() * 7 + port_offset) % 20000)};
    member = owner;
    member.listen.clear();
    member.connect = owner.listen;
  }
};

}  // namespace

TEST(Lockstep, TicksAndAcksReadBack) {
  const Tick tick{12, 1'700'000'000'012'000'000, {{"vcan_daq", 40}, {"vcan_inv", 7}}};
  const auto t = decode_tick(encode(tick));
  ASSERT_TRUE(t);
  EXPECT_EQ(t->step, 12u);
  EXPECT_EQ(t->t_ns, tick.t_ns);
  EXPECT_EQ(t->frames, tick.frames);
  const auto a = decode_ack("12 1700000000013000000 vcan_daq=3");
  ASSERT_TRUE(a);
  EXPECT_EQ(a->next_ns, 1'700'000'000'013'000'000u);
  EXPECT_EQ(a->sent.at("vcan_daq"), 3u);
  EXPECT_FALSE(decode_tick("12"));
  EXPECT_FALSE(decode_tick("12 x"));
  EXPECT_FALSE(decode_ack("1 2 vcan_daq"));
}

// Each member steps only on the clock, and the clock waits for the members due: a member stepping
// every 3 ms is waited for at those ticks only. Frames counted by everyone reach every tick.
TEST(Lockstep, MembersStepOnlyWhenTheClockDoes) {
  Net net("steps", 1);
  Session owner_session(net.owner);
  Clock clock(owner_session, {"fast", "slow"}, 5s);
  Session fast_session(net.member), slow_session(net.member);
  Member fast(fast_session, "fast"), slow(slow_session, "slow");
  fast.join();
  slow.join();
  ASSERT_TRUE(clock.wait_for_members(10s).empty());

  std::atomic<int> fast_steps{0}, slow_steps{0};
  std::atomic<uint64_t> fast_saw_frames{0};
  std::jthread fast_thread([&](std::stop_token stop) {
    uint64_t sent = 0;
    while (!stop.stop_requested()) {
      if (auto t = fast.next(50ms)) {
        ++fast_steps;
        fast_saw_frames = t->frames.count("bus") ? t->frames.at("bus") : 0;
        fast.ack(*t, t->t_ns + kStepNs, {{"bus", ++sent}});  // one frame a step
      }
    }
  });
  std::jthread slow_thread([&](std::stop_token stop) {
    while (!stop.stop_requested()) {
      if (auto t = slow.next(50ms)) {
        std::this_thread::sleep_for(2ms);  // a slow step holds the clock back
        ++slow_steps;
        slow.ack(*t, t->t_ns + 3 * kStepNs, {});
      }
    }
  });

  const uint64_t t0 = 1'000'000'000;
  for (uint64_t step = 0; step < 9; ++step) {
    if (step > 0) {
      const auto waited = clock.wait();
      EXPECT_TRUE(waited.left.empty());
      EXPECT_TRUE(waited.timed_out.empty());
      // By now every due member has stepped
      EXPECT_EQ(fast_steps.load(), int(step));
      EXPECT_EQ(slow_steps.load(), int((step + 2) / 3));
    }
    clock.tick(step, t0 + step * kStepNs, {{"bus", 100}});
  }
  clock.wait();
  EXPECT_EQ(fast_steps.load(), 9);
  EXPECT_EQ(slow_steps.load(), 3);  // at 0, 3 and 6 ms
  // The last tick counted the owner's 100 and the fast member's 8 before it
  EXPECT_EQ(fast_saw_frames.load(), 108u);
  EXPECT_EQ(clock.frames({{"bus", 100}}).at("bus"), 109u);
}

// A member that dies leaves the clock at once; one that stops answering is dropped after the timeout.
// Either way the clock goes on.
TEST(Lockstep, ADeadMemberDoesntStopTheClock) {
  Net net("dead", 2);
  Session owner_session(net.owner);
  Clock clock(owner_session, {"dies", "hangs"}, 500ms);
  auto dies_session = std::make_unique<Session>(net.member);
  auto dies = std::make_unique<Member>(*dies_session, "dies");
  Session hangs_session(net.member);
  Member hangs(hangs_session, "hangs");
  dies->join();
  hangs.join();
  ASSERT_TRUE(clock.wait_for_members(10s).empty());

  clock.tick(0, 1'000'000, {});
  dies.reset();
  dies_session.reset();  // its token goes with its session
  const auto start = std::chrono::steady_clock::now();
  const auto waited = clock.wait();
  EXPECT_EQ(waited.left, std::vector<std::string>{"dies"});
  EXPECT_EQ(waited.timed_out, std::vector<std::string>{"hangs"});
  EXPECT_LT(std::chrono::steady_clock::now() - start, 3s);
  // And then nobody's waited for
  clock.tick(1, 2'000'000, {});
  const auto again = std::chrono::steady_clock::now();
  const auto none = clock.wait();
  EXPECT_TRUE(none.left.empty() && none.timed_out.empty());
  EXPECT_LT(std::chrono::steady_clock::now() - again, 100ms);
}
