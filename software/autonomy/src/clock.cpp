#include "ksu_autonomy/clock.hpp"

#include <chrono>

namespace ksu_autonomy {

uint64_t now_ns() {
  return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                   std::chrono::system_clock::now().time_since_epoch())
                                   .count());
}

}  // namespace ksu_autonomy
