#include "curtain.hpp"

#include <switch.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>

void log_line(const char* format, ...);

extern "C" {
// Only buffers are registered with the graphics driver, nothing is drawn by it.
u32 __nx_nv_transfermem_size = 0x40000;
}

namespace xmb::home {
namespace {

constexpr int kWidth = 1280;
constexpr int kHeight = 720;
constexpr std::size_t kPixels = static_cast<std::size_t>(kWidth) * kHeight;
constexpr float kMelt = 0.26f;       // seconds
constexpr float kPatience = 14.0f;   // the menu should be there long before

std::atomic<bool> g_on{false};
std::atomic<std::uint32_t> g_top{0}, g_bottom{0};
std::atomic<std::uint32_t> g_order{0};   // counts raise()
std::atomic<std::uint32_t> g_dropped{0};  // the order that is over
std::atomic<bool> g_from_game{false};
UEvent g_wake;
Thread g_thread;

Framebuffer g_buffers;
std::uint32_t* g_game = nullptr;    // the picture of the game
std::uint32_t* g_canvas = nullptr;  // what is being painted
std::array<std::uint32_t, kHeight> g_rows;  // the colours of the theme

float smooth(float t) {
  t = std::clamp(t, 0.0f, 1.0f);
  return t * t * (3.0f - 2.0f * t);
}

// Both channels of a pair at once; `amount` is 0..256 of `b`.
inline std::uint32_t mix(std::uint32_t a, std::uint32_t b, std::uint32_t amount) {
  const std::uint32_t keep = 256 - amount;
  const std::uint32_t rb = ((a & 0xFF00FFu) * keep + (b & 0xFF00FFu) * amount) >> 8 & 0xFF00FFu;
  const std::uint32_t g = ((a >> 8 & 0xFFu) * keep + (b >> 8 & 0xFFu) * amount) & 0xFF00u;
  return 0xFF000000u | rb | g;
}

void make_rows() {
  const std::uint32_t top = g_top, bottom = g_bottom;
  for (int y = 0; y < kHeight; ++y) {
    const float t = static_cast<float>(y) / (kHeight - 1);
    std::uint32_t pixel = 0xFF000000u;
    for (int channel = 0; channel < 3; ++channel) {
      const int shift = 16 - channel * 8;  // 0xRRGGBB
      const float a = static_cast<float>(top >> shift & 0xFF);
      const float b = static_cast<float>(bottom >> shift & 0xFF);
      pixel |= static_cast<std::uint32_t>(std::lround(a + (b - a) * t)) << (channel * 8);  // RGBA in memory
    }
    g_rows[static_cast<std::size_t>(y)] = pixel;
  }
}

// The layout the display controller reads: blocks of 16 pieces, 64 bytes by 8
// rows each, with the bytes of a piece in "16Bx2" order.
void to_blocks(std::uint8_t* out, const std::uint8_t* in, std::size_t stride) {
  constexpr int kPieces = 16;
  for (int block_y = 0; block_y < kHeight; block_y += 8 * kPieces) {
    for (std::size_t x = 0; x < stride; x += 64) {
      for (int piece = 0; piece < kPieces; ++piece, out += 512) {
        const int y = block_y + piece * 8;
        if (y >= kHeight) continue;
        const std::uint8_t* from = in + static_cast<std::size_t>(y) * stride + x;
        for (std::uint32_t i = 0; i < 32; ++i) {
          const std::uint32_t row = (i >> 1 & 6) | (i & 1);
          const std::uint32_t column = (i << 3 & 0x10) | (i << 1 & 0x20);
          std::memcpy(out + i * 16, from + row * stride + column, 16);
        }
      }
    }
  }
}

}  // namespace

void Curtain::set(bool on, std::uint32_t top, std::uint32_t bottom) {
  g_top = top;
  g_bottom = bottom;
  g_on = on;
  if (!on || started_) return;
  started_ = true;
  ueventCreate(&g_wake, true);
  if (R_FAILED(threadCreate(&g_thread, &Curtain::run, this, nullptr, 0x10000, 45, -2)) ||
      R_FAILED(threadStart(&g_thread))) {
    log_line("curtain: no thread");
    g_on = false;
  }
}

void Curtain::raise(bool from_game) {
  if (!g_on || !started_) return;
  g_from_game = from_game;
  ++g_order;
  ueventSignal(&g_wake);
}

void Curtain::drop() { g_dropped = g_order.load(); }

void Curtain::run(void* self) { static_cast<Curtain*>(self)->work(); }

// Like nwindowGetDefault(), which would stop the whole service on an error.
bool Curtain::open() {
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
    log_line("curtain: %s -> 0x%x, the menu opens without it", step, result);
    return false;
  }
  const std::size_t bytes = (kPixels * 4 + 0xFFF) & ~std::size_t{0xFFF};
  g_game = static_cast<std::uint32_t*>(std::aligned_alloc(0x1000, bytes));
  g_canvas = static_cast<std::uint32_t*>(std::aligned_alloc(0x1000, bytes));
  if (g_game == nullptr || g_canvas == nullptr || g_buffers.stride != kWidth * 4) {
    log_line("curtain: no memory, the menu opens without it");
    return false;
  }
  log_line("curtain: ready");
  return true;
}

bool Curtain::show(const std::uint32_t* linear) {
  NWindow* window = g_buffers.win;
  s32 slot = -1;
  NvMultiFence fence;
  if (R_FAILED(nwindowDequeueBuffer(window, &slot, &fence))) return false;
  (void)nvMultiFenceWait(&fence, 100'000);
  auto* out = static_cast<std::uint8_t*>(g_buffers.buf) + static_cast<std::size_t>(slot) * g_buffers.fb_size;
  to_blocks(out, reinterpret_cast<const std::uint8_t*>(linear), g_buffers.stride);
  armDCacheFlush(out, g_buffers.fb_size);
  return R_SUCCEEDED(nwindowQueueBuffer(window, slot, nullptr));
}

// `picture`: how much of the game is left.
void Curtain::paint(float picture, float waves, float seconds) {
  const auto colour = static_cast<std::uint32_t>(std::lround(256.0f * (1.0f - picture)));
  for (int y = 0; y < kHeight; ++y) {
    std::uint32_t* to = g_canvas + static_cast<std::size_t>(y) * kWidth;
    const std::uint32_t row = g_rows[static_cast<std::size_t>(y)];
    if (colour >= 256) {
      std::fill(to, to + kWidth, row);
    } else {
      const std::uint32_t* from = g_game + static_cast<std::size_t>(y) * kWidth;
      for (int x = 0; x < kWidth; ++x) to[x] = mix(from[x], row, colour);
    }
  }
  if (waves <= 0.004f) return;
  // Two folds of light, the same place and pace as the waves of the menu.
  for (int fold = 0; fold < 2; ++fold) {
    const float lag = static_cast<float>(fold) * 1.7f;
    for (int x = 0; x < kWidth; ++x) {
      const float u = static_cast<float>(x) / kWidth;
      const float middle = 372.0f + 46.0f * std::sin(u * 4.1f + seconds * 0.50f + lag) +
                           20.0f * std::sin(u * 8.7f - seconds * 0.36f + lag * 2.0f);
      const float half = 26.0f + 18.0f * std::sin(u * 5.3f + seconds * 0.42f + lag * 1.4f);
      const float light = waves * 46.0f * smooth(u * 4.0f) * smooth((1.0f - u) * 4.0f);
      const int from = std::max(0, static_cast<int>(middle - half));
      const int to = std::min(kHeight - 1, static_cast<int>(middle + half));
      for (int y = from; y <= to; ++y) {
        const float d = (static_cast<float>(y) - middle) / half;
        const float edge = d * d;
        const auto amount = static_cast<std::uint32_t>(light * (0.35f + 0.65f * edge) * smooth((1.0f - std::abs(d)) * 6.0f));
        std::uint32_t& pixel = g_canvas[static_cast<std::size_t>(y) * kWidth + static_cast<std::size_t>(x)];
        pixel = mix(pixel, 0xFFFFFFFFu, amount);
      }
    }
  }
}

void Curtain::work() {
  bool usable = open();
  std::uint32_t done = 0;
  while (true) {
    (void)waitSingle(waiterForUEvent(&g_wake), UINT64_MAX);
    const std::uint32_t order = g_order;
    if (!usable || order == done) continue;
    done = order;
    const u64 since = armGetSystemTick();
    const auto seconds = [since] { return static_cast<float>(armTicksToNs(armGetSystemTick() - since)) * 1e-9f; };
    make_rows();
    bool picture = false;
    if (g_from_game) {
      bool there = false;
      const Result result = appletGetLastApplicationCaptureImageEx(g_game, kPixels * 4, &there);
      picture = R_SUCCEEDED(result) && there;
      if (!picture) log_line("curtain: picture of the game -> 0x%x", result);
    }
    int frames = 0;
    float first = 0.0f;
    const auto wanted = [order] { return g_order == order && g_dropped != order; };
    while (wanted()) {
      const float t = seconds();
      if (t > kPatience) break;
      paint(picture ? 1.0f - smooth(t / kMelt) : 0.0f, smooth((t - kMelt) / 0.7f), t);
      if (!show(g_canvas)) {
        log_line("curtain: the screen refused a picture");
        usable = false;
        break;
      }
      if (++frames == 1) first = seconds();
    }
    // What stays behind the menu is black, as it was without all this.
    if (usable) {
      std::fill(g_canvas, g_canvas + kPixels, 0xFF000000u);
      usable = show(g_canvas);
    }
    log_line("curtain: first picture after %d ms, %d pictures in %d ms", static_cast<int>(first * 1000.0f), frames,
             static_cast<int>(seconds() * 1000.0f));
  }
}

}  // namespace xmb::home
