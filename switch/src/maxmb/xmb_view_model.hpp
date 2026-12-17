// MaXMB XMB view model (Switch port): the display list of one XMB frame.
//
// Specification: MaXMB (github.com/MaxiBono/MaXMB, MIT) —
//   src/styles.css        .cat / .cat-label, .item / .item-sys / .item-label,
//                         .il-pre / .il-title / .il-sub / .il-vsub / .d-sub,
//                         .art-frame, .folder-frame, .item-avatar,
//                         .item-anchor / .drill-arrow / .item-ghost,
//                         .item-detail.d-panel / .dp-title / .dp-body
//   src/styles-grids.css  .item-col.grid, .grid-hl, the selected grid label
//   src/js/xmb-shared.js  labelHTML, restingBody, itemIcon, GRID_* constants
//   src/js/xmb.js         _refreshDetail / _showPanel, _layoutGrid / _gridCell
//   src/js/xmb-shared.js  BASE icons are mapped to the repository's own MIT
//                         romfs icons; MaXMB's bundled icon set is not copied
//                         (see THIRD_PARTY_NOTICES.md).
//
// This is a pure data model: no file system, no GL, no timers. It turns the
// navigator state into resolved icon / text draws with pixel geometry; the
// renderer-backed xmb_view walks the cached display list. build_view_scene()
// allocates and is meant to be called when navigation or the viewport
// changes, never from the render loop.
//
// Scope of this step (what is modelled and what waits for its subsystem):
//   - geometry and text of the category row, flat item rows, drilled anchors
//     with their back arrow, parent ghosts, the picture grid with its selected
//     highlight frame and label, and the content-information panel band;
//   - icon classes: glyph (repository romfs system icon), full-colour art
//     (game 16:9 frame, photo/music thumbnails, YouTube frame), folder frame,
//     rounded avatar; unknown `sys:<name>` names map to the fallback icon;
//   - labels: pre/title/resting body/selected d-sub, the game-row hidden
//     label rule, the folder-count line and user-sub line;
//   - deferred: CSS transitions and easing, the dwell timer that reveals the
//     content-information panel and game backdrop, label marquee and word
//     wrap, liquid-glass / glow / icon shading, folder inner thumbnails,
//     trophy badges, item kinds `setting` / `playercard` / `friendcard`,
//     loading spinners, the status bar and audio.

#pragma once

#include "maxmb/xmb_layout.hpp"
#include "maxmb/xmb_model.hpp"

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace maxmb {

enum class view_icon_kind { none, glyph, art, folder, avatar, custom };

struct view_icon {
  view_icon_kind kind = view_icon_kind::none;
  std::string resource;  // repository romfs path ("romfs:/icons/...") or user picture path
  item_kind folder = item_kind::game;
};

// MaXMB `sys:<name>` → repository MIT icon. Unknown names return the
// fallback icon (romfs:/icons/ps3/default.png).
[[nodiscard]] std::string_view sys_icon_resource(std::string_view name) noexcept;
[[nodiscard]] std::string_view default_view_icon_resource() noexcept;
[[nodiscard]] std::string_view folder_view_icon_resource() noexcept;
[[nodiscard]] std::string_view default_avatar_resource() noexcept;
[[nodiscard]] std::string_view back_arrow_resource() noexcept;
[[nodiscard]] view_icon resolve_view_icon(const icon_ref& icon);

// Content-information rows (MaXMB `it.bg` / `it.panel`): the description
// panel replaces the item labels when the description is non-empty. Game rows
// carry their folder backdrop path in `background` and keep their labels.
[[nodiscard]] bool view_shows_panel(const xmb_item& item) noexcept;

struct art_size {
  double width = 0.0;
  double height = 0.0;
};

enum class view_element { category, item, anchor, ghost, grid_cell };

// One icon draw in paint order (categories, then ancestors' anchors / ghosts,
// then the active level's rows or grid cells, selected row last).
struct view_icon_draw {
  view_element element = view_element::item;
  int index = 0;  // item index in its level (or category index)
  view_icon icon;
  bool draw_texture = true;
  bool frame_backdrop = false;  // empty game art frame (white 17%)
  double center_x = 0.0;
  double center_y = 0.0;
  double width = 0.0;
  double height = 0.0;
  double alpha = 1.0;
  double corner_radius = 0.0;
  int z = 1;
};

// Back arrow next to a drilled anchor (.drill-arrow, 2.2vh high, 0.85 opacity).
struct view_arrow_draw {
  int level_index = 0;
  double center_x = 0.0;
  double center_y = 0.0;
  double height = 0.0;
  double alpha = 1.0;
};

// Selected picture's highlight frame (.grid-hl): centred on the cell, sized
// to the fitted art plus the 0.0065h pad on each side.
struct view_grid_frame_draw {
  int item_index = 0;
  double center_x = 0.0;
  double center_y = 0.0;
  double width = 0.0;
  double height = 0.0;
  double corner_radius = 0.0;
};

enum class view_text_role {
  category,     // .cat-label
  item_pre,     // .il-pre (selected row only)
  item_title,   // .il-title
  item_sub,     // .d-sub / .il-sub / .il-usub / .il-vsub (selected grid: grid_sub)
  grid_title,   // selected grid cell title (2.2vh on 2.6vh)
  grid_sub,     // selected grid cell .d-sub (1.75vh)
  panel_title,  // .dp-title
  panel_body,   // .dp-body, one draw per source line
};

struct view_text_draw {
  view_text_role role = view_text_role::item_title;
  std::string text;
  double x = 0.0;        // left edge (centre x when centered)
  double baseline = 0.0; // baseline y
  double alpha = 1.0;
  double max_width = 0.0;  // > 0: clip horizontally to this width
  bool centered = false;
  bool glow = false;
  int z = 1;
  int item_index = -1;
};

struct view_panel_geometry {
  double left = 0.0;
  double top = 0.0;
  double width = 0.0;
  double height = 0.0;
  double pad_left = 0.0;
  double pad_top = 0.0;
  double pad_right = 0.0;
  double pad_bottom = 0.0;
  double title_top = 0.0;  // top of the .dp-title line box
  double body_top = 0.0;   // top of the first .dp-body line box
};

struct xmb_view_scene {
  double width = 0.0;
  double height = 0.0;
  double scale = 1.0;  // height / 1080 for the pre-shaped text sizes
  bool locked = false;
  bool drilled = false;
  bool grid = false;
  bool panel = false;
  std::string category_id;
  std::vector<view_icon_draw> icons;
  std::vector<view_arrow_draw> arrows;
  std::vector<view_grid_frame_draw> grid_frames;
  std::vector<view_text_draw> texts;
  view_panel_geometry panel_geometry;
};

struct view_options {
  double width = 1920.0;
  double height = 1080.0;
  double pixel_ratio = 1.0;
  bool bright_background = false;
  // Optional pixel size of a picture (used by the picture grid fit). Without
  // it, or for a zero size, the grid boxes are sized but no art is fitted.
  std::function<art_size(const view_icon&)> art_size_of;
};

[[nodiscard]] xmb_view_scene build_view_scene(const xmb_navigator& navigator,
                                              const view_options& options = {});

}  // namespace maxmb
