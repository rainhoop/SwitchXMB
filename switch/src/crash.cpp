#include "crash.hpp"

#include "log.hpp"
#include "memory_stats.hpp"
#include "paths.hpp"

#include <switch.h>

#include <algorithm>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <exception>

// Places in the report are offsets in SwitchXMB.elf:
//   aarch64-none-elf-addr2line -Cfpie SwitchXMB.elf 0x...
extern "C" {
extern __attribute__((visibility("hidden"))) char __start__;
alignas(16) u8 __nx_exception_stack[0x8000];
u64 __nx_exception_stack_size = sizeof(__nx_exception_stack);
void __libnx_exception_handler(ThreadExceptionDump* dump);
void diagAbortWithResult(Result result);
[[noreturn]] void __wrap_fatalThrow(Result result);
[[noreturn]] void __wrap_abort(void);
}

std::atomic<std::size_t> g_free_heap{0};

namespace {

std::atomic<bool> g_failed{false};
UEvent g_event;
Thread g_guard;
bool g_guarded = false;

// Nothing here allocates or takes a lock of the C library: either may be what
// the failed thread was in the middle of.
char g_text[8192];
std::size_t g_used = 0;

[[gnu::format(printf, 1, 2)]] void add(const char* format, ...) {
  va_list args;
  va_start(args, format);
  const int wrote = std::vsnprintf(g_text + g_used, sizeof(g_text) - g_used, format, args);
  va_end(args);
  if (wrote > 0) g_used = std::min(sizeof(g_text) - 1, g_used + static_cast<std::size_t>(wrote));
}

void add_place(const char* name, u64 address) {
  add("%s +0x%llx\n", name,
      static_cast<unsigned long long>(address - reinterpret_cast<std::uintptr_t>(&__start__)));
}

bool readable(u64 address) {
  MemoryInfo info{};
  u32 page = 0;
  return (address & 7) == 0 && address >= 0x1000 && R_SUCCEEDED(svcQueryMemory(&info, &page, address)) &&
         (info.perm & Perm_R) != 0 && address + 16 <= info.addr + info.size;
}

void add_calls(u64 frame) {
  for (int i = 0; i < 24 && readable(frame); ++i) {
    const u64* words = reinterpret_cast<const u64*>(frame);
    if (words[1] == 0) return;
    add_place(" from", words[1]);
    if (words[0] <= frame) return;
    frame = words[0];
  }
}

void write_report() {
  if (!log_file_open()) return;  // turned off in the settings
  char path[FS_MAX_PATH] = "/switch/SwitchXMB/logs/crash.txt";
  FsFileSystem* card = fsdevGetDeviceFileSystem("sdmc");
  if (card == nullptr) return;
  FsFile file;
  s64 size = 0;
  const auto open = [&] { return R_SUCCEEDED(fsFsOpenFile(card, path, FsOpenMode_Write | FsOpenMode_Append, &file)); };
  bool opened = open();
  if (opened && (R_FAILED(fsFileGetSize(&file, &size)) || size > 48 * 1024)) {  // a dozen of them: begin again
    fsFileClose(&file);
    (void)fsFsDeleteFile(card, path);
    opened = false;
    size = 0;
  }
  if (!opened && (R_FAILED(fsFsCreateFile(card, path, 0, 0)) || !open())) return;
  (void)fsFileWrite(&file, size, g_text, g_used, FsWriteOption_Flush);
  fsFileClose(&file);
}

// The first failure is the cause; what other threads run into afterwards is not.
void begin(const char* what) {
  if (g_failed.exchange(true)) {
    if (!g_guarded) svcExitProcess();
    while (true) svcSleepThread(1'000'000'000);
  }
  if (g_guarded) ueventSignal(&g_event);
  add("\n---- %s\nSwitchXMB " XMB_VERSION "\n%s\nfree memory %llu MB\n", log_stamp(), what,
      static_cast<unsigned long long>(g_free_heap.load() >> 20));
}

[[noreturn]] void finish() {
  if (g_refusal.code != 0) {
    add("the driver was refused %u KB: %d, tries %u, in vain %u\n", g_refusal.size.load() >> 10, g_refusal.code.load(),
        g_refusal.tries.load(), g_refusal.lost.load());
  }
  add("--- log\n%s", log_tail());
  write_report();
  svcExitProcess();
  __builtin_unreachable();
}

[[noreturn]] void stopped(const char* who, Result result, void* from, void* frame) {
  begin(who);
  add("result 0x%x\n", result);
  add_place("at", reinterpret_cast<std::uintptr_t>(from));
  add_calls(reinterpret_cast<std::uintptr_t>(frame));
  finish();
}

[[noreturn]] void terminated() {
  begin("an exception nobody handled");
  if (const std::exception_ptr now = std::current_exception()) {
    try {
      std::rethrow_exception(now);
    } catch (const std::exception& error) {
      add("%s\n", error.what());
    } catch (...) {
    }
  }
  add_calls(reinterpret_cast<std::uintptr_t>(__builtin_frame_address(0)));
  finish();
}

// Should writing the report get stuck, the process ends all the same.
void guard(void*) {
  (void)waitSingle(waiterForUEvent(&g_event), UINT64_MAX);
  if (!g_failed) return;
  svcSleepThread(1'500'000'000);
  svcExitProcess();
}

}  // namespace

void install_crash_handler() {
  std::set_terminate(terminated);
  ueventCreate(&g_event, false);
  g_guarded = R_SUCCEEDED(threadCreate(&g_guard, guard, nullptr, nullptr, 0x4000, 0x2B, -2)) &&
              R_SUCCEEDED(threadStart(&g_guard));
}

void remove_crash_handler() {
  if (!g_guarded) return;
  ueventSignal(&g_event);
  (void)threadWaitForExit(&g_guard);
  (void)threadClose(&g_guard);
  g_guarded = false;
}

void __libnx_exception_handler(ThreadExceptionDump* dump) {
  begin("a fault in the program");
  add("kind 0x%x, address 0x%llx\n", dump->error_desc, static_cast<unsigned long long>(dump->far.x));
  add_place("at", dump->pc.x);
  add_place(" from", dump->lr.x);
  add_calls(dump->fp.x);
  finish();
}

// libnx stops here when it is used wrongly.
void diagAbortWithResult(Result result) {
  stopped("libnx stopped the program", result, __builtin_return_address(0), __builtin_frame_address(0));
}

// Mesa stops here when it cannot draw, and would take the console down.
void __wrap_fatalThrow(Result result) {
  stopped("the graphics driver stopped the program", result, __builtin_return_address(0),
          __builtin_frame_address(0));
}

void __wrap_abort(void) {
  stopped("a library stopped the program", 0, __builtin_return_address(0), __builtin_frame_address(0));
}
