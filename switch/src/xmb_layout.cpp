#include "xmb_layout.hpp"

#include "log.hpp"

#include <algorithm>
#include <cmath>

namespace openxmb::switch_port {
namespace {

[[nodiscard]] bool nearly(float actual, float expected,
                          float tolerance = 0.001f) noexcept {
  return std::fabs(actual - expected) <= tolerance;
}

[[nodiscard]] bool check_layout(int width, int height, float expected_scale,
                                float expected_offset_x,
                                float expected_offset_y) noexcept {
  const xmb_layout layout = make_xmb_layout(width, height);
  const bool scale_ok = nearly(layout.scale, expected_scale);
  const bool offset_ok = nearly(layout.offset_x, expected_offset_x) &&
                         nearly(layout.offset_y, expected_offset_y);
  const bool corners_ok =
      nearly(layout.x(0.0), expected_offset_x) &&
      nearly(layout.y(0.0), expected_offset_y) &&
      nearly(layout.x(kLogicalWidth),
             expected_offset_x + static_cast<float>(kLogicalWidth) *
                                     expected_scale) &&
      nearly(layout.y(kLogicalHeight),
             expected_offset_y + static_cast<float>(kLogicalHeight) *
                                     expected_scale);

  const bool ok = scale_ok && offset_ok && corners_ok;
  log_line("[OpenXMB] xmb layout %dx%d: scale=%.6f offset=(%.2f,%.2f) %s",
           width, height, layout.scale, layout.offset_x, layout.offset_y,
           ok ? "ok" : "MISMATCH");
  return ok;
}

// The rounded-rectangle shader receives radius/border in framebuffer pixels,
// so 5c-2a must prove both values pass through the same logical transform as
// positions and sizes. 44 and 1.5 are the XMB focus-frame metrics.
[[nodiscard]] bool check_rounded_metrics(int width, int height,
                                         float expected_radius,
                                         float expected_border) noexcept {
  constexpr double radius = 44.0;
  constexpr double border = 1.5;
  const xmb_layout layout = make_xmb_layout(width, height);
  const bool ok = nearly(layout.width(radius), expected_radius) &&
                  nearly(layout.height(border), expected_border);
  log_line("[OpenXMB] xmb rounded %dx%d: radius %.4fpx border %.4fpx %s",
           width, height, layout.width(radius), layout.height(border),
           ok ? "ok" : "MISMATCH");
  return ok;
}

} // namespace

xmb_layout make_xmb_layout(int framebuffer_width,
                           int framebuffer_height) noexcept {
  if (framebuffer_width <= 0 || framebuffer_height <= 0) {
    return {};
  }

  const double width = static_cast<double>(framebuffer_width);
  const double height = static_cast<double>(framebuffer_height);
  const double scale =
      std::min(width / kLogicalWidth, height / kLogicalHeight);

  xmb_layout result;
  result.scale = static_cast<float>(scale);
  result.offset_x =
      static_cast<float>((width - kLogicalWidth * scale) * 0.5);
  result.offset_y =
      static_cast<float>((height - kLogicalHeight * scale) * 0.5);
  return result;
}

bool xmb_layout_self_test() noexcept {
  constexpr float two_thirds = 2.0f / 3.0f;
  bool ok = true;
  // Handheld drawable: 1280x720, the desktop canvas scales by 2/3.
  ok = check_layout(1280, 720, two_thirds, 0.0f, 0.0f) && ok;
  // Dock drawable: 1920x1080, one logical unit is one pixel.
  ok = check_layout(1920, 1080, 1.0f, 0.0f, 0.0f) && ok;
  // 4:3 safety case: pillarbox/letterbox must centre the 16:9 canvas.
  ok = check_layout(1280, 1024, two_thirds, 0.0f, 152.0f) && ok;
  // Rounded shapes: 44 logical radius / 1.5 logical border become 29.3333 px
  // / 1.0 px in handheld and 44 px / 1.5 px in dock.
  ok = check_rounded_metrics(1280, 720, 29.3333f, 1.0f) && ok;
  ok = check_rounded_metrics(1920, 1080, 44.0f, 1.5f) && ok;
  log_line("[OpenXMB] xmb layout self-test: %s", ok ? "ok" : "FAILED");
  return ok;
}

} // namespace openxmb::switch_port
