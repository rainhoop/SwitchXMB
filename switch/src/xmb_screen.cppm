// Minimal XMB screen for steps 5c-2/5c-2c.
//
// The screen owns the test catalogue, the root_scene-style transition state,
// the pre-shaped text ids, the icon textures and the per-effect switches. It
// draws in three passes so the GPU timer can attribute cost to each effect:
//   rounded - SDF plates, frames and the hint panel (5c-2a);
//   effects - additive glow halos behind the focused icons (5c-2b);
//   ui      - icons, labels, title and the hint text.
//
// Root-screen parity audit (stage B5): rounded/additive effects, glass, blur,
// captured wave and monthly backgrounds are implemented in stages A/B. The
// desktop's push_zoom() is only used while a message overlay transitions in
// app/shell.cpp, not by the root XMB; it deliberately stays outside this
// root-screen module. See PORTING_NOTES.md for the remaining non-root work.
//
// 5c-2c-1 adds liquid-glass icons: the prebaked material textures from
// assets/shell/normalmaps are sampled against the background FBO.

module;

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "xmb_layout.hpp"

export module openxmb.switch_xmb_screen;

import openxmb.switch_render;
import openxmb.switch_scene;

export namespace openxmb::switch_port {

enum class xmb_nav {
  category_previous,
  category_next,
  item_previous,
  item_next,
  activate,
  back,
};

// Independent effect switches. Each one is toggled separately and the
// combination is shown in the debug FX line. `blur`, `captured_wave` and
// `monthly_background` are wired in stages B1-B3.
enum class xmb_effect {
  rounded,     // SDF plates/frames/panel
  additive,    // glow halos and the label pulse
  glass,       // liquid-glass icons (5c-2c-1)
  status_bar,  // status bar + button-glyph hints (5c-2c-2)
  blur,        // background blur (stage B1)
};

// Background layer selected in addition to the effects above. Original and
// Waves are the user-facing modes; captured wave and monthly stay as internal
// parity passes for the headless shader tests.
enum class xmb_background {
  wave,
  original,
  captured_wave,
  monthly,
};

// Render passes. They are drawn in this order and timed separately.
enum class xmb_render_stage {
  rounded,
  effects,
  ui,
};

// "none", "rounded", "additive", "rounded+additive", ... for the log and the
// on-screen state line. The string is owned by the module.
[[nodiscard]] std::string_view fx_state_name_for(int index) noexcept;

class xmb_screen {
 public:
  // Loads icons, creates text styles and shapes every label once. Called after
  // renderer::initialize() and with the current drawable size.
  bool initialize(openxmb::render::renderer &renderer, int framebuffer_width,
                  int framebuffer_height);

  // Recomputes the 1920x1080 -> framebuffer transform; no allocation.
  void resize(int framebuffer_width, int framebuffer_height) noexcept;

  void set_time(double seconds) noexcept { now_seconds_ = seconds; }

  // Theme tint for the liquid-glass icons and the flat fallback. The desktop
  // derives it with utils::xmb_icon_colour(); the caller computes it once per
  // palette change so the render loop only copies three floats.
  void set_icon_tint(const std::array<float, 3> &rgb) noexcept {
    icon_tint_ = rgb;
  }
  [[nodiscard]] const std::array<float, 3> &icon_tint() const noexcept {
    return icon_tint_;
  }

  [[nodiscard]] bool effect_enabled(xmb_effect effect) const noexcept;
  void set_effect(xmb_effect effect, bool enabled) noexcept;
  // Flips one effect and returns its new state.
  bool toggle_effect(xmb_effect effect) noexcept;

  // "none", "rounded+additive", ... for the log. The string is owned by the
  // module and rebuilt without allocation when the state changes.
  [[nodiscard]] std::string_view fx_state_name() const noexcept;
  // Bit mask: bit0 rounded, bit1 additive, bit2 glass, bit3 status bar,
  // bit4 blur.
  [[nodiscard]] int fx_state_index() const noexcept;

  // Debug FX line (effect states + background mode + long text sample).
  // Hidden by default; toggled by a hotkey in main.cpp.
  void set_debug_overlay(bool enabled) noexcept { debug_overlay_ = enabled; }
  bool toggle_debug_overlay() noexcept {
    debug_overlay_ = !debug_overlay_;
    return debug_overlay_;
  }
  [[nodiscard]] bool debug_overlay() const noexcept { return debug_overlay_; }

  // Changing the background re-filters the Theme rail: only the active
  // background's knobs stay visible, and the cursor is clamped if the focused
  // row disappeared.
  void set_background_mode(xmb_background mode) noexcept;
  [[nodiscard]] xmb_background background_mode() const noexcept {
    return background_;
  }

  // Stage V8: PS3-style "Options" menu on the right. `selected` indexes the
  // option list of the highlighted item's action (0 for one-shot actions).
  // The caller owns the logic; the screen only draws the shaped option labels.
  void set_context_menu(bool open, int selected) noexcept {
    context_menu_open_ = open;
    context_menu_selected_ = selected;
  }
  void set_context_menu_selected(int selected) noexcept {
    context_menu_selected_ = selected;
  }
  void set_context_menu_open(bool open) noexcept { context_menu_open_ = open; }
  // V10.10: true while a value row has live preview changes that A can apply
  // and B can discard. Drawn as the footer hint of the options column.
  void set_context_menu_pending(bool pending) noexcept {
    context_menu_pending_ = pending;
  }
  [[nodiscard]] bool context_menu_pending() const noexcept {
    return context_menu_pending_;
  }
  [[nodiscard]] bool context_menu_open() const noexcept {
    return context_menu_open_;
  }
  [[nodiscard]] int context_menu_selected() const noexcept {
    return context_menu_selected_;
  }

  // Current value of a cycle/toggle action, shown right-aligned on its row the
  // way the PS3 XMB prints setting values. main.cpp refreshes these from the
  // saved config; the screen only stores and draws them.
  void set_action_option_index(item_action action, std::size_t index) noexcept {
    const auto slot = static_cast<std::size_t>(action);
    if (slot < option_index_.size()) {
      option_index_[slot] = static_cast<std::uint8_t>(
          index < kMenuMaxOptions ? index : kMenuMaxOptions - 1);
    }
  }
  [[nodiscard]] std::size_t action_option_index(item_action action) const
      noexcept {
    const auto slot = static_cast<std::size_t>(action);
    return slot < option_index_.size() ? option_index_[slot] : 0;
  }

  // Returns true when the category or item selection changed.
  bool navigate(xmb_nav action) noexcept;

  // Absolute category jump used by the XMB Settings row. Refreshes the menu
  // selection the same way a category change does.
  bool select_category(std::size_t category_index) noexcept;

  // Loads the liquid-glass inputs once: the two environment maps from
  // romfs:/materials and the prebaked material of every icon from
  // romfs:/normalmaps. Must be called outside the render loop (on the first
  // enable of the glass effect), because it allocates GPU textures.
  void prepare_glass(openxmb::render::renderer &renderer);

  // Draws one pass into the current target. No heap allocations.
  void render(xmb_render_stage stage,
              openxmb::render::renderer &renderer) const;

  // Releases icon, glow and glass textures; text ids live in the renderer.
  void shutdown(openxmb::render::renderer &renderer) noexcept;

  [[nodiscard]] std::size_t active_category_index() const noexcept {
    return state_.active_category;
  }
  [[nodiscard]] std::size_t category_count() const noexcept {
    return kCategories.size();
  }
  [[nodiscard]] std::size_t selected_item_index() const noexcept;
  [[nodiscard]] std::size_t item_count() const noexcept;
  [[nodiscard]] std::string_view active_category_label() const noexcept;
  [[nodiscard]] std::string_view selected_item_label() const noexcept;
  [[nodiscard]] item_action selected_item_action() const noexcept;
  [[nodiscard]] std::uint64_t selected_application_id() const noexcept;
  // Stage V6: SD-card path of the highlighted Music row, empty elsewhere.
  [[nodiscard]] std::string_view selected_track_path() const noexcept;
  // Stage V6: automatic background art (NACP icon / fake cover) of the
  // highlighted Game row, empty elsewhere.
  [[nodiscard]] std::string_view selected_art_path() const noexcept;
  [[nodiscard]] bool initialized() const noexcept { return initialized_; }

 private:
  static constexpr int kMaxIcons = 48;
  static constexpr int kGlowTextureSize = 96;
  static constexpr int kFxEffectCount = 5;
  static constexpr int kFxStateCount = 1 << kFxEffectCount;
  // Longest option list is Theme Month: Auto + 12 months.
  static constexpr int kMenuMaxOptions = 13;

  struct icon_slot {
    std::string_view path;
    openxmb::render::texture texture;
    // Prebaked RGBA glass material from romfs:/normalmaps (R body light,
    // G white gloss, B opacity, A silhouette). Loaded lazily on first need.
    openxmb::render::texture glass_material;
    bool glass_loaded = false;
    bool glass_attempted = false;
  };

  struct item_text_ids {
    int inactive = -1;
    int active = -1;
  };

  [[nodiscard]] const icon_slot *find_icon(std::string_view path) const noexcept;
  bool load_icon(openxmb::render::renderer &renderer, std::string_view path);
  bool create_glow_texture(openxmb::render::renderer &renderer);
  void initialize_text(openxmb::render::renderer &renderer);
  void render_debug_overlay(openxmb::render::renderer &renderer) const;

  void render_rounded(openxmb::render::renderer &renderer,
                      const scene_snapshot &snapshot) const;
  void render_effects(openxmb::render::renderer &renderer,
                      const scene_snapshot &snapshot) const;
  void render_ui(openxmb::render::renderer &renderer,
                 const scene_snapshot &snapshot) const;
  void render_context_menu(openxmb::render::renderer &renderer,
                           const scene_snapshot &snapshot) const;
  void render_context_menu_background(
      openxmb::render::renderer &renderer) const;

  scene_state state_{};
  xmb_layout layout_{};
  double now_seconds_ = 0.0;
  bool initialized_ = false;
  bool rounded_ = true;
  // Glow halos and the label pulse are opt-in. The root menu starts clean;
  // R3 (or the Settings row) can still turn the additive effect back on.
  bool additive_ = false;
  // The desktop defaults to glass icons (config iconGlassRefraction), so the
  // port starts with the refraction path on; the FX hotkey can still disable
  // it and fall back to flat theme-tinted icons.
  bool glass_ = true;
  bool status_bar_ = true;
  bool blur_ = false;
  bool debug_overlay_ = false;
  bool context_menu_open_ = false;
  bool context_menu_pending_ = false;
  int context_menu_selected_ = 0;
  xmb_background background_ = xmb_background::original;
  std::array<float, 3> icon_tint_{{1.0F, 1.0F, 1.0F}};

  int style_hint_ = -1;
  int style_category_ = -1;
  int style_item_inactive_ = -1;
  int style_item_active_ = -1;
  int style_item_description_ = -1;
  int style_panel_small_ = -1;
  // V10.10: 18 px hint style with the shared fallback chain (Cyrillic in RU).
  int style_panel_hint_ = -1;
  // Stage V8: one pre-shaped label per context-menu option, indexed by
  // item_action and option. -1 means "no such option".
  std::array<std::array<int, kMenuMaxOptions>, kItemActionCount>
      menu_option_text_{};
  // V10.10: footer hints under a value list: "A: Apply   B: Cancel" and the
  // pending-changes line shown while a preview is staged.
  int menu_hint_apply_text_ = -1;
  int menu_hint_pending_text_ = -1;
  // V10.8: the currently applied option of every value action, refreshed from
  // main.cpp. Drawn inline on list rows (PS3 prints the setting value there).
  std::array<std::uint8_t, kItemActionCount> option_index_{};

  std::array<int, kMaxCategories> category_text_{};
  std::array<std::array<item_text_ids, kMaxItems>, kMaxCategories> item_text_{};
  std::array<std::array<int, kMaxItems>, kMaxCategories>
      item_description_text_{};
  int long_test_text_ = -1;
  int text_sample_text_ = -1;
  // Debug FX line: one pre-shaped "name on/off" fragment per effect, one
  // background-mode fragment, a prefix and separators. Composing the line at
  // draw time avoids 2^N prepared combinations.
  std::array<std::array<int, 2>, kFxEffectCount> fx_effect_text_{};
  std::array<int, 4> fx_background_text_{};
  int fx_prefix_text_ = -1;
  int fx_separator_text_ = -1;

  std::array<icon_slot, kMaxIcons> icons_{};
  int icon_count_ = 0;
  openxmb::render::texture glow_texture_;
  openxmb::render::texture glass_ambient_;
  openxmb::render::texture glass_environment_;
  bool glass_environment_loaded_ = false;
};

} // namespace openxmb::switch_port
