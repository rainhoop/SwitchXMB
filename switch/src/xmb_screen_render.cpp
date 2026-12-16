module;

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>

#include "log.hpp"
#include "xmb_layout.hpp"

module openxmb.switch_xmb_screen;

import openxmb.switch_render;
import openxmb.switch_scene;
import openxmb.switch_theme;

namespace openxmb::switch_port {
namespace {

using openxmb::render::blend_mode;
using openxmb::render::color;
using openxmb::render::rect;
using openxmb::render::rounded_rect_style;

// Step 5c-2a visual metrics in logical (1920x1080) units. They are converted
// through xmb_layout so 720p and 1080p keep identical proportions.
constexpr double kIconCornerRatio = 0.16;
// Soft radial halo extent relative to the icon extent (5c-2b). PS3 bloom is a
// tight warm rim around the focused glyph, not a broad coloured cloud, so the
// extent and alpha both stay small.
constexpr double kGlowExtentRatio = 1.55;
// V10.8: right edge of the inline setting value. The PS3 XMB prints the
// current value of a setting on its row, right-aligned inside the list band
// (reference 05_theme_settings_open.png, value right edge ~73% of width).
constexpr double kInlineValueRightX = 1400.0;
// The flat fallback keeps the scene alpha unchanged so the focused icon is
// fully opaque even when the glass refraction path is off.
constexpr float kFlatActiveIconAlpha = 1.0F;

[[nodiscard]] float flat_icon_alpha(float extent, float alpha) noexcept {
  return extent >= static_cast<float>(kActiveItemIconExtent) - 0.5F
             ? alpha * kFlatActiveIconAlpha
             : alpha;
}

// Names used by the debug FX line. The same order as xmb_effect (rounded,
// additive, glass, status_bar, blur).
constexpr std::array<std::string_view, 5> kFxEffectNames = {
    "rounded", "additive", "glass", "status", "blur"};

constexpr std::array<std::string_view, 4> kBackgroundNames = {
    "BG: wave", "BG: original", "BG: captured wave", "BG: monthly"};

// Composes "FX: rounded on, additive on, ..." without allocating. Used by the
// debug view and the log; it is never called from the render loop.
std::string_view compose_fx_state(int index, char *buffer,
                                  std::size_t size) noexcept {
  if (buffer == nullptr || size == 0) {
    return {};
  }
  int used = std::snprintf(buffer, size, "FX: ");
  if (used < 0 || static_cast<std::size_t>(used) >= size) {
    buffer[0] = '\0';
    return {};
  }
  for (std::size_t effect = 0; effect < kFxEffectNames.size(); ++effect) {
    const bool enabled = (index & (1 << effect)) != 0;
    const int remaining = static_cast<int>(size) - used;
    const int written = std::snprintf(
        buffer + used, static_cast<std::size_t>(remaining), "%s%s %s",
        effect == 0 ? "" : ", ", kFxEffectNames[effect].data(),
        enabled ? "on" : "off");
    if (written < 0 || written >= remaining) {
      break;
    }
    used += written;
  }
  return std::string_view(buffer, static_cast<std::size_t>(used));
}

[[nodiscard]] rect logical_rect(const xmb_layout &layout, double x, double y,
                                double width, double height) noexcept {
  return {layout.x(x), layout.y(y), layout.width(width),
          layout.height(height)};
}

[[nodiscard]] rect centered_rect(const xmb_layout &layout, scene_point center,
                                 double extent) noexcept {
  return logical_rect(layout, center.x - extent * 0.5,
                      center.y - extent * 0.5, extent, extent);
}

// PS3 options menu geometry (reference video menu_24): a full-height
// translucent column on the right. It is not a rounded box; the rows sit
// directly on a faint pale sheen that covers the wave from top to bottom.
struct context_menu_geometry {
  double left = 0.0;
  double width = 0.0;
  double first_baseline = 0.0;
  std::size_t group_break = 0;
  double group_gap = 0.0;
};

// The reference groups the options list (Sort By / Group Content above the
// Play / Delete / Information block). Value cycles use the same idea: "Auto"
// sits above the manual choices, and the fixed monthly theme sits below the
// three dynamic backgrounds.
[[nodiscard]] std::size_t
context_menu_group_break(item_action action) noexcept {
  switch (action) {
    case item_action::cycle_day_night:
      return 1; // Auto | Day .. Night
    case item_action::cycle_month:
      return 1; // Auto | January .. December
    default:
      return 0;
  }
}

[[nodiscard]] context_menu_geometry
context_menu_geometry_for(item_action action, std::size_t count) noexcept {
  constexpr double kColumnLeft = 1326.0;
  constexpr double kColumnWidth = kLogicalWidth - kColumnLeft;
  constexpr double kRowPitch = 45.0;
  constexpr double kCenterY = 520.0;
  constexpr double kGroupGap = 100.0;

  std::size_t group_break = context_menu_group_break(action);
  if (group_break == 0 || group_break >= count) {
    group_break = 0;
  }
  const double gap = group_break == 0 ? 0.0 : kGroupGap;
  const double content_height =
      kRowPitch * static_cast<double>(count - 1) + gap;
  const double first_baseline = kCenterY - content_height * 0.5 + 8.0;
  return {kColumnLeft, kColumnWidth, first_baseline, group_break, gap};
}

[[nodiscard]] int prepared_line_count(int id) noexcept {
  return id >= 0 ? 1 : 0;
}

// True once per category/item when the viewport cull in the pass loop applies.
[[nodiscard]] bool category_visible(const category_visual &category) noexcept {
  return category.alpha > 0.001 && category.icon_extent > 0.0 &&
         category.center.x >= -250.0 &&
         category.center.x <= kLogicalWidth + 250.0;
}

[[nodiscard]] bool item_visible(const item_visual &item) noexcept {
  return item.alpha > 0.001 && item.icon_extent > 0.0 &&
         item.icon_center.y >= -160.0 && item.icon_center.y <= 1160.0;
}

} // namespace

bool xmb_screen::initialize(openxmb::render::renderer &renderer,
                            int framebuffer_width, int framebuffer_height) {
  if (initialized_) {
    return true;
  }
  if (!renderer.valid()) {
    log_line("[OpenXMB] xmb: skipped, renderer is not ready");
    return false;
  }

  layout_ = make_xmb_layout(framebuffer_width, framebuffer_height);
  state_ = make_scene_state();
  set_theme_background(background_ == xmb_background::original
                           ? theme_background::original
                           : theme_background::waves);
  now_seconds_ = 0.0;

  category_text_.fill(-1);
  for (auto &row : item_text_) {
    for (auto &ids : row) {
      ids = {};
    }
  }
  for (auto &row : item_description_text_) {
    row.fill(-1);
  }
  for (auto &pair : fx_effect_text_) {
    pair.fill(-1);
  }
  fx_background_text_.fill(-1);
  fx_prefix_text_ = -1;
  fx_separator_text_ = -1;

  style_hint_ = renderer.add_text_style(18, false);
  // The title contains Japanese text, so this style keeps the full shared-font
  // fallback chain. Item labels use it too: the fake installed-title catalogue
  // includes Cyrillic, Japanese and Simplified Chinese names.
  style_category_ = renderer.add_text_style(24, true);
  style_item_inactive_ = renderer.add_text_style(30, true);
  style_item_active_ = renderer.add_text_style(34, true);
  // Desktop focused-item description: 22 px, baseline center_y + 32,
  // alpha 0.82. It uses the same CJK/Cyrillic fallback chain as the label.
  style_item_description_ = renderer.add_text_style(22, true);
  // Stage V8: right-side Options menu. 27 px values, shared fallback chain.
  style_panel_small_ = renderer.add_text_style(27, true);
  // V10.10: footer hints under the value list (18 px, fallback for RU).
  style_panel_hint_ = renderer.add_text_style(18, true);

  initialize_text(renderer);

  for (const auto &category : kCategories) {
    load_icon(renderer, category.icon_path);
  }
  for (std::size_t category = 0; category < kCategories.size(); ++category) {
    const std::size_t count = category_raw_item_count(category);
    for (std::size_t item = 0; item < count; ++item) {
      load_icon(renderer, category_raw_item(category, item).icon_path);
    }
  }

  create_glow_texture(renderer);

  // Regression test for the step 5b 1 KiB text limit. This is shaped once at
  // startup (outside the render loop) and is never drawn.
  std::string long_text;
  long_text.reserve(1400);
  while (long_text.size() < 1200) {
    long_text.append("OpenXMB layout ");
  }
  long_test_text_ = renderer.prepare_text(style_hint_, long_text);
  log_line("[OpenXMB] text: long line %zu bytes shaped id=%d width=%.1fpx",
           long_text.size(), long_test_text_,
           renderer.text_width(long_test_text_));

  std::size_t item_total = 0;
  for (std::size_t category = 0; category < kCategories.size(); ++category) {
    item_total += category_item_count(category);
  }

  initialized_ = true;
  log_line("[OpenXMB] xmb: %zu categories, %zu items (%zu installed "
           "titles), %d/%d icons, framebuffer=%dx%d",
           kCategories.size(), item_total, installed_title_count(), icon_count_,
           kMaxIcons, framebuffer_width, framebuffer_height);
  log_line("[OpenXMB] xmb: %.*s",
           static_cast<int>(fx_state_name().size()), fx_state_name().data());
  return true;
}

void xmb_screen::initialize_text(openxmb::render::renderer &renderer) {
  // The button legend is drawn by status_bar from glyph textures now.
  int expected = 0;
  int shaped = 0;

  for (std::size_t category = 0; category < kCategories.size(); ++category) {
    category_text_[category] = renderer.prepare_text(
        style_category_, translate(kCategories[category].label));
    expected += 1;
    shaped += prepared_line_count(category_text_[category]);

    const std::size_t item_count = category_raw_item_count(category);
    for (std::size_t item = 0; item < item_count; ++item) {
      const item_definition &entry = category_raw_item(category, item);
      item_text_[category][item].inactive =
          renderer.prepare_text(style_item_inactive_, translate(entry.label));
      item_text_[category][item].active =
          renderer.prepare_text(style_item_active_, translate(entry.label));
      item_description_text_[category][item] = renderer.prepare_text(
          style_item_description_, translate(entry.description));
      expected += 3;
      shaped += prepared_line_count(item_text_[category][item].inactive) +
                prepared_line_count(item_text_[category][item].active) +
                prepared_line_count(item_description_text_[category][item]);
    }
  }

  // Debug FX line fragments: "rounded on", "rounded off", ... and the
  // background mode. Composed at draw time, so toggling never shapes text.
  fx_prefix_text_ = renderer.prepare_text(style_hint_, "FX: ");
  fx_separator_text_ = renderer.prepare_text(style_hint_, ", ");
  expected += 2;
  shaped += prepared_line_count(fx_prefix_text_) +
            prepared_line_count(fx_separator_text_);
  for (std::size_t effect = 0; effect < kFxEffectNames.size(); ++effect) {
    for (int enabled = 0; enabled < 2; ++enabled) {
      std::string fragment(kFxEffectNames[effect]);
      fragment.append(enabled != 0 ? " on" : " off");
      fx_effect_text_[effect][enabled] =
          renderer.prepare_text(style_hint_, fragment);
      expected += 1;
      shaped += prepared_line_count(fx_effect_text_[effect][enabled]);
    }
  }
  for (std::size_t mode = 0; mode < kBackgroundNames.size(); ++mode) {
    fx_background_text_[mode] =
        renderer.prepare_text(style_hint_, kBackgroundNames[mode]);
    expected += 1;
    shaped += prepared_line_count(fx_background_text_[mode]);
  }
  text_sample_text_ = renderer.prepare_text(
      style_hint_, "Кириллица · こんにちは · 日本語 · 中文 · 1920x1080");
  expected += 1;
  shaped += prepared_line_count(text_sample_text_);

  // Stage V8: right-side Options menu values. Every action option is shaped
  // once here; the render loop only draws the stored id.
  for (auto &row : menu_option_text_) {
    row.fill(-1);
  }
  for (std::size_t action = 0; action < kItemActionCount; ++action) {
    const auto typed = static_cast<item_action>(action);
    const std::size_t count = action_option_count(typed);
    for (std::size_t option = 0; option < count; ++option) {
      const std::string_view label = action_option_label(typed, option);
      if (label.empty()) {
        continue;
      }
      menu_option_text_[action][option] =
          renderer.prepare_text(style_panel_small_, translate(label));
      expected += 1;
      shaped += prepared_line_count(menu_option_text_[action][option]);
    }
  }
  // V10.10: footer hints for the pending-changes / Apply model.
  menu_hint_apply_text_ = renderer.prepare_text(
      style_panel_hint_, translate("A: Apply    B: Cancel"));
  expected += 1;
  shaped += prepared_line_count(menu_hint_apply_text_);
  menu_hint_pending_text_ = renderer.prepare_text(
      style_panel_hint_, translate("Unsaved changes"));
  expected += 1;
  shaped += prepared_line_count(menu_hint_pending_text_);

  log_line("[OpenXMB] xmb: text %d/%d lines shaped", shaped, expected);
}

const xmb_screen::icon_slot *
xmb_screen::find_icon(std::string_view path) const noexcept {
  for (int index = 0; index < icon_count_; ++index) {
    if (icons_[index].path == path && icons_[index].texture.valid()) {
      return &icons_[index];
    }
  }
  return nullptr;
}

bool xmb_screen::load_icon(openxmb::render::renderer &renderer,
                           std::string_view path) {
  if (path.empty()) {
    return false;
  }
  if (find_icon(path) != nullptr) {
    return true;
  }
  if (icon_count_ >= kMaxIcons) {
    log_line("[OpenXMB] xmb: icon capacity reached, dropped \"%.*s\"",
             static_cast<int>(path.size()), path.data());
    return false;
  }

  icon_slot &slot = icons_[static_cast<std::size_t>(icon_count_)];
  slot.path = path;
  const std::string c_path(path);
  if (!renderer.load_texture(c_path.c_str(), slot.texture)) {
    log_line("[OpenXMB] xmb: icon failed: %.*s",
             static_cast<int>(path.size()), path.data());
    slot.path = {};
    return false;
  }
  ++icon_count_;
  return true;
}

bool xmb_screen::create_glow_texture(openxmb::render::renderer &renderer) {
  constexpr int size = kGlowTextureSize;
  std::array<std::uint8_t, size * size * 4> pixels{};
  const float center = (size - 1) * 0.5f;
  const float inverse_half = 1.0f / (size * 0.5f);
  for (int y = 0; y < size; ++y) {
    for (int x = 0; x < size; ++x) {
      const float dx = (x - center) * inverse_half;
      const float dy = (y - center) * inverse_half;
      const float distance = std::sqrt(dx * dx + dy * dy);
      const float edge = std::clamp(1.0f - distance, 0.0f, 1.0f);
      const float alpha = edge * edge;
      const std::size_t offset =
          (static_cast<std::size_t>(y) * size + x) * 4;
      pixels[offset + 0] = 255;
      pixels[offset + 1] = 255;
      pixels[offset + 2] = 255;
      pixels[offset + 3] =
          static_cast<std::uint8_t>(alpha * 255.0f + 0.5f);
    }
  }

  if (!renderer.create_texture(size, size, pixels.data(), glow_texture_)) {
    log_line("[OpenXMB] xmb: radial glow texture creation failed");
    return false;
  }
  log_line("[OpenXMB] xmb: radial glow texture %dx%d RGBA8 created", size,
           size);
  return true;
}

bool xmb_screen::effect_enabled(xmb_effect effect) const noexcept {
  switch (effect) {
  case xmb_effect::rounded:
    return rounded_;
  case xmb_effect::additive:
    return additive_;
  case xmb_effect::glass:
    return glass_;
  case xmb_effect::status_bar:
    return status_bar_;
  case xmb_effect::blur:
    return blur_;
  }
  return false;
}

void xmb_screen::set_effect(xmb_effect effect, bool enabled) noexcept {
  switch (effect) {
  case xmb_effect::rounded:
    rounded_ = enabled;
    break;
  case xmb_effect::additive:
    additive_ = enabled;
    break;
  case xmb_effect::glass:
    glass_ = enabled;
    break;
  case xmb_effect::status_bar:
    status_bar_ = enabled;
    break;
  case xmb_effect::blur:
    blur_ = enabled;
    break;
  }
}

bool xmb_screen::toggle_effect(xmb_effect effect) noexcept {
  const bool next = !effect_enabled(effect);
  set_effect(effect, next);
  return next;
}

int xmb_screen::fx_state_index() const noexcept {
  int index = 0;
  if (rounded_) {
    index |= 1;
  }
  if (additive_) {
    index |= 2;
  }
  if (glass_) {
    index |= 4;
  }
  if (status_bar_) {
    index |= 8;
  }
  if (blur_) {
    index |= 16;
  }
  return index;
}

std::string_view xmb_screen::fx_state_name() const noexcept {
  static char buffer[192] = {};
  return compose_fx_state(fx_state_index(), buffer, sizeof(buffer));
}

std::string_view fx_state_name_for(int index) noexcept {
  static char buffer[192] = {};
  return compose_fx_state(index, buffer, sizeof(buffer));
}

void xmb_screen::resize(int framebuffer_width,
                        int framebuffer_height) noexcept {
  layout_ = make_xmb_layout(framebuffer_width, framebuffer_height);
}

void xmb_screen::set_background_mode(xmb_background mode) noexcept {
  background_ = mode;
  // Theme Settings swaps its Original/Waves rows on this call. Keep the scene
  // filter and the rail cursor in sync; callers only change config here.
  set_theme_background(mode == xmb_background::original
                           ? theme_background::original
                           : theme_background::waves);
  clamp_selection(state_);
}

bool xmb_screen::navigate(xmb_nav action) noexcept {
  const std::size_t category = state_.active_category;
  switch (action) {
  case xmb_nav::category_previous:
    if (category == 0) {
      return false;
    }
    return openxmb::switch_port::select_category(state_, category - 1,
                                                 now_seconds_);
  case xmb_nav::category_next:
    if (category + 1 >= kCategories.size()) {
      return false;
    }
    return openxmb::switch_port::select_category(state_, category + 1,
                                                 now_seconds_);
  case xmb_nav::item_previous:
    return select_item_delta(state_, -1, now_seconds_);
  case xmb_nav::item_next:
    return select_item_delta(state_, 1, now_seconds_);
  case xmb_nav::activate:
  case xmb_nav::back:
    return false;
  }
  return false;
}

bool xmb_screen::select_category(std::size_t category_index) noexcept {
  return openxmb::switch_port::select_category(state_, category_index,
                                               now_seconds_);
}

std::size_t xmb_screen::selected_item_index() const noexcept {
  return openxmb::switch_port::selected_item_index(state_);
}

std::size_t xmb_screen::item_count() const noexcept {
  return category_item_count(state_.active_category);
}

std::string_view xmb_screen::active_category_label() const noexcept {
  return openxmb::switch_port::active_category_label(state_);
}

std::string_view xmb_screen::selected_item_label() const noexcept {
  return openxmb::switch_port::selected_item_label(state_);
}

item_action xmb_screen::selected_item_action() const noexcept {
  return openxmb::switch_port::selected_item_action(state_);
}

std::uint64_t xmb_screen::selected_application_id() const noexcept {
  return openxmb::switch_port::selected_application_id(state_);
}

std::string_view xmb_screen::selected_track_path() const noexcept {
  return openxmb::switch_port::selected_track_path(state_);
}

std::string_view xmb_screen::selected_art_path() const noexcept {
  return openxmb::switch_port::selected_art_path(state_);
}

void xmb_screen::prepare_glass(openxmb::render::renderer &renderer) {
  if (!renderer.glass_ready()) {
    log_line("[OpenXMB] glass: skipped, background target or program missing");
    return;
  }

  if (!glass_environment_loaded_) {
    glass_environment_loaded_ = true;
    if (renderer.load_texture("romfs:/materials/icon_amb.png",
                              glass_ambient_)) {
      log_line("[OpenXMB] glass: icon_amb.png loaded (ambient)");
    } else {
      log_line("[OpenXMB] glass: icon_amb.png missing, ambient unbound");
    }
    if (renderer.load_texture("romfs:/materials/texenv.png",
                              glass_environment_)) {
      log_line("[OpenXMB] glass: texenv.png loaded (environment)");
    } else {
      log_line("[OpenXMB] glass: texenv.png missing, environment unbound");
    }
    renderer.set_glass_environment(glass_ambient_, glass_environment_);
  }

  int loaded = 0;
  int failed = 0;
  for (int index = 0; index < icon_count_; ++index) {
    icon_slot &slot = icons_[static_cast<std::size_t>(index)];
    if (slot.glass_attempted) {
      continue;
    }
    slot.glass_attempted = true;

    // "romfs:/icons/categories/icon_category_users.png" -> the prebaked
    // material with the same file name under romfs:/normalmaps.
    const std::size_t slash = slot.path.find_last_of('/');
    const std::string_view name =
        slash == std::string_view::npos ? slot.path : slot.path.substr(slash + 1);
    std::string path("romfs:/normalmaps/");
    path.append(name);
    if (renderer.load_texture(path.c_str(), slot.glass_material)) {
      slot.glass_loaded = true;
      ++loaded;
    } else {
      ++failed;
      log_line("[OpenXMB] glass: no material for %.*s (%s)",
               static_cast<int>(name.size()), name.data(), path.c_str());
    }
  }
  log_line("[OpenXMB] glass: %d materials loaded, %d without material%s",
           loaded, failed,
           (loaded == 0 && failed == 0) ? " (already loaded)" : "");
}

void xmb_screen::render(xmb_render_stage stage,
                        openxmb::render::renderer &renderer) const {
  if (!initialized_ || !renderer.valid()) {
    return;
  }

  const scene_snapshot snapshot = sample_scene(state_, now_seconds_);
  switch (stage) {
  case xmb_render_stage::rounded:
    if (rounded_) {
      render_rounded(renderer, snapshot);
    }
    break;
  case xmb_render_stage::effects:
    if (additive_ && glow_texture_.valid()) {
      render_effects(renderer, snapshot);
    }
    break;
  case xmb_render_stage::ui:
    render_ui(renderer, snapshot);
    break;
  }
}

// Stage 1: SDF shapes that are not part of the icons themselves.
void xmb_screen::render_rounded(openxmb::render::renderer &renderer,
                                const scene_snapshot &snapshot) const {
  // Device feedback: the translucent hint panel behind the button legend read
  // as a dark bar over the wallpaper, so it is gone. The bottom legend is now
  // drawn as plain text on the background. This pass stays in the frame so the
  // GPU timer keeps a stable stage list; the status bar and its glass frame
  // (5c-2c-2) will populate it.
  (void)renderer;
  (void)snapshot;
}

// Stage 2: additive glow halos behind the focused icons (5c-2b).
void xmb_screen::render_effects(openxmb::render::renderer &renderer,
                                const scene_snapshot &snapshot) const {
  const float glow_pulse =
      static_cast<float>(0.82 + 0.18 * std::sin(now_seconds_ * 2.4));

  for (std::size_t index = 0; index < snapshot.category_count; ++index) {
    const category_visual &category = snapshot.categories[index];
    if (!category_visible(category) || !category.active) {
      continue;
    }
    const float category_alpha = static_cast<float>(category.alpha);
    renderer.draw_image(
        glow_texture_,
        centered_rect(layout_, category.center,
                      category.icon_extent * kGlowExtentRatio),
        color{1.0f, 0.97f, 0.92f, 0.16f * category_alpha * glow_pulse},
        blend_mode::additive);
  }

  renderer.push_clip(
      logical_rect(layout_, 0.0, 0.0, kLogicalWidth, 1020.0));
  for (std::size_t index = 0; index < snapshot.item_count; ++index) {
    const item_visual &item = snapshot.items[index];
    if (!item_visible(item) || !item.focused) {
      continue;
    }
    const float item_alpha = static_cast<float>(item.alpha);
    renderer.draw_image(
        glow_texture_,
        centered_rect(layout_, item.icon_center,
                      item.icon_extent * kGlowExtentRatio),
        color{1.0f, 0.97f, 0.93f, 0.24f * item_alpha * glow_pulse},
        blend_mode::additive);
  }
  renderer.pop_clip();
}

// Stage 3: icons, labels, title, hint bar and the effect state line.
void xmb_screen::render_ui(openxmb::render::renderer &renderer,
                           const scene_snapshot &snapshot) const {
  const float text_scale = layout_.scale;

  // The Options column is a background plane: it sits behind the icons so the
  // category row stays crisp, and its rows are drawn last.
  if (context_menu_open_) {
    render_context_menu_background(renderer);
  }

  for (std::size_t index = 0; index < snapshot.category_count; ++index) {
    const category_visual &category = snapshot.categories[index];
    if (!category_visible(category)) {
      continue;
    }
    const float category_alpha = static_cast<float>(category.alpha);

    if (const auto *icon = find_icon(category.icon_path)) {
      const rect icon_rect =
          centered_rect(layout_, category.center, category.icon_extent);
      // utils::xmb_icon_colour() parity: the theme tint is shared by the glass
      // and flat paths, so disabling glass never turns the icons white.
      const color glass_tint{icon_tint_[0], icon_tint_[1], icon_tint_[2],
                             category_alpha};
      const float flat_alpha =
          flat_icon_alpha(static_cast<float>(category.icon_extent),
                          category_alpha);
      const color flat_tint{icon_tint_[0], icon_tint_[1], icon_tint_[2],
                            flat_alpha};
      if (glass_ && icon->glass_material.valid() && renderer.glass_ready()) {
        renderer.draw_glass_image(icon->glass_material, icon_rect, glass_tint);
      } else if (rounded_) {
        renderer.draw_rounded_image_centered(
            icon->texture, icon_rect, flat_tint,
            layout_.width(category.icon_extent * kIconCornerRatio));
      } else {
        renderer.draw_image_centered(icon->texture, icon_rect, flat_tint);
      }
    }

    if (category.label_alpha > 0.001 && category_text_[index] >= 0) {
      // main_menu.cpp draws the active category name at kCategoryLabelY + 18
      // with a 24 px style; root_scene keeps the raw 342 px anchor.
      const float width =
          renderer.text_width(category_text_[index]) * text_scale;
      renderer.draw_text(
          category_text_[index],
          layout_.x(category.center.x) - width * 0.5f,
          layout_.y(category.label_y + 18.0),
          color{1.0f, 1.0f, 1.0f, static_cast<float>(category.label_alpha)},
          text_scale, 2.0f, 0.9f);
    }
  }

  // The rail is clipped so items that slide above/below the logical canvas do
  // not overlap the title or the button hint.
  renderer.push_clip(
      logical_rect(layout_, 0.0, 0.0, kLogicalWidth, 1020.0));

  const std::size_t category = state_.active_category;
  for (std::size_t index = 0; index < snapshot.item_count; ++index) {
    const item_visual &item = snapshot.items[index];
    if (!item_visible(item)) {
      continue;
    }
    const float item_alpha = static_cast<float>(item.alpha);

    if (const auto *icon = find_icon(item.icon_path)) {
      const rect icon_rect =
          centered_rect(layout_, item.icon_center, item.icon_extent);
      const color glass_tint{icon_tint_[0], icon_tint_[1], icon_tint_[2],
                             item_alpha};
      const float flat_alpha =
          flat_icon_alpha(static_cast<float>(item.icon_extent), item_alpha);
      const color flat_tint{icon_tint_[0], icon_tint_[1], icon_tint_[2],
                            flat_alpha};
      if (glass_ && icon->glass_material.valid() && renderer.glass_ready()) {
        renderer.draw_glass_image(icon->glass_material, icon_rect, glass_tint);
      } else if (rounded_) {
        renderer.draw_rounded_image_centered(
            icon->texture, icon_rect, flat_tint,
            layout_.width(item.icon_extent * kIconCornerRatio));
      } else {
        renderer.draw_image_centered(icon->texture, icon_rect, flat_tint);
      }
    }

    const item_text_ids &ids = item_text_[category][item.raw_index];
    const int text_id = item.focused ? ids.active : ids.inactive;
    if (text_id >= 0) {
      // Reference rail: only the focused label is pure white; the rest sit near
      // 62 % and lean a touch cool, which is what gives the XMB its depth.
      const float text_value = 1.0f;
      const color text_colour = item.focused
                                    ? color{1.0f, 1.0f, 1.0f,
                                            static_cast<float>(item.alpha)}
                                    : color{0.90f, 0.91f, 0.94f,
                                            static_cast<float>(item.alpha)};
      // Desktop main_menu uses xmb_canvas::pulse() for the focused label:
      // 0.7 + 0.55 * (0.5 + 0.5 * sin(t * 1.848)).
      const float text_glow =
          item.focused && additive_
              ? static_cast<float>(0.7 + 0.55 *
                                             (0.5 + 0.5 *
                                                        std::sin(now_seconds_ *
                                                                 1.848)))
              : 0.0f;
      renderer.draw_text(
          text_id, layout_.x(item.label_anchor.x),
          layout_.y(item.label_anchor.y + (item.focused ? 3.0 : 11.0)),
          text_colour, text_scale, 2.0f, text_glow);

      // Desktop: a focused item with a description draws it at
      // center_y + 32 with a 22 px style and 82 % alpha.
      if (item.focused && !item.description.empty()) {
        const int description_id =
            item_description_text_[category][item.raw_index];
        if (description_id >= 0) {
          renderer.draw_text(
              description_id, layout_.x(item.label_anchor.x),
              layout_.y(item.label_anchor.y + 32.0),
              color{1.0f, 1.0f, 1.0f,
                    static_cast<float>(item.alpha * 0.82)},
              text_scale, 2.0f);
        }
      }

      // V10.8: the PS3 XMB prints a setting's applied value on its row,
      // right-aligned (reference 05_theme_settings_open.png). The options
      // column repeats the list when it is open, so the inline copy is hidden
      // there to avoid drawing two values on top of each other.
      if (!context_menu_open_ && item_action_has_value(item.action)) {
        const auto action_index = static_cast<std::size_t>(item.action);
        const auto option = option_index_[action_index];
        if (option < kMenuMaxOptions) {
          const int value_id = menu_option_text_[action_index][option];
          if (value_id >= 0) {
            const float value_width =
                renderer.text_width(value_id) * text_scale;
            const float value_alpha = static_cast<float>(item.alpha) *
                                      (item.focused ? 0.96f : 0.78f);
            renderer.draw_text(
                value_id, layout_.x(kInlineValueRightX) - value_width,
                layout_.y(item.label_anchor.y + (item.focused ? 3.0 : 11.0)),
                item.focused ? color{1.0f, 1.0f, 1.0f, value_alpha}
                             : color{0.80f, 0.82f, 0.88f, value_alpha},
                text_scale, 2.0f);
          }
        }
      }
    }
  }

  renderer.pop_clip();

  // The static test title is gone and the FX state is no longer always
  // visible: both moved into the debug overlay, which main.cpp toggles with a
  // hotkey. The status bar owns the glass frame, clock and hint glyphs.
  if (context_menu_open_) {
    render_context_menu(renderer, snapshot);
  }
  render_debug_overlay(renderer);
}

void xmb_screen::render_context_menu_background(
    openxmb::render::renderer &renderer) const {
  // Reference: the PS3 XMB options menu in the user's video (menu_24). It is a
  // full-height translucent column on the right: a pale sheen over the wave
  // with a crisp left edge, no rounded box and no opaque panel.
  const item_action action =
      openxmb::switch_port::selected_item_action(state_);
  const std::size_t count = action_option_count(action);
  if (count == 0) {
    return;
  }
  const context_menu_geometry geometry =
      context_menu_geometry_for(action, count);

  // Short smooth ramp so the edge is anti-aliased, then the column itself.
  // Alpha is deliberately low: the wave must stay visible through the menu,
  // exactly like the reference.
  constexpr double kEdgeFade = 16.0;
  constexpr int kFadeStrips = 16;
  constexpr float kColumnAlpha = 0.105F;
  constexpr double kStripWidth =
      kEdgeFade / static_cast<double>(kFadeStrips);
  const color column_color{0.88F, 0.92F, 1.0F, kColumnAlpha};
  for (int strip = 0; strip < kFadeStrips; ++strip) {
    const double t =
        (static_cast<double>(strip) + 1.0) / static_cast<double>(kFadeStrips);
    const double smooth = t * t * (3.0 - 2.0 * t);
    color edge = column_color;
    edge.a = kColumnAlpha * static_cast<float>(smooth);
    renderer.draw_rect(
        logical_rect(layout_, geometry.left - kEdgeFade + kStripWidth * strip,
                     0.0, kStripWidth, kLogicalHeight),
        edge);
  }
  renderer.draw_gradient(
      logical_rect(layout_, geometry.left, 0.0, geometry.width,
                   kLogicalHeight),
      color{0.88F, 0.92F, 1.0F, 0.125F},
      color{0.88F, 0.92F, 1.0F, 0.080F});
  renderer.draw_rect(
      logical_rect(layout_, geometry.left, 0.0, 1.5, kLogicalHeight),
      color{1.0F, 1.0F, 1.0F, 0.10F});
}

void xmb_screen::render_context_menu(
    openxmb::render::renderer &renderer,
    const scene_snapshot &) const {
  // Rows sit directly on the translucent column: the highlighted option is
  // white, the rest are muted grey; there is no selection bar.
  const item_action action =
      openxmb::switch_port::selected_item_action(state_);
  const std::size_t count = action_option_count(action);
  if (count == 0) {
    return;
  }
  const context_menu_geometry geometry =
      context_menu_geometry_for(action, count);
  constexpr double kRowPitch = 45.0;
  constexpr double kTextInset = 18.0;

  int selected = context_menu_selected_;
  if (selected < 0) {
    selected = 0;
  }
  if (static_cast<std::size_t>(selected) >= count) {
    selected = static_cast<int>(count) - 1;
  }

  const float scale = layout_.scale;
  const auto action_index = static_cast<std::size_t>(action);

  // Header: the highlighted option. Browsing only previews the value; the
  // footer explains that A commits it and B discards it. Reference menu_24
  // shows this label above the column; fixed verb menus repeat their verb.
  const int header_id =
      selected >= 0
          ? menu_option_text_[action_index][static_cast<std::size_t>(selected)]
          : -1;
  if (header_id >= 0) {
    renderer.draw_text(
        header_id, layout_.x(geometry.left + kTextInset),
        layout_.y(geometry.first_baseline - 42.0),
        color{1.0F, 1.0F, 1.0F, 0.96F}, scale, 1.0F);
  }

  for (std::size_t option = 0; option < count; ++option) {
    const bool focused = static_cast<std::size_t>(selected) == option;
    const bool after_break =
        geometry.group_break != 0 && option >= geometry.group_break;
    const double baseline = geometry.first_baseline +
                            kRowPitch * static_cast<double>(option) +
                            (after_break ? geometry.group_gap : 0.0);

    // Theme Month uses the reference's colour swatches instead of the month
    // names. Option 0 (Auto) is a 2x2 collage of four seasons; the rest are the
    // actual month anchors used by the wallpaper, so the menu previews the
    // palette before it is applied.
    if (action == item_action::cycle_month) {
      constexpr double kSwatchSize = 34.0;
      const double swatch_x = geometry.left + kTextInset;
      const double swatch_y = baseline - 25.0;
      const auto draw_fill = [&](double x, double y, double w, double h,
                                 color fill) {
        rounded_rect_style style{};
        style.corner_radius = layout_.width(2.0);
        renderer.draw_rounded_rect(logical_rect(layout_, x, y, w, h), fill,
                                   style);
      };
      if (option == 0) {
        // Auto: four quarter swatches (January / April / July / October).
        constexpr std::array<int, 4> kSeasonMonths{{0, 3, 6, 9}};
        const double half_w = (kSwatchSize - 2.0) * 0.5;
        const double half_h = (kSwatchSize - 2.0) * 0.5;
        for (std::size_t index = 0; index < kSeasonMonths.size(); ++index) {
          const auto rgb = month_gradient(kSeasonMonths[index], 13.0F).bottom;
          const double x = swatch_x + (index % 2 == 0 ? 0.0 : half_w + 2.0);
          const double y = swatch_y + (index < 2 ? 0.0 : half_h + 2.0);
          draw_fill(x, y, half_w, half_h,
                    color{std::clamp(rgb[0], 0.0F, 1.0F),
                          std::clamp(rgb[1], 0.0F, 1.0F),
                          std::clamp(rgb[2], 0.0F, 1.0F), 1.0F});
        }
      } else {
        const auto rgb =
            month_gradient(static_cast<int>(option) - 1, 13.0F).bottom;
        draw_fill(swatch_x, swatch_y, kSwatchSize, kSwatchSize,
                  color{std::clamp(rgb[0], 0.0F, 1.0F),
                        std::clamp(rgb[1], 0.0F, 1.0F),
                        std::clamp(rgb[2], 0.0F, 1.0F), 1.0F});
      }
      // One white rounded outline around the applied swatch (the whole Auto
      // collage counts as one swatch), matching the PS3 options column.
      if (focused) {
        rounded_rect_style outline{};
        outline.corner_radius = layout_.width(5.0);
        outline.border_width = layout_.width(2.4);
        outline.border_color = color{1.0F, 1.0F, 1.0F, 0.95F};
        renderer.draw_rounded_rect(
            logical_rect(layout_, swatch_x - 2.0, swatch_y - 2.0,
                         kSwatchSize + 4.0, kSwatchSize + 4.0),
            color{0.0F, 0.0F, 0.0F, 0.0F}, outline);
      }
      continue;
    }

    const int id = menu_option_text_[action_index][option];
    if (id < 0) {
      continue;
    }
    renderer.draw_text(
        id, layout_.x(geometry.left + kTextInset), layout_.y(baseline),
        focused ? color{1.0F, 1.0F, 1.0F, 1.0F}
                : color{0.79F, 0.82F, 0.90F, 0.92F},
        scale, 1.0F);
  }

  // V10.10: value rows use the pending-changes / Apply model. Browsing the
  // list previews in memory; A commits the preview to config.txt, B drops it.
  // The hint sits at the bottom of the column, under the list.
  if (item_action_has_value(action)) {
    constexpr double kFooterBaseline = kLogicalHeight - 150.0;
    if (menu_hint_apply_text_ >= 0) {
      renderer.draw_text(
          menu_hint_apply_text_,
          layout_.x(geometry.left + kTextInset), layout_.y(kFooterBaseline),
          color{0.86F, 0.89F, 0.95F, 0.86F}, scale, 1.0F);
    }
    if (context_menu_pending_ && menu_hint_pending_text_ >= 0) {
      renderer.draw_text(
          menu_hint_pending_text_,
          layout_.x(geometry.left + kTextInset),
          layout_.y(kFooterBaseline + 32.0),
          color{1.0F, 0.86F, 0.56F, 0.96F}, scale, 1.0F);
    }
  }
}

void xmb_screen::render_debug_overlay(
    openxmb::render::renderer &renderer) const {
  if (!debug_overlay_) {
    return;
  }

  const float text_scale = layout_.scale;
  const color tint{1.0f, 0.96f, 0.88f, 0.95f};
  float x = layout_.x(48.0);
  const float first_baseline = layout_.y(64.0);

  const auto draw_fragment = [&](int id) {
    if (id < 0) {
      return;
    }
    renderer.draw_text(id, x, first_baseline, tint, text_scale, 2.0f);
    x += renderer.text_width(id) * text_scale;
  };

  // Line 1: "FX: rounded on, additive on, ..., BG: wave", composed from
  // pre-shaped fragments so toggling never shapes text in the render loop.
  draw_fragment(fx_prefix_text_);
  const int state = fx_state_index();
  for (std::size_t effect = 0; effect < kFxEffectNames.size(); ++effect) {
    if (effect != 0) {
      draw_fragment(fx_separator_text_);
    }
    const bool enabled = (state & (1 << effect)) != 0;
    draw_fragment(fx_effect_text_[effect][enabled ? 1 : 0]);
  }
  draw_fragment(fx_separator_text_);
  draw_fragment(
      fx_background_text_[static_cast<std::size_t>(background_)]);

  // Line 2: Cyrillic/CJK fallback sample.
  if (text_sample_text_ >= 0) {
    renderer.draw_text(text_sample_text_, layout_.x(48.0), layout_.y(94.0),
                       tint, text_scale, 2.0f);
  }
}

void xmb_screen::shutdown(openxmb::render::renderer &renderer) noexcept {
  renderer.destroy_texture(glow_texture_);
  renderer.destroy_texture(glass_ambient_);
  renderer.destroy_texture(glass_environment_);
  glass_environment_loaded_ = false;
  for (int index = 0; index < icon_count_; ++index) {
    icon_slot &slot = icons_[static_cast<std::size_t>(index)];
    renderer.destroy_texture(slot.texture);
    renderer.destroy_texture(slot.glass_material);
    slot.path = {};
  }
  icon_count_ = 0;
  initialized_ = false;
}

} // namespace openxmb::switch_port
