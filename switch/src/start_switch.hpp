#pragma once

#include <cstdint>

// What libnx does before main(), changed so that it neither fails nor fails in silence.

// 0 = the clock is right. Otherwise the time service had no room and an old date is shown.
std::uint32_t clock_trouble();
// Asks once more, at most every two seconds, until the clock is right.
void mend_clock();
