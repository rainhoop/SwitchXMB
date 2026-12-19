#include "backdrop.hpp"

#include <switch.h>

#include <algorithm>

void log_line(const char* format, ...);

extern "C" {
// Only buffers are registered with the graphics driver, nothing is drawn by it.
u32 __nx_nv_transfermem_size = 0x40000;
}

namespace xmb::home {
namespace {

constexpr u32 kWidth = 640;  // black needs no more; the screen stretches it
constexpr u32 kHeight = 360;

UEvent g_wake;
Thread g_thread;
Framebuffer g_buffers;

// Like nwindowGetDefault(), which would stop the whole service on an error.
bool open_window() {
  static ViDisplay display;
  static ViLayer layer;
  static NWindow window;
  const char* step = "vi";
  Result result = viInitialize(ViServiceType_Default);
  if (R_SUCCEEDED(result)) step = "display", result = viOpenDefaultDisplay(&display);
  if (R_SUCCEEDED(result)) step = "layer", result = viCreateLayer(&display, &layer);
  if (R_SUCCEEDED(result)) step = "scaling", result = viSetLayerScalingMode(&layer, ViScalingMode_FitToLayer);
  if (R_SUCCEEDED(result)) step = "window", result = nwindowCreateFromLayer(&window, &layer);
  if (R_SUCCEEDED(result)) step = "size", result = nwindowSetDimensions(&window, kWidth, kHeight);
  if (R_SUCCEEDED(result)) {
    step = "buffers";
    result = framebufferCreate(&g_buffers, &window, kWidth, kHeight, PIXEL_FORMAT_RGBA_8888, 2);
  }
  if (R_FAILED(result)) {
    log_line("backdrop: %s -> 0x%x, the menu opens without it", step, result);
    return false;
  }
  auto* pixels = static_cast<u32*>(g_buffers.buf);
  const std::size_t bytes = std::size_t{g_buffers.fb_size} * 2;
  std::fill(pixels, pixels + bytes / sizeof(u32), 0xFF000000u);  // the same in any order of pixels
  armDCacheFlush(pixels, bytes);
  return true;
}

// A window that is not on the screen may keep its pictures, and asking for
// another then waits. So all of this stays on a thread of its own.
void work(void*) {
  bool usable = open_window();
  bool first = true;
  while (usable) {
    s32 slot = -1;
    NvMultiFence fence;
    Result result = nwindowDequeueBuffer(g_buffers.win, &slot, &fence);
    if (R_SUCCEEDED(result)) {
      (void)nvMultiFenceWait(&fence, 100'000);
      result = nwindowQueueBuffer(g_buffers.win, slot, nullptr);
    }
    if (first || R_FAILED(result)) log_line("backdrop: black picture -> 0x%x", result);
    first = false;
    usable = R_SUCCEEDED(result);
    if (usable) (void)waitSingle(waiterForUEvent(&g_wake), UINT64_MAX);
  }
}

}  // namespace

void Backdrop::show() {
  if (started_) {
    ueventSignal(&g_wake);
    return;
  }
  started_ = true;
  ueventCreate(&g_wake, true);
  if (R_FAILED(threadCreate(&g_thread, work, nullptr, nullptr, 0x4000, 45, -2)) || R_FAILED(threadStart(&g_thread))) {
    log_line("backdrop: no thread");
  }
}

}  // namespace xmb::home
