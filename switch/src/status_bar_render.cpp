module;

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>

#ifndef XMB_HEADLESS
#include <switch.h>
#endif

#include "log.hpp"
#include "xmb_layout.hpp"

module openxmb.switch_status_bar;

import openxmb.switch_render;
import openxmb.switch_scene;

namespace openxmb::switch_port {
namespace {

using openxmb::render::color;
using openxmb::render::rect;
using openxmb::render::rounded_rect_style;
using openxmb::render::vertex;

// Desktop StatusBarMetrics (include/openxmb/xmb/status_bar.hpp): the frame is
// an open-right U that starts at x=1329 and runs past the logical right edge.
// Logical (1920x1080) units, converted through xmb_layout.
constexpr double kFrameX = 1329.0;
constexpr double kFrameY = 75.0;
constexpr double kFrameWidth = 594.0;
constexpr double kFrameHeight = 57.0;
constexpr double kClockCenterX = 1789.5;
constexpr double kClockCenterY = 103.5;
constexpr double kClockRadius = 16.0;
constexpr double kTimeRightX = 1755.5;
constexpr double kTimeBaselineY = 108.0;
constexpr double kTimeGap = 24.0;

// Switch battery indicator: left of the time, same vertical centre.
constexpr double kBatteryWidth = 30.0;
constexpr double kBatteryHeight = 16.0;
constexpr double kBatteryNubWidth = 3.0;
constexpr double kBatteryNubHeight = 6.0;
constexpr double kBatteryGap = 5.0;

// Bottom hint strip. The old style-18 legend is replaced by glyph + label
// groups at the same baseline as the effect state line.
constexpr double kHintGlyphSize = 30.0;
constexpr double kHintCenterY = 1050.0;
constexpr double kHintBaselineY = 1058.0;
constexpr double kHintGroupGap = 26.0;
constexpr double kHintLabelGap = 8.0;

constexpr int kRingSegments = 32;

constexpr const char *kGlyphPaths[] = {
    "romfs:/icons/buttons/icon_button_default_up.png",
    "romfs:/icons/buttons/icon_button_default_down.png",
    "romfs:/icons/buttons/icon_button_default_left.png",
    "romfs:/icons/buttons/icon_button_default_right.png",
    "romfs:/icons/buttons/icon_button_default_ok.png",
    "romfs:/icons/buttons/icon_button_default_cancel.png",
    "romfs:/icons/buttons/icon_button_default_options.png",
};

constexpr const char *kDigitTexts[] = {
    "0", "1", "2", "3", "4", "5", "6", "7", "8", "9", ":", "/", "%", " ",
};

constexpr const char *kLabelTexts[] = {
    "Navigate", "Select", "Back", "Menu", "Category",
};

// Short weekday names, Sunday first. The weekday style prepends one of these
// to the date/time; translate() shapes them once at startup.
constexpr const char *kWeekdayTexts[] = {
    "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat",
};

[[nodiscard]] float text_advance(openxmb::render::renderer &renderer, int id,
                                 float scale) noexcept {
  return id >= 0 ? renderer.text_width(id) * scale : 0.0f;
}

[[nodiscard]] openxmb::render::vertex make_vertex(float x, float y,
                                                  color tint) noexcept {
  return vertex{x, y, 0.0f, 0.0f, tint.r, tint.g, tint.b, tint.a};
}

// One face layer: ring plus the two clock hands. Filled on the stack, one
// draw_mesh call. Matches draw_clock_face() in the desktop renderer.
void append_clock_face(std::array<vertex, kRingSegments * 6 + 12> &vertices,
                       std::size_t &count, float center_x, float center_y,
                       float radius, float ring_width, float hand_width,
                       float hour_angle, float minute_angle,
                       color tint) noexcept {
  constexpr float pi = 3.14159265358979323846f;
  constexpr float full_turn = 2.0f * pi;
  const float inner = radius - ring_width * 0.5f - 0.6f;
  const float outer = radius + ring_width * 0.5f;

  for (int segment = 0; segment < kRingSegments; ++segment) {
    const float angle0 =
        full_turn * static_cast<float>(segment) /
        static_cast<float>(kRingSegments);
    const float angle1 =
        full_turn * static_cast<float>(segment + 1) /
        static_cast<float>(kRingSegments);
    const float cos0 = std::cos(angle0);
    const float sin0 = std::sin(angle0);
    const float cos1 = std::cos(angle1);
    const float sin1 = std::sin(angle1);

    const vertex inner0 =
        make_vertex(center_x + cos0 * inner, center_y + sin0 * inner, tint);
    const vertex outer0 =
        make_vertex(center_x + cos0 * outer, center_y + sin0 * outer, tint);
    const vertex inner1 =
        make_vertex(center_x + cos1 * inner, center_y + sin1 * inner, tint);
    const vertex outer1 =
        make_vertex(center_x + cos1 * outer, center_y + sin1 * outer, tint);

    vertices[count++] = inner0;
    vertices[count++] = outer0;
    vertices[count++] = inner1;
    vertices[count++] = outer0;
    vertices[count++] = outer1;
    vertices[count++] = inner1;
  }

  const auto append_hand = [&](float angle, float length) {
    const float dx = std::cos(angle);
    const float dy = std::sin(angle);
    const float px = -dy * hand_width * 0.5f;
    const float py = dx * hand_width * 0.5f;
    const float end_x = center_x + dx * length;
    const float end_y = center_y + dy * length;

    const vertex a =
        make_vertex(center_x + px, center_y + py, tint);
    const vertex b =
        make_vertex(center_x - px, center_y - py, tint);
    const vertex c = make_vertex(end_x + px, end_y + py, tint);
    const vertex d = make_vertex(end_x - px, end_y - py, tint);

    vertices[count++] = a;
    vertices[count++] = b;
    vertices[count++] = c;
    vertices[count++] = b;
    vertices[count++] = d;
    vertices[count++] = c;
  };

  append_hand(hour_angle, radius * 0.47f);
  append_hand(minute_angle, radius * 0.69f);
}

} // namespace

bool status_bar::initialize(openxmb::render::renderer &renderer,
                            int framebuffer_width, int framebuffer_height) {
  if (initialized_) {
    return true;
  }
  if (!renderer.valid()) {
    log_line("[OpenXMB] status bar: skipped, renderer is not ready");
    return false;
  }
  resize(framebuffer_width, framebuffer_height);

#ifdef XMB_HEADLESS
  // Deterministic stand-ins for time:p/psm: so screenshots are stable.
  time_ready_ = true;
  psm_ready_ = false;
  year_ = 2026;
  log_line("[OpenXMB] status bar: headless clock 18/11/2026 15:25, battery "
           "47%% (charging)");
#else
  // Service order matters: the clock comes from the time service, the battery
  // from psm. Shutdown releases them in reverse order.
  const Result time_result = timeInitialize();
  time_ready_ = R_SUCCEEDED(time_result);
  log_line("[OpenXMB] status bar: timeInitialize: 0x%08x (%s)", time_result,
           time_ready_ ? "clock available" : "clock unavailable");

  const Result psm_result = psmInitialize();
  psm_ready_ = R_SUCCEEDED(psm_result);
  log_line("[OpenXMB] status bar: psmInitialize: 0x%08x (%s)", psm_result,
           psm_ready_ ? "battery available" : "battery unavailable");
#endif

  label_style_ = renderer.add_text_style(22, false);
  clock_style_ = renderer.add_text_style(29, false);
  log_line("[OpenXMB] status bar: text styles label=%d clock=%d",
           label_style_, clock_style_);

  for (int index = 0; index < kDigitCount; ++index) {
    digit_text_[static_cast<std::size_t>(index)] =
        renderer.prepare_text(clock_style_, kDigitTexts[index]);
  }
  for (int index = 0; index < kLabelCount; ++index) {
    label_text_[static_cast<std::size_t>(index)] = renderer.prepare_text(
        label_style_, translate(kLabelTexts[index]));
  }
  for (int index = 0; index < kWeekdayCount; ++index) {
    weekday_text_[static_cast<std::size_t>(index)] = renderer.prepare_text(
        clock_style_, translate(kWeekdayTexts[index]));
  }
  pair_text_ = renderer.prepare_text(label_style_, "L/R");
  colon_text_ = renderer.prepare_text(label_style_, ": ");

  int loaded = 0;
  for (int index = 0; index < kGlyphCount; ++index) {
    if (renderer.load_texture(kGlyphPaths[index],
                              glyphs_[static_cast<std::size_t>(index)])) {
      ++loaded;
    } else {
      log_line("[OpenXMB] status bar: glyph missing: %s", kGlyphPaths[index]);
    }
  }
  log_line("[OpenXMB] status bar: %d/%d glyphs loaded, space width=%.1fpx",
           loaded, kGlyphCount,
           text_advance(renderer,
                        digit_text_[static_cast<std::size_t>(kSpaceIndex)],
                        layout_.scale));
  // Icons style reuses the clean white gear from the Settings row. The PS3
  // category sheets (wifi.png, menu_power.png) carry baked-in wrench badges,
  // so they are not status-bar glyphs.
  if (!renderer.load_texture("romfs:/icons/items/icon_switch_settings.png",
                             gear_icon_)) {
    log_line("[OpenXMB] status bar: gear icon missing");
  }
  log_line("[OpenXMB] status bar: style=%d hints %s (H key / hold ZR toggles)",
           style_, hints_enabled_ ? "on" : "off");

  initialized_ = true;
  update();
  if (time_valid_) {
    log_line("[OpenXMB] status bar: time %d/%d %d:%02d, battery %d%%%s",
             day_, month_, hour_, minute_, battery_,
             charging_ ? " (charging)" : "");
  } else {
    log_line("[OpenXMB] status bar: clock has no valid time yet, battery %d%%",
             battery_);
  }
  return true;
}

void status_bar::resize(int framebuffer_width,
                        int framebuffer_height) noexcept {
  layout_ = make_xmb_layout(framebuffer_width, framebuffer_height);
}

void status_bar::update() noexcept {
  if (!initialized_) {
    return;
  }

#ifdef XMB_HEADLESS
  day_ = 18;
  month_ = 11;
  hour_ = 15;
  minute_ = 25;
  second_ = 0;
  battery_ = 47;
  charging_ = true;
  time_valid_ = true;
#else
  if (time_ready_) {
    u64 timestamp = 0;
    const Result time_result =
        timeGetCurrentTime(TimeType_LocalSystemClock, &timestamp);
    TimeCalendarTime calendar{};
    TimeCalendarAdditionalInfo additional{};
    if (R_SUCCEEDED(time_result) &&
        R_SUCCEEDED(timeToCalendarTimeWithMyRule(timestamp, &calendar,
                                                 &additional))) {
      year_ = calendar.year;
      day_ = calendar.day;
      month_ = calendar.month;
      hour_ = calendar.hour;
      minute_ = calendar.minute;
      second_ = calendar.second;
      time_valid_ = true;
      time_failed_ = false;
    } else if (!time_failed_) {
      log_line("[OpenXMB] status bar: time service failed: 0x%08x",
               time_result);
      time_failed_ = true;
    }
  }

  if (psm_ready_) {
    u32 percent = 0;
    if (R_SUCCEEDED(psmGetBatteryChargePercentage(&percent))) {
      battery_ = static_cast<int>(percent);
      battery_failed_ = false;
    } else if (!battery_failed_) {
      log_line("[OpenXMB] status bar: psmGetBatteryChargePercentage failed");
      battery_failed_ = true;
    }
    PsmChargerType charger = PsmChargerType_Unconnected;
    if (R_SUCCEEDED(psmGetChargerType(&charger))) {
      charging_ = charger != PsmChargerType_Unconnected;
    }
  }
#endif
}

const openxmb::render::texture *status_bar::glyph_texture(
    status_bar::glyph value) const noexcept {
  const auto index = static_cast<std::size_t>(value);
  if (index >= glyphs_.size() || !glyphs_[index].valid()) {
    return nullptr;
  }
  return &glyphs_[index];
}

bool status_bar::toggle() noexcept {
  enabled_ = !enabled_;
  return enabled_;
}

bool status_bar::toggle_hints() noexcept {
  hints_enabled_ = !hints_enabled_;
  return hints_enabled_;
}

void status_bar::render_frame(openxmb::render::renderer &renderer) const {
  if (!initialized_ || !enabled_) {
    return;
  }
  if (style_ == 1 || style_ == 3 || style_ == 4) {
    // Plain / weekday / icons references are text-and-glyph only.
    return;
  }
  if (style_ == 2) {
    // Rounded panel reference: a translucent pill under the time and battery.
    // It covers the same band as the classic frame but has no clock face.
    rounded_rect_style panel_style{};
    panel_style.corner_radius = layout_.width(16.0);
    renderer.draw_rounded_rect(
        rect{layout_.x(1404.0), layout_.y(76.0), layout_.width(504.0),
             layout_.height(54.0)},
        color{0.06f, 0.06f, 0.09f, 0.34f}, panel_style);
    return;
  }
  const rect frame{layout_.x(kFrameX), layout_.y(kFrameY),
                   layout_.width(kFrameWidth), layout_.height(kFrameHeight)};
  // frame() from image_renderer.glass.frag: refracted background when the
  // offscreen target exists, otherwise the same border/glow without the
  // background sample. Text always gets the desktop shadow treatment.
  renderer.draw_glass_frame(frame, color{1.0f, 1.0f, 1.0f, 1.0f});
}

int status_bar::weekday_index() const noexcept {
  // Sakamoto's method; 0 = Sunday. The bar only needs the short name, so the
  // year is kept for this calculation instead of storing a service struct.
  static constexpr int offsets[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
  int year = year_;
  int month = month_;
  if (month < 1 || month > 12) {
    month = 1;
  }
  if (month < 3) {
    --year;
  }
  int index = (year + year / 4 - year / 100 + year / 400 +
               offsets[month - 1] + day_) %
              7;
  if (index < 0) {
    index += 7;
  }
  return index;
}

float status_bar::clock_text_width(openxmb::render::renderer &renderer,
                                   bool weekday) const {
  int ids[14] = {};
  int count = 0;
  if (weekday) {
    ids[count++] =
        weekday_text_[static_cast<std::size_t>(weekday_index())];
    ids[count++] = digit_text_[static_cast<std::size_t>(kSpaceIndex)];
  }
  const auto push_number = [&](int value) {
    if (value >= 10) {
      ids[count++] =
          digit_text_[static_cast<std::size_t>((value / 10) % 10)];
    }
    ids[count++] = digit_text_[static_cast<std::size_t>(value % 10)];
  };
  push_number(day_);
  ids[count++] = digit_text_[static_cast<std::size_t>(kSlashIndex)];
  push_number(month_);
  ids[count++] = digit_text_[static_cast<std::size_t>(kSpaceIndex)];
  push_number(hour_);
  ids[count++] = digit_text_[static_cast<std::size_t>(kColonIndex)];
  ids[count++] = digit_text_[static_cast<std::size_t>(minute_ / 10)];
  ids[count++] = digit_text_[static_cast<std::size_t>(minute_ % 10)];

  float width = 0.0f;
  for (int index = 0; index < count; ++index) {
    width += text_advance(renderer, ids[index], layout_.scale);
  }
  return width;
}

void status_bar::draw_clock_text(openxmb::render::renderer &renderer,
                                 float right, float baseline,
                                 bool weekday) const {
  int ids[14] = {};
  int count = 0;
  if (weekday) {
    ids[count++] =
        weekday_text_[static_cast<std::size_t>(weekday_index())];
    ids[count++] = digit_text_[static_cast<std::size_t>(kSpaceIndex)];
  }
  const auto push_number = [&](int value) {
    if (value >= 10) {
      ids[count++] =
          digit_text_[static_cast<std::size_t>((value / 10) % 10)];
    }
    ids[count++] = digit_text_[static_cast<std::size_t>(value % 10)];
  };
  push_number(day_);
  ids[count++] = digit_text_[static_cast<std::size_t>(kSlashIndex)];
  push_number(month_);
  ids[count++] = digit_text_[static_cast<std::size_t>(kSpaceIndex)];
  push_number(hour_);
  ids[count++] = digit_text_[static_cast<std::size_t>(kColonIndex)];
  ids[count++] = digit_text_[static_cast<std::size_t>(minute_ / 10)];
  ids[count++] = digit_text_[static_cast<std::size_t>(minute_ % 10)];

  float width = 0.0f;
  for (int index = 0; index < count; ++index) {
    width += text_advance(renderer, ids[index], layout_.scale);
  }

  float x = right - width;
  const color tint{1.0f, 1.0f, 1.0f, 0.92f};
  for (int index = 0; index < count; ++index) {
    renderer.draw_text(ids[index], x, baseline, tint, layout_.scale, 2.0f);
    x += text_advance(renderer, ids[index], layout_.scale);
  }
}

void status_bar::draw_clock_face(
    openxmb::render::renderer &renderer) const {
  draw_clock_face_at(renderer, layout_.x(kClockCenterX),
                     layout_.y(kClockCenterY));
}

void status_bar::draw_clock_face_at(
    openxmb::render::renderer &renderer, float center_x,
    float center_y) const {
  if (!time_valid_) {
    return;
  }

  constexpr float pi = 3.14159265358979323846f;
  constexpr float full_turn = 2.0f * pi;
  constexpr float twelve_oclock = -0.5f * pi;
  const float minute_angle =
      twelve_oclock + (static_cast<float>(minute_) +
                       static_cast<float>(second_) / 60.0f) /
                          60.0f * full_turn;
  const float hour_angle =
      twelve_oclock + (static_cast<float>(hour_ % 12) +
                       (static_cast<float>(minute_) +
                        static_cast<float>(second_) / 60.0f) /
                           60.0f) /
                          12.0f * full_turn;

  const float radius = layout_.width(kClockRadius);

  std::array<vertex, kRingSegments * 6 + 12> vertices{};
  const auto draw_layer = [&](double offset_y, double ring_width,
                              double hand_width, color tint) {
    std::size_t count = 0;
    append_clock_face(vertices, count, center_x,
                      center_y + layout_.height(offset_y), radius,
                      layout_.width(ring_width), layout_.width(hand_width),
                      hour_angle, minute_angle, tint);
    renderer.draw_mesh(
        std::span<const vertex>(vertices.data(), count));
  };

  draw_layer(2.0, 2.6, 4.0, color{0.0f, 0.0f, 0.0f, 0.55f});
  draw_layer(0.0, 5.2, 6.2, color{1.0f, 1.0f, 1.0f, 0.14f});
  draw_layer(0.0, 2.6, 4.0, color{1.0f, 1.0f, 1.0f, 0.96f});
}

void status_bar::draw_battery(openxmb::render::renderer &renderer,
                              float right, float center_y) const {
  if (battery_ < 0) {
    return;
  }
  const int percent = battery_ > 100 ? 100 : battery_;
  const int digit_count = percent >= 100 ? 3 : (percent >= 10 ? 2 : 1);
  const int digits[3] = {percent / 100, (percent / 10) % 10, percent % 10};

  float text_width = 0.0f;
  for (int index = 3 - digit_count; index < 3; ++index) {
    text_width += text_advance(
        renderer, digit_text_[static_cast<std::size_t>(digits[index])],
        layout_.scale);
  }
  text_width += text_advance(
      renderer, digit_text_[static_cast<std::size_t>(kPercentIndex)],
      layout_.scale);

  const float body_width = layout_.width(kBatteryWidth);
  const float body_height = layout_.height(kBatteryHeight);
  const float nub_width = layout_.width(kBatteryNubWidth);
  const float gap = layout_.width(kBatteryGap);
  const float group_width = body_width + nub_width + gap + text_width;
  const float x = right - group_width;
  const float y = center_y - body_height * 0.5f;

  // Switch XMB 3: battery is a Switch-necessary element, but it uses the same
  // warm-white ink as the clock. Low charge stays orange as a warning.
  const color battery_color =
      percent < 20 ? color{1.0f, 0.55f, 0.40f, 0.96f}
                   : color{0.96f, 0.94f, 0.90f, 0.96f};

  rounded_rect_style outline{};
  outline.corner_radius = layout_.width(3.0);
  outline.border_width = layout_.width(1.2);
  outline.border_color = color{1.0f, 1.0f, 1.0f, 0.80f};
  renderer.draw_rounded_rect(
      rect{x, y, body_width, body_height},
      color{0.0f, 0.0f, 0.0f, 0.35f}, outline);

  const float inset = layout_.width(2.5);
  const float fill_width =
      (body_width - inset * 2.0f) * static_cast<float>(percent) / 100.0f;
  if (fill_width > 0.0f) {
    rounded_rect_style fill{};
    fill.corner_radius = layout_.width(1.0);
    renderer.draw_rounded_rect(
        rect{x + inset, y + inset, fill_width, body_height - inset * 2.0f},
        battery_color, fill);
  }

  renderer.draw_rect(
      rect{x + body_width, center_y - layout_.height(kBatteryNubHeight) * 0.5f,
           nub_width, layout_.height(kBatteryNubHeight)},
      color{1.0f, 1.0f, 1.0f, 0.80f});

  float text_x = x + body_width + nub_width + gap;
  const float baseline = center_y + layout_.height(7.0);
  for (int index = 3 - digit_count; index < 3; ++index) {
    const int id = digit_text_[static_cast<std::size_t>(digits[index])];
    renderer.draw_text(id, text_x, baseline, battery_color, layout_.scale,
                       1.5f);
    text_x += text_advance(renderer, id, layout_.scale);
  }
  renderer.draw_text(
      digit_text_[static_cast<std::size_t>(kPercentIndex)], text_x, baseline,
      battery_color, layout_.scale, 1.5f);
}

void status_bar::draw_icon_style(openxmb::render::renderer &renderer,
                                 float right, float center_y) const {
  const float size = layout_.width(26.0);
  const color tint{1.0f, 1.0f, 1.0f, 0.90f};
  if (gear_icon_.valid()) {
    const float x = right - size;
    renderer.draw_image_centered(
        gear_icon_, rect{x, center_y - size * 0.5f, size, size}, tint);
  }
}

void status_bar::draw_hints(openxmb::render::renderer &renderer) const {
  struct hint_group {
    int first_glyph;
    int last_glyph;
    int label;
    int prefix;
  };
  const hint_group groups[] = {
      {0, 3, 0, -1},   // d-pad: Navigate
      {4, 4, 1, -1},   // ok: Select
      {5, 5, 2, -1},   // cancel: Back
      {6, 6, 3, -1},   // options: Menu
      {-1, -1, 4, pair_text_}, // L/R: Category
  };
  constexpr int kGroupCount = static_cast<int>(sizeof(groups) / sizeof(groups[0]));

  const float glyph = layout_.width(kHintGlyphSize);
  const float glyph_advance = glyph * 0.75f;
  const float label_gap = glyph * 0.35f + layout_.width(kHintLabelGap);
  const float group_gap = layout_.width(kHintGroupGap);

  float total = 0.0f;
  for (int group_index = 0; group_index < kGroupCount; ++group_index) {
    const hint_group &group = groups[group_index];
    if (group.first_glyph >= 0) {
      total += static_cast<float>(group.last_glyph - group.first_glyph + 1) *
               glyph_advance;
    } else {
      total += text_advance(renderer, group.prefix, layout_.scale);
    }
    const int label_id =
        label_text_[static_cast<std::size_t>(group.label)];
    total += label_gap;
    total += text_advance(renderer, label_id, layout_.scale);
    if (group_index + 1 < kGroupCount) {
      total += group_gap;
    }
  }

  float x = layout_.x(kLogicalWidth * 0.5) - total * 0.5f;
  const float center_y = layout_.y(kHintCenterY);
  const float baseline = layout_.y(kHintBaselineY);
  const color glyph_tint{1.0f, 1.0f, 1.0f, 0.92f};
  const color label_tint{1.0f, 1.0f, 1.0f, 0.86f};

  for (const hint_group &group : groups) {
    if (group.first_glyph >= 0) {
      for (int index = group.first_glyph; index <= group.last_glyph; ++index) {
        const auto *texture =
            glyph_texture(static_cast<status_bar::glyph>(index));
        if (texture != nullptr && texture->valid()) {
          renderer.draw_image_centered(
              *texture,
              rect{x, center_y - glyph * 0.5f, glyph, glyph}, glyph_tint);
        }
        x += glyph_advance;
      }
    } else {
      const float prefix_width =
          text_advance(renderer, group.prefix, layout_.scale);
      renderer.draw_text(group.prefix, x, baseline, label_tint, layout_.scale,
                         1.5f);
      x += prefix_width;
    }
    const int label_id =
        label_text_[static_cast<std::size_t>(group.label)];
    x += label_gap;
    renderer.draw_text(label_id, x, baseline, label_tint, layout_.scale, 1.5f);
    x += text_advance(renderer, label_id, layout_.scale) + group_gap;
  }
}

void status_bar::draw_context_hint(
    openxmb::render::renderer &renderer) const {
  const int label_id = label_text_[3]; // "Menu"
  const auto *triangle = glyph_texture(glyph::options);
  if (label_id < 0 || colon_text_ < 0 || triangle == nullptr ||
      !triangle->valid()) {
    return;
  }

  const float glyph = layout_.width(kHintGlyphSize);
  const float glyph_gap = layout_.width(10.0);
  const float pad_x = layout_.width(20.0);
  const float colon_width = text_advance(renderer, colon_text_, layout_.scale);
  const float label_width = text_advance(renderer, label_id, layout_.scale);
  const float width = pad_x * 2.0f + glyph + glyph_gap + colon_width +
                      label_width;
  const float height = layout_.height(48.0);
  const float right = layout_.x(kLogicalWidth - 105.0);
  const float center_y = layout_.y(985.0);
  const float top = center_y - height * 0.5f;
  const float left = right - width;

  rounded_rect_style style{};
  style.corner_radius = layout_.width(7.0);
  style.border_width = layout_.width(1.0);
  style.border_color = color{1.0f, 1.0f, 1.0f, 0.14f};
  renderer.draw_rounded_rect(rect{left, top, width, height},
                             color{0.05f, 0.05f, 0.06f, 0.40f}, style);

  renderer.draw_image_centered(
      *triangle, rect{left + pad_x, center_y - glyph * 0.5f, glyph, glyph},
      color{1.0f, 1.0f, 1.0f, 0.92f});
  const float baseline = center_y + layout_.height(8.0);
  const float text_x = left + pad_x + glyph + glyph_gap;
  const color tint{1.0f, 1.0f, 1.0f, 0.90f};
  renderer.draw_text(colon_text_, text_x, baseline, tint, layout_.scale, 1.5f);
  renderer.draw_text(label_id, text_x + colon_width, baseline, tint,
                     layout_.scale, 1.5f);
}

void status_bar::render_content(openxmb::render::renderer &renderer) const {
  if (!initialized_) {
    return;
  }

  // Clock and battery belong to the bar itself and follow enabled_. The
  // button hints are independent (desktop renderer draws them even when the
  // status bar is hidden), but the port keeps them off until A6's toggle.
  if (enabled_ && time_valid_) {
    const float right = layout_.x(kTimeRightX);
    const float baseline = layout_.y(kTimeBaselineY);
    const bool weekday = style_ == 3;
    const float time_width = clock_text_width(renderer, weekday);
    draw_clock_text(renderer, right, baseline, weekday);
    draw_battery(renderer, right - time_width - layout_.width(kTimeGap),
                 layout_.y(kClockCenterY));
    if (style_ == 0) {
      draw_clock_face(renderer);
    } else if (style_ == 4) {
      // Icons reference: gear, battery, percent, date, time and clock face.
      draw_icon_style(renderer, right - time_width - layout_.width(150.0),
                      layout_.y(kClockCenterY));
      draw_clock_face(renderer);
    }
  }

  if (hints_enabled_) {
    draw_hints(renderer);
  } else if (enabled_ && context_hint_) {
    // PS3 reference: a single dark pill in the bottom-right corner with the
    // focused row's context action, instead of the full legend.
    draw_context_hint(renderer);
  }
}

void status_bar::shutdown(openxmb::render::renderer &renderer) noexcept {
  for (auto &texture : glyphs_) {
    renderer.destroy_texture(texture);
  }
  renderer.destroy_texture(gear_icon_);
#ifndef XMB_HEADLESS
  if (psm_ready_) {
    psmExit();
    psm_ready_ = false;
  }
  if (time_ready_) {
    timeExit();
    time_ready_ = false;
  }
#endif
  initialized_ = false;
}

} // namespace openxmb::switch_port
