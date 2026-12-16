// Desktop startup boot scene for the Switch port.
//
// Milestones and the visible layers are the desktop values from
// src/xmb/presentation/boot_timeline.cpp and startup_overlay.cpp:
//   - identity text: 1.92 s .. 5.41 s, right-aligned at x=1764, y=530;
//   - photosensitivity warning: 7.665 s .. 12.53 s, hard cut;
//   - dark backdrop fades from 12.53 s to 15.9 s;
//   - root UI reveal starts at 15.9 s and is complete at 16.9 s.
// The warning body is the same English text as the desktop overlay. Text is
// shaped once at initialize(); render() only draws prepared ids.

module;

#include <array>
#include <string_view>

#include "xmb_layout.hpp"

export module openxmb.switch_boot;

import openxmb.switch_render;

export namespace openxmb::switch_port {

struct boot_milestones {
  static constexpr double wave_emerge_seconds = 0.8;
  static constexpr double identity_in_seconds = 1.92;
  static constexpr double identity_full_seconds = 2.66;
  static constexpr double identity_fade_seconds = 4.05;
  static constexpr double identity_out_seconds = 5.41;
  static constexpr double warning_in_seconds = 7.665;
  static constexpr double warning_out_seconds = 12.53;
  static constexpr double ui_in_seconds = 15.9;
  static constexpr double complete_seconds = 16.9;
};

struct boot_sample {
  double identity_alpha = 0.0;
  double warning_alpha = 0.0;
  double backdrop_alpha = 0.0;
  double ui_reveal = 0.0;
  bool complete = false;
};

[[nodiscard]] boot_sample sample_boot(double elapsed_seconds) noexcept;

// Desktop BootTimeline::sample() uses startup_wave_time(elapsed_seconds) for
// the ribbon phase. The function integrates the velocity envelope so the phase
// never jumps when the intro settles; the Switch port reuses it verbatim for
// Original-mode background time.
[[nodiscard]] double startup_wave_time(double elapsed_seconds) noexcept;

class boot_overlay {
 public:
  bool initialize(openxmb::render::renderer &renderer, int framebuffer_width,
                  int framebuffer_height);
  void resize(int framebuffer_width, int framebuffer_height) noexcept;
  [[nodiscard]] bool initialized() const noexcept { return initialized_; }

  // Draws the dark backdrop, identity and warning over the current frame.
  // Does nothing once the boot timeline is complete.
  void render(openxmb::render::renderer &renderer,
              double elapsed_seconds) const;

  // Releases the boot logo texture while the GL context is still alive.
  void shutdown(openxmb::render::renderer &renderer) noexcept;

 private:
  xmb_layout layout_{};
  int framebuffer_width_ = 0;
  int framebuffer_height_ = 0;
  int style_identity_ = -1;
  int style_warning_ = -1;
  int identity_text_ = -1;
  int warning_title_text_ = -1;
  std::array<int, 4> warning_body_text_{{-1, -1, -1, -1}};
  int warning_line_count_ = 0;
  // V10.3: the SwitchXMB wordmark replaces the text identity on the startup
  // screen. The shaped text stays as a fallback if the texture is missing.
  openxmb::render::texture identity_logo_{};
  bool initialized_ = false;
};

} // namespace openxmb::switch_port
