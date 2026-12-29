#include "start_switch.hpp"

#include "clock_door.hpp"
#include "log.hpp"
#include "log_files.hpp"

#include <switch.h>

#include <cstdio>

// The linker leads the calls of libnx here (CMakeLists.txt).
extern "C" {
void __real___libnx_init_time(void);
Result __real_timeGetCurrentTime(TimeType type, u64* out);
void NX_NORETURN __real_diagAbortWithResult(Result result);

Result __wrap_timeInitialize(void);
void __wrap___libnx_init_time(void);
Result __wrap_timeGetCurrentTime(TimeType type, u64* out);
void NX_NORETURN __wrap_diagAbortWithResult(Result result);
}

namespace {

constexpr u64 kOldDate = 1798588800;  // 30 Dec 2026: without any time nothing that waits or downloads works
Result g_trouble = 0;
bool g_counting = false;  // the program has a time to count from
bool g_old_date = false;
int g_tries = 5;
u64 g_asked = 0;

}  // namespace

// Nothing to keep open: the time is read once and counted from there.
Result __wrap_timeInitialize(void) { return 0; }

void __wrap___libnx_init_time(void) {
  const xmb::ClockDoor door(xmb::ClockDoor::kUser, xmb::ClockDoor::kZone, "time:u", g_tries);
  if (R_FAILED(door.result())) {
    if (g_counting) return;  // goes on as before
    g_trouble = door.result();
    g_old_date = true;
  } else {
    g_trouble = 0;
  }
  __real___libnx_init_time();
  g_old_date = false;
  g_counting = true;
}

Result __wrap_timeGetCurrentTime(TimeType type, u64* out) {
  if (g_old_date) {
    *out = kOldDate;
    return 0;
  }
  return __real_timeGetCurrentTime(type, out);
}

// Before main() nobody would learn of it. After it the log is open.
void __wrap_diagAbortWithResult(Result result) {
  static bool told = false;
  if (!told) {
    told = true;
    if (log_file_open()) {
      log_line("[start] stopped by libnx: 0x%08x", result);
      log_flush();
    } else if (R_SUCCEEDED(smInitialize()) && R_SUCCEEDED(fsInitialize())) {
      if (fsdevGetDeviceFileSystem("sdmc") == nullptr) (void)fsdevMountSdmc();
      if (xmb::logs_wanted()) {
        if (std::FILE* file = std::fopen("sdmc:/switch/SwitchXMB/logs/menu.txt", "a"); file != nullptr) {
          std::fprintf(file, "[start] SwitchXMB " XMB_VERSION " stopped before its start: %04u-%04u (0x%08x)\n", 2000 + R_MODULE(result),
                       R_DESCRIPTION(result), result);
          std::fclose(file);
        }
      }
    }
  }
  __real_diagAbortWithResult(result);
}

std::uint32_t clock_trouble() { return g_trouble; }

void mend_clock() {
  if (g_trouble == 0 || armTicksToNs(armGetSystemTick() - g_asked) < 2'000'000'000ULL) return;
  g_asked = armGetSystemTick();
  g_tries = 1;
  __wrap___libnx_init_time();  // without room the time counts on as before
  g_tries = 5;
  if (g_trouble == 0) log_line("[xmb] the clock is right now");
}
