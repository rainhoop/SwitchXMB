// Status bar for the root XMB screen (step 5c-2c-2).
//
// Mirrors the desktop status bar (openxmb.xmb.status_bar_renderer):
//   - the top-right glass U-frame from frame() in
//     shaders/image_renderer.glass.frag;
//   - the analogue clock face and the compact "day/month hour:minute" text;
//   - the Switch-specific battery indicator from the psm service;
//   - real button glyphs (assets/shell/icons/icon_button_default_*) for the
//     bottom hint strip instead of the old text legend.
//
// Everything that shapes or allocates happens in initialize()/update(); the
// render calls only draw pre-shaped text ids and preloaded textures, so the
// render loop never allocates.

module;

#include <array>
#include <cstdint>
#include <string_view>

#include "xmb_layout.hpp"

export module openxmb.switch_status_bar;

import openxmb.switch_render;

export namespace openxmb::switch_port {

class status_bar {
 public:
  status_bar() = default;
  ~status_bar() = default;

  status_bar(const status_bar &) = delete;
  status_bar &operator=(const status_bar &) = delete;

  // timeInitialize() + psmInitialize(), glyph textures and text styles.
  // Requires a current GLES context and a mounted romfs.
  bool initialize(openxmb::render::renderer &renderer, int framebuffer_width,
                  int framebuffer_height);

  void resize(int framebuffer_width, int framebuffer_height) noexcept;

  // Reads the clock and the battery. Called about once per second; no shaping
  // and no allocation.
  void update() noexcept;

  // Glass frame; belongs to the rounded pass so the GPU timer fills that
  // column with status-bar work.
  void render_frame(openxmb::render::renderer &renderer) const;
  // Clock, battery and the button-glyph hint strip; belongs to the UI pass.
  void render_content(openxmb::render::renderer &renderer) const;

  void shutdown(openxmb::render::renderer &renderer) noexcept;

  [[nodiscard]] bool enabled() const noexcept { return enabled_; }
  void set_enabled(bool value) noexcept { enabled_ = value; }
  // Flips the switch and returns the new state.
  bool toggle() noexcept;

  // Bottom button hints (glyphs + labels). Desktop draws them unconditionally;
  // the port keeps them off by default (stage A6) and exposes an explicit
  // toggle so the clean XMB screen is the default.
  [[nodiscard]] bool hints_enabled() const noexcept { return hints_enabled_; }
  void set_hints_enabled(bool value) noexcept { hints_enabled_ = value; }
  bool toggle_hints() noexcept;
  // V10.8: the PS3-style "△ : Menu" pill at the bottom right. main.cpp sets
  // this when the focused row owns an options list. It is drawn only while the
  // full button legend is hidden, so the two never appear together.
  void set_context_hint(bool value) noexcept { context_hint_ = value; }
  [[nodiscard]] bool context_hint() const noexcept { return context_hint_; }
  [[nodiscard]] bool initialized() const noexcept { return initialized_; }
  // V10.7: reference status-bar layout (0 classic .. 4 icons). main.cpp
  // persists the same value through config.txt.
  void set_style(int style) noexcept { style_ = style; }
  [[nodiscard]] int style() const noexcept { return style_; }
  [[nodiscard]] bool time_valid() const noexcept { return time_valid_; }
  [[nodiscard]] int year() const noexcept { return year_; }
  [[nodiscard]] int day() const noexcept { return day_; }
  [[nodiscard]] int month() const noexcept { return month_; }
  [[nodiscard]] int hour() const noexcept { return hour_; }
  [[nodiscard]] int minute() const noexcept { return minute_; }
  [[nodiscard]] int second() const noexcept { return second_; }
  [[nodiscard]] int battery_percent() const noexcept { return battery_; }
  [[nodiscard]] bool charging() const noexcept { return charging_; }

 private:
  enum class glyph : int {
    up = 0,
    down,
    left,
    right,
    ok,
    cancel,
    options,
    count,
  };
  static constexpr int kGlyphCount = static_cast<int>(glyph::count);
  static constexpr int kLabelCount = 5;
  static constexpr int kWeekdayCount = 7;
  // '0'..'9' then ':', '/', '%', ' '.
  static constexpr int kDigitCount = 14;
  static constexpr int kColonIndex = 10;
  static constexpr int kSlashIndex = 11;
  static constexpr int kPercentIndex = 12;
  static constexpr int kSpaceIndex = 13;

  [[nodiscard]] const openxmb::render::texture *glyph_texture(
      glyph value) const noexcept;

  [[nodiscard]] float clock_text_width(
      openxmb::render::renderer &renderer, bool weekday) const;
  void draw_clock_text(openxmb::render::renderer &renderer, float right,
                       float baseline, bool weekday) const;
  // 0 = Sunday, matches the short weekday table.
  [[nodiscard]] int weekday_index() const noexcept;
  void draw_icon_style(openxmb::render::renderer &renderer, float right,
                       float center_y) const;
  void draw_clock_face(openxmb::render::renderer &renderer) const;
  void draw_clock_face_at(openxmb::render::renderer &renderer, float center_x,
                          float center_y) const;
  void draw_battery(openxmb::render::renderer &renderer, float right,
                    float center_y) const;
  void draw_hints(openxmb::render::renderer &renderer) const;
  void draw_context_hint(openxmb::render::renderer &renderer) const;

  xmb_layout layout_{};
  bool initialized_ = false;
  bool enabled_ = true;
  bool hints_enabled_ = false;
  bool context_hint_ = false;
  bool time_ready_ = false;
  bool psm_ready_ = false;
  int style_ = 0;

  int year_ = 2026;
  int day_ = 1;
  int month_ = 1;
  int hour_ = 0;
  int minute_ = 0;
  int second_ = 0;
  int battery_ = -1;
  bool charging_ = false;
  bool time_valid_ = false;
  bool time_failed_ = false;
  bool battery_failed_ = false;

  int label_style_ = -1;
  int clock_style_ = -1;
  std::array<int, kDigitCount> digit_text_{};
  std::array<int, kLabelCount> label_text_{};
  std::array<int, kWeekdayCount> weekday_text_{};
  int pair_text_ = -1;
  // V10.8: ": " for the bottom-right action pill ("△ : Menu").
  int colon_text_ = -1;
  std::array<openxmb::render::texture, kGlyphCount> glyphs_{};
  openxmb::render::texture gear_icon_;
};

} // namespace openxmb::switch_port
