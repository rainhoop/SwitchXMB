#pragma once

#include <cstddef>
#include <cstdint>

// What malloc can still hand out.
std::size_t heap_free();

// Per-process memory usage from svcGetInfo.
// InfoType_UsedMemorySize / InfoType_TotalMemorySize with CUR_PROCESS_HANDLE
// are the same values the system reports for the running application.
struct MemoryStats {
  bool available = false;
  uint64_t used = 0;
  uint64_t total = 0;
  uint64_t peak = 0;
  unsigned error = 0;
  const char* failed_info = nullptr;
};

// Samples used/total memory and updates `peak`. Returns false and fills
// `error`/`failed_info` when the SVC rejects the request.
bool memory_stats_sample(MemoryStats& stats);

// Samples once, logs the initial value (or the exact failure reason once) and
// returns whether memory stats are usable.
bool memory_stats_init(MemoryStats& stats);

// Logs one usage/peak line. Call once per second after a successful sample.
void memory_stats_log(const MemoryStats& stats);
