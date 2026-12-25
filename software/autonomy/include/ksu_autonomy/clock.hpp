#pragma once

#include <cstdint>

namespace ksu_autonomy {

// Now, ns since the Unix epoch. The one place the stack reads the time, so a sim clock can
// replace it (AUTONOMY.md, the clock): the wall clock, unless set_sim_now() has been called.
uint64_t now_ns();

// From now on now_ns() is this, until it's set again: the sim's clock in lockstep (lockstep.hpp).
// Never called on the car.
void set_sim_now(uint64_t t_ns);

}  // namespace ksu_autonomy
