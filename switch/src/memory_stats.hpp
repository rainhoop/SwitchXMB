#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

// The memory of the program (memory_switch.cpp).
struct HeapState {
  std::size_t free = 0;        // everything malloc can still hand out
  std::size_t small_free = 0;  // of it only for small pieces
  std::size_t largest = 0;     // the largest single block there is a place for
  std::size_t pages_used = 0;  // in large blocks
  bool reserve_touched = false;
};
HeapState heap_state();
// What the graphics driver was last refused. `tries` is what it took, 0 = never.
struct DriverRefusal {
  std::atomic<int> code{0};
  std::atomic<unsigned> size{0}, tries{0}, lost{0};  // lost: in vain
};
extern DriverRefusal g_refusal;
std::size_t heap_free();   // free for pictures and other large blocks
void log_large_blocks();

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
