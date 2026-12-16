#pragma once

// One contained design space for the Switch XMB screen.
//
// The desktop XMB canvas always uses 1920x1080 logical coordinates and fits
// that canvas into the framebuffer with a uniform scale (letterbox/pillarbox
// on non-16:9 sizes). The Switch port draws the UI at the full drawable size
// and reuses exactly the same transform, so 720p and 1080p share one layout.

namespace openxmb::switch_port {

inline constexpr double kLogicalWidth = 1920.0;
inline constexpr double kLogicalHeight = 1080.0;

struct xmb_layout {
  float scale = 1.0f;
  float offset_x = 0.0f;
  float offset_y = 0.0f;

  [[nodiscard]] float x(double logical_x) const noexcept {
    return offset_x + static_cast<float>(logical_x * scale);
  }

  [[nodiscard]] float y(double logical_y) const noexcept {
    return offset_y + static_cast<float>(logical_y * scale);
  }

  [[nodiscard]] float width(double logical_width) const noexcept {
    return static_cast<float>(logical_width * scale);
  }

  [[nodiscard]] float height(double logical_height) const noexcept {
    return static_cast<float>(logical_height * scale);
  }
};

[[nodiscard]] xmb_layout make_xmb_layout(int framebuffer_width,
                                         int framebuffer_height) noexcept;

// Arithmetic checks for the two expected Switch drawable sizes (720p
// handheld, 1080p dock) plus a 4:3 letterbox case. The result is logged at
// startup; a failure does not stop rendering because the transform itself is
// still usable.
[[nodiscard]] bool xmb_layout_self_test() noexcept;

} // namespace openxmb::switch_port
