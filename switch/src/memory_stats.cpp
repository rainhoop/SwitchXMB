#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE 1  // sbrk()
#endif
#include "memory_stats.hpp"

#include "log.hpp"

#include <switch.h>

#include <malloc.h>
#include <unistd.h>

extern "C" char* fake_heap_end;

std::size_t heap_free() {
  const auto top = reinterpret_cast<std::uintptr_t>(sbrk(0));
  const auto end = reinterpret_cast<std::uintptr_t>(fake_heap_end);
  return (end > top ? end - top : 0) + static_cast<std::size_t>(mallinfo().fordblks);
}

namespace {

double mib(uint64_t bytes) {
  return static_cast<double>(bytes) / (1024.0 * 1024.0);
}

}  // namespace

bool memory_stats_sample(MemoryStats& stats) {
  u64 used = 0;
  Result result =
      svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
  if (R_FAILED(result)) {
    stats.available = false;
    stats.error = result;
    stats.failed_info = "InfoType_UsedMemorySize";
    return false;
  }

  u64 total = 0;
  result = svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
  if (R_FAILED(result)) {
    stats.available = false;
    stats.error = result;
    stats.failed_info = "InfoType_TotalMemorySize";
    return false;
  }

  stats.available = true;
  stats.used = used;
  stats.total = total;
  if (used > stats.peak) {
    stats.peak = used;
  }
  return true;
}

bool memory_stats_init(MemoryStats& stats) {
  if (!memory_stats_sample(stats)) {
    log_line("[gfx] mem: svcGetInfo(%s, CUR_PROCESS_HANDLE) failed: "
             "0x%08x (memory stats disabled)",
             stats.failed_info != nullptr ? stats.failed_info : "?",
             stats.error);
    return false;
  }

  log_line("[gfx] mem: used=%llu bytes (%.1f MiB), peak=%.1f MiB, "
           "total=%.1f MiB, free=%.1f MiB",
           static_cast<unsigned long long>(stats.used), mib(stats.used),
           mib(stats.peak), mib(stats.total),
           mib(stats.total > stats.used ? stats.total - stats.used : 0));
  return true;
}

void memory_stats_log(const MemoryStats& stats) {
  log_line("[gfx] mem: used=%.1f MiB, peak=%.1f MiB, total=%.1f MiB, "
           "free=%.1f MiB",
           mib(stats.used), mib(stats.peak), mib(stats.total),
           mib(stats.total > stats.used ? stats.total - stats.used : 0));
}
