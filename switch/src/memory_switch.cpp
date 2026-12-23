// Puts PageHeap behind malloc() on the console: everything from 64 KB on comes
// in whole pages from the end of the memory, the rest stays with newlib. The
// linker sends the calls here (-wrap in CMakeLists.txt), also those of Mesa,
// FFmpeg and SDL.
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE 1  // sbrk()
#endif
#include "lasting.hpp"
#include "launcher/video.hpp"
#include "log.hpp"
#include "memory_stats.hpp"
#include "page_heap.hpp"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <malloc.h>
#include <reent.h>
#include <switch.h>
#include <unistd.h>

DriverRefusal g_refusal;

extern "C" {
extern char* fake_heap_end;
void* __real__malloc_r(_reent*, std::size_t);
void __real__free_r(_reent*, void*);
void* __real__realloc_r(_reent*, void*, std::size_t);
void* __real__memalign_r(_reent*, std::size_t, std::size_t);
void __malloc_lock(_reent*);
void __malloc_unlock(_reent*);
}

namespace {

constexpr std::size_t kLarge = 64u << 10;
constexpr std::size_t kReserve = 4u << 20;  // the graphics driver does not survive a refusal
constexpr std::size_t kApart = 1u << 20;    // always left for the small allocations

xmb::PageHeap g_pages;
bool g_opened = false;
bool g_plain = false;  // newlib looks at what it got: only its own memory will do
thread_local int g_must = 0;
std::size_t g_lasting = 0;  // bytes, for the log

bool lasts(std::size_t size) { return size >= kLarge && LastingMemory::depth > 0; }

class Lock {
 public:
  explicit Lock(_reent* r) : r_(r) { __malloc_lock(r_); }
  ~Lock() { __malloc_unlock(r_); }
  Lock(const Lock&) = delete;
  Lock& operator=(const Lock&) = delete;

 private:
  _reent* r_;
};

std::uintptr_t top() { return reinterpret_cast<std::uintptr_t>(sbrk(0)); }

// Under the lock of malloc, like everything that touches g_pages.
void* large(std::size_t size, std::size_t alignment, std::size_t apart) {
  if (!g_opened) {
    g_opened = true;
    g_pages.open(top(), reinterpret_cast<std::uintptr_t>(fake_heap_end), kReserve);
    if (g_pages.opened()) fake_heap_end = reinterpret_cast<char*>(g_pages.low());
  }
  void* const out = g_pages.take(size, alignment, top() + apart, g_must > 0);
  if (out != nullptr) fake_heap_end = reinterpret_cast<char*>(g_pages.low());
  return out;
}

void let_go(void* pointer) {
  g_pages.give_back(pointer);
  fake_heap_end = reinterpret_cast<char*>(g_pages.low());
}

}  // namespace

extern "C" {

void* __wrap__malloc_r(_reent* r, std::size_t size) {
  const Lock lock(r);
  const bool lasting = lasts(size);
  if (size < kLarge || g_plain || lasting) {
    void* const small = __real__malloc_r(r, size);
    if (small != nullptr && lasting) g_lasting += size;
    if (small != nullptr || g_plain || size == 0) return small;
  }
  void* const out = large(size, 0, size < kLarge ? 0 : kApart);
  r->_errno = out != nullptr ? r->_errno : ENOMEM;
  return out;
}

void __wrap__free_r(_reent* r, void* pointer) {
  if (pointer == nullptr) return;
  const Lock lock(r);
  if (g_pages.owns(pointer)) {
    let_go(pointer);
  } else {
    __real__free_r(r, pointer);
  }
}

void* __wrap__calloc_r(_reent* r, std::size_t count, std::size_t size) {
  std::size_t whole = 0;
  if (__builtin_mul_overflow(count, size, &whole)) {
    r->_errno = ENOMEM;
    return nullptr;
  }
  void* const out = __wrap__malloc_r(r, whole);
  if (out != nullptr) std::memset(out, 0, whole);
  return out;
}

void* __wrap__memalign_r(_reent* r, std::size_t alignment, std::size_t size) {
  const Lock lock(r);
  const bool lasting = lasts(size);
  if (size + alignment + 64 < kLarge || lasting) {
    g_plain = true;
    void* const small = __real__memalign_r(r, alignment, size);
    g_plain = false;
    if (small != nullptr && lasting) g_lasting += size;
    if (small != nullptr || size == 0) return small;
  }
  void* const out = large(size, alignment, size < kLarge ? 0 : kApart);
  r->_errno = out != nullptr ? r->_errno : ENOMEM;
  return out;
}

void* __wrap__realloc_r(_reent* r, void* pointer, std::size_t size) {
  if (pointer == nullptr) return __wrap__malloc_r(r, size);
  const Lock lock(r);
  const bool ours = g_pages.owns(pointer);
  if (!ours && size < kLarge) return __real__realloc_r(r, pointer, size);
  if (ours && size >= kLarge / 2 && g_pages.resize(pointer, size)) {
    fake_heap_end = reinterpret_cast<char*>(g_pages.low());
    return pointer;
  }
  // newlib keeps the size of a block in front of it, the lowest bits are flags.
  const std::size_t had =
      ours ? g_pages.size_of(pointer)
           : (static_cast<const std::size_t*>(pointer)[-1] & ~std::size_t{3}) - sizeof(std::size_t);
  void* const out = __wrap__malloc_r(r, size);
  if (out == nullptr) return nullptr;
  std::memcpy(out, pointer, had < size ? had : size);
  __wrap__free_r(r, pointer);
  return out;
}

// The driver goes on with a random address when there is no memory for what it
// draws with, so these few allocations may use the reserve.
struct nouveau_bo;
struct nouveau_device;
union nouveau_bo_config;
void* __real_nouveau_mm_allocate(void* cache, std::uint32_t size, nouveau_bo** bo, std::uint32_t* offset);
void* __wrap_nouveau_mm_allocate(void* cache, std::uint32_t size, nouveau_bo** bo, std::uint32_t* offset) {
  ++g_must;
  void* const out = __real_nouveau_mm_allocate(cache, size, bo, offset);
  --g_must;
  return out;
}

// Scratch memory of the shaders: 64 threads of 66 KB for every processor of the
// graphics chip. Mesa does not know this chip and counts 8 of them, there are 2
// (as in the Linux driver for the same Tegra X1): 34 MB become 8.
int __real_nouveau_bo_new(nouveau_device* device, std::uint32_t flags, std::uint32_t align, std::uint64_t size,
                          nouveau_bo_config* config, nouveau_bo** bo);
int __wrap_nouveau_bo_new(nouveau_device* device, std::uint32_t flags, std::uint32_t align, std::uint64_t size,
                          nouveau_bo_config* config, nouveau_bo** bo) {
  constexpr std::uint64_t kProcessor = 0x408000;
  constexpr std::uint64_t kAlign = 0x20000;
  constexpr std::uint64_t kEight = (kProcessor * 8 + kAlign - 1) & ~(kAlign - 1);
  if (align == kAlign && size == kEight) size = (kProcessor * 2 + kAlign - 1) & ~(kAlign - 1);
  int result = __real_nouveau_bo_new(device, flags, align, size, config, bo);
  if (result == 0) return 0;
  g_refusal.code = result;
  g_refusal.size = static_cast<unsigned>(size);
  g_refusal.tries = 0;
  if (g_must == 0) return result;
  // Mesa would take the next buffer out of an empty list. The film behind the
  // menu gives its memory back within a picture or two.
  xmb::VideoPlayer::give_way();
  for (unsigned i = 1; i <= 100 && result != 0; ++i) {
    svcSleepThread(5'000'000);
    g_refusal.tries = i;
    result = __real_nouveau_bo_new(device, flags, align, size, config, bo);
  }
  if (result != 0) ++g_refusal.lost;
  return result;
}

}  // extern "C"

HeapState heap_state() {
  const Lock lock(_REENT);
  HeapState out;
  const auto end = reinterpret_cast<std::uintptr_t>(fake_heap_end);
  const std::size_t middle = end > top() ? end - top() : 0;
  const xmb::PageHeap::Sum pages = g_pages.sum();
  out.small_free = static_cast<std::size_t>(mallinfo().fordblks);
  out.free = middle + pages.free + out.small_free;
  out.largest = pages.largest > middle ? pages.largest : middle;
  out.pages_used = pages.used;
  out.reserve_touched = pages.reserve_touched;
  return out;
}

std::size_t heap_free() {  // what a large block can be made of
  const HeapState state = heap_state();
  return state.free - state.small_free;
}

void log_large_blocks() {
  constexpr std::size_t kShown = 24;
  std::size_t sizes[kShown]{};
  std::size_t count = 0;
  std::size_t rest = 0;
  {
    const Lock lock(_REENT);
    g_pages.each_used([&](const void*, std::size_t size) {
      if (size >= (1u << 20) && count < kShown) {
        sizes[count++] = size;
      } else {
        rest += size;
      }
    });
  }
  char line[400] = "";
  std::size_t at = 0;
  for (std::size_t i = 0; i < count && at + 12 < sizeof(line); ++i) {
    at += static_cast<std::size_t>(
        std::snprintf(line + at, sizeof(line) - at, " %.1f", static_cast<double>(sizes[i]) / (1024.0 * 1024.0)));
  }
  log_line("[mem] blocks of a megabyte and more:%s, smaller ones together %zu MB, for drawing %zu MB", line, rest >> 20, g_lasting >> 20);
}
