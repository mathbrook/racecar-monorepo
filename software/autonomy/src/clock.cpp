#include "ksu_autonomy/clock.hpp"

#include <atomic>
#include <chrono>

namespace ksu_autonomy {

namespace {
std::atomic<uint64_t> g_sim_now{0};  // 0: the wall clock
}  // namespace

uint64_t now_ns() {
  if (const uint64_t sim = g_sim_now.load(std::memory_order_relaxed); sim != 0) {
    return sim;
  }
  return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                   std::chrono::system_clock::now().time_since_epoch())
                                   .count());
}

void set_sim_now(uint64_t t_ns) { g_sim_now.store(t_ns, std::memory_order_relaxed); }

}  // namespace ksu_autonomy
