#pragma once

#include <cstdint>

namespace ksu_autonomy {

// Now, ns since the Unix epoch. The one place the stack reads the time, so a sim clock can
// replace it (AUTONOMY.md, the clock).
uint64_t now_ns();

}  // namespace ksu_autonomy
