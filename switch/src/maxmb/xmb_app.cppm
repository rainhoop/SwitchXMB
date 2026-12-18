// MaXMB XMB app screen (Switch port): owns the navigator and the renderer-
// backed view and turns Switch navigation commands into navigator state.
//
// The screen is the app-level boundary between the shell (main.cpp, input,
// status bar, background, boot overlay) and the MaXMB XMB model:
//   - the navigator is seeded from build_base_columns() (custom sections can
//     later be applied with set_columns() before prepare());
//   - navigation only mutates the navigator and marks the prepared scene
//     dirty; nothing is allocated while the list is being navigated;
//   - prepare() must run outside the render pass and is the only place that
//     calls xmb_view::set_scene() (icon decode, text shaping, display list);
//   - render() only draws the cached scene.
//
// Actions stay in the shell: activate returns the action id of an action row
// ("turnoff", "photo_gallery", ...) or the row kind (user / new user) so the
// app can call the libnx applets without the model depending on them.

module;

#include "maxmb/xmb_layout.hpp"
#include "maxmb/xmb_model.hpp"
#include "maxmb/xmb_view_model.hpp"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

export module openxmb.switch_maxmb_app;

import openxmb.switch_render;
import openxmb.switch_maxmb_view;

export namespace maxmb {

enum class app_nav {
  vertical_previous,
  vertical_next,
  category_previous,
  category_next,
  activate,
  back,
};

struct app_nav_result {
  bool changed = false;       // navigator state moved; prepare() rebuilds
  bool drilled = false;       // activate pushed a drill level
  bool has_action = false;    // activate hit an action row with an action id
  bool launch_title = false;  // activate hit an installed-title game row
  bool user_row = false;      // activate hit a profile row (select user)
  bool new_user_row = false;  // activate hit Create New User
  std::string action;         // action id of the activated action row
  std::uint64_t title_id = 0; // installed title id when launch_title is set
};

class xmb_app_screen {
 public:
  xmb_app_screen() = default;
  ~xmb_app_screen() = default;

  xmb_app_screen(const xmb_app_screen&) = delete;
  xmb_app_screen& operator=(const xmb_app_screen&) = delete;

  // Creates the view's text styles for an initialized renderer. The columns
  // are set separately with set_columns(); prepare() builds the first scene.
  bool initialize(openxmb::render::renderer& renderer, int width, int height) {
    width_ = width > 0 ? width : 1;
    height_ = height > 0 ? height : 1;
    dirty_ = true;
    if (!view_.initialize(renderer, width_, height_)) return false;
    return true;
  }

  void shutdown(openxmb::render::renderer& renderer) {
    view_.shutdown(renderer);
  }

  // Viewport change: updates the view's text scale and drops the prepared
  // scene; the next prepare() rebuilds it for the new size. No GL work.
  void resize(int width, int height) noexcept {
    if (width <= 0 || height <= 0) return;
    if (width == width_ && height == height_) return;
    width_ = width;
    height_ = height;
    view_.resize(width_, height_);
    dirty_ = true;
  }

  // Replaces the columns and resets to the first category / row (MaXMB's
  // fresh menu build). The new scene is prepared by the next prepare().
  void set_columns(std::vector<xmb_column> columns, bool locked = false) {
    navigator_.reset(std::move(columns), locked);
    dirty_ = true;
  }

  // Rebuilds the prepared scene when navigation or the viewport changed.
  // Called outside the render pass because it allocates and loads textures /
  // shapes text through xmb_view::set_scene(). Returns false when the scene
  // could not be prepared; the next call retries.
  bool prepare(openxmb::render::renderer& renderer) {
    if (!dirty_ && view_.scene_ready()) return true;
    view_options options;
    options.width = static_cast<double>(width_);
    options.height = static_cast<double>(height_);
    options.pixel_ratio = 1.0;
    const bool ok = view_.set_scene(renderer, navigator_, options);
    dirty_ = !ok;
    return ok;
  }

  // Draws the cached scene. No allocation; the view only walks its prepared
  // vectors. `time_seconds` drives the selected grid frame's glow.
  void render(openxmb::render::renderer& renderer, double time_seconds) const {
    if (!view_.scene_ready()) return;
    view_.render(renderer, time_seconds);
  }

  // Applies one navigation command. Only the navigator state changes here;
  // a true `changed` / `drilled` marks the scene dirty for prepare().
  app_nav_result navigate(app_nav command, int repeat_count = 0) {
    app_nav_result result;
    switch (command) {
      case app_nav::vertical_previous:
        result.changed = navigator_.move_vertical(-1, repeat_count);
        break;
      case app_nav::vertical_next:
        result.changed = navigator_.move_vertical(1, repeat_count);
        break;
      case app_nav::category_previous:
        result.changed = navigator_.move_horizontal(-1);
        break;
      case app_nav::category_next:
        result.changed = navigator_.move_horizontal(1);
        break;
      case app_nav::back:
        result.changed = navigator_.back();
        break;
      case app_nav::activate: {
        const xmb_item* item = navigator_.selected_item();
        if (item == nullptr) break;
        switch (item->kind) {
          case xmb_item_kind::drill:
            result.changed = navigator_.drill_selected();
            result.drilled = result.changed;
            break;
          case xmb_item_kind::action:
            result.has_action = !item->action.empty();
            result.action = item->action;
            break;
          case xmb_item_kind::game:
            if (item->application_id != 0) {
              result.launch_title = true;
              result.title_id = item->application_id;
            }
            break;
          case xmb_item_kind::user:
            result.user_row = true;
            break;
          case xmb_item_kind::new_user:
            result.new_user_row = true;
            break;
          default:
            break;
        }
        break;
      }
    }
    if (result.changed) dirty_ = true;
    return result;
  }

  [[nodiscard]] const xmb_navigator& navigator() const noexcept {
    return navigator_;
  }
  [[nodiscard]] const xmb_column* current_column() const noexcept {
    return navigator_.current_column();
  }
  [[nodiscard]] const xmb_item* selected_item() const noexcept {
    return navigator_.selected_item();
  }
  [[nodiscard]] int selected_category() const noexcept {
    return navigator_.selected_category();
  }
  [[nodiscard]] int selected_row() const noexcept {
    const std::size_t levels = navigator_.level_count();
    return levels == 0 ? 0 : navigator_.selected_at_level(levels - 1);
  }
  [[nodiscard]] int row_count() const noexcept {
    const std::vector<xmb_item>* items = navigator_.current_items();
    return items != nullptr ? static_cast<int>(items->size()) : 0;
  }
  [[nodiscard]] std::size_t level_count() const noexcept {
    return navigator_.level_count();
  }
  [[nodiscard]] bool current_is_grid() const noexcept {
    return navigator_.current_is_grid();
  }
  [[nodiscard]] bool scene_dirty() const noexcept { return dirty_; }
  [[nodiscard]] bool scene_ready() const noexcept {
    return view_.scene_ready();
  }
  [[nodiscard]] int width() const noexcept { return width_; }
  [[nodiscard]] int height() const noexcept { return height_; }

  // View diagnostics forwarded for logs and tests.
  [[nodiscard]] int textures_loaded() const noexcept {
    return view_.textures_loaded();
  }
  [[nodiscard]] int textures_missing() const noexcept {
    return view_.textures_missing();
  }
  [[nodiscard]] int text_cache_size() const noexcept {
    return view_.text_cache_size();
  }
  [[nodiscard]] int text_prepare_failures() const noexcept {
    return view_.text_prepare_failures();
  }
  [[nodiscard]] int prepared_icon_count() const noexcept {
    return view_.prepared_icon_count();
  }
  [[nodiscard]] int prepared_text_count() const noexcept {
    return view_.prepared_text_count();
  }

 private:
  xmb_navigator navigator_{};
  xmb_view view_{};
  bool dirty_ = true;
  int width_ = 0;
  int height_ = 0;
};

}  // namespace maxmb
