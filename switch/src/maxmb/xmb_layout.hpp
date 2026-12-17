// MaXMB XMB layout and navigation model (Switch port): where the category
// row, the item rows, the drilled anchors and ghosts, the picture grid and
// the content-information panel sit, and how the cursor moves between them.
//
// Specification: MaXMB (github.com/MaxiBono/MaXMB, MIT) —
//   src/js/xmb-shared.js  SPINE_X, spineNow, CAT_*, ITEM_*, CARD_*,
//                         DRILL_*, GHOST_DX, GRID_*, drillX
//   src/js/xmb.js         _layoutCats, _drillOffset, _rowTops, _layoutItems,
//                         _layoutGrid, _gridCell, _showPanel, _renderItems
//                         (ghost rules), _windowRange, _gotoCat, _drill,
//                         _back, _navSide, _gridMove, _smoothStep, _snapScroll
//   src/js/ui-core.js     holdAccel (thresholds only; see below)
//
// This is a pure model: no file system, no rendering, and no work for a
// render loop. build_frame_layout() allocates its result and is meant to be
// called when the navigation state or the viewport changes and cached until
// then.
//
// Scope of this step (what is modelled and what waits for its subsystem):
//   - all metric constants of xmb-shared.js that place the cross (fractions
//     of the viewport width / height), the category row in normal and drilled
//     states, the item rows (root with the category-row gap above, drilled
//     with a mirrored gap), the drill offsets for active / anchor / ancestor
//     columns, the picture grid, the description panel anchor and the grid
//     picture fit;
//   - the navigation state of xmb.js without timers or animation: the category
//     selection with its remembered per-column top-level row (_colSel),
//     drilling into `drill` rows (level stack, head anchor, grid detection for
//     folders of pictures, background-blur flag), going back, horizontal and
//     vertical movement (including the grid's row jumps and the held-row
//     acceleration based on the repeat count), the visible row window and its
//     keep margin, and snap-scroll column detection;
//   - the frame placements: active rows / grid cells inside the visible
//     window, ancestor anchors, the parent's ghosts, category slots and the
//     description panel anchor.
//   - CSS-only styling (fonts, text shadows, transitions, glow animations,
//     icon sizes and label margins) waits for the renderer step; only the
//     numbers that the JavaScript layout itself writes are modelled here.
//   - item kinds `setting`, `playercard` and `friendcard` do not exist in
//     xmb_item_kind yet (their content subsystems come later): settings' block
//     on left/right movement and the card left offsets (CARD_X /
//     CARD_COMPACT_X, no ghosts for cards) are documented constants here and
//     are wired when those kinds are modelled; `_held` (Trophy Collection
//     triangle panel) is not modelled;
//   - transitions / easing (_drillAnim, _smoothTick, _glideBy, CSS
//     transitions), audio, dwell timers (DWELL_MS reveal), actions of
//     non-drill rows (launch / open player / settings) and the status-bar /
//     info-box styling are other subsystems.

#pragma once

#include "maxmb/xmb_model.hpp"

#include <cstddef>
#include <map>
#include <string>
#include <vector>

namespace maxmb {

// ------------------------------------------------------------- metrics
// Fractions of the viewport, as in xmb-shared.js (1920x1080 captures).

inline constexpr double kSpineX = 0.295;              // selected category / item spine, x
inline constexpr double kSpineLockedX = 0.5;          // "Log In" column centred before login
inline constexpr double kCatY = 290.0 / 1080.0;       // unselected category icon centre, y
inline constexpr double kCatSelectedY = 281.0 / 1080.0;
inline constexpr double kCatGapSelected = 210.0 / 1920.0;  // selected category <-> neighbours
inline constexpr double kCatGap = 199.0 / 1920.0;     // pitch between other categories
inline constexpr double kItemSpineY = 505.0 / 1080.0; // selected row centre, y
inline constexpr double kItemBelowY = 680.0 / 1080.0; // first row below the selection
inline constexpr double kItemAboveY = 120.0 / 1080.0; // first row above (root level)
inline constexpr double kItemPitch = 80.0 / 1080.0;   // non-selected row pitch
inline constexpr double kGamePitch = 96.0 / 1080.0;   // game rows are slightly taller
inline constexpr double kCardX = 86.0 / 1920.0;       // friend card offsets (kinds not modelled yet)
inline constexpr double kCardCompactX = 36.0 / 1920.0;
inline constexpr double kDrillActiveX = 625.0 / 1920.0;
inline constexpr double kDrillAnchorX = 303.0 / 1920.0;
inline constexpr double kDrillStep = 322.0 / 1920.0;
inline constexpr double kGhostDx = 152.0 / 1920.0;    // parent's other rows, right of its anchor
inline constexpr int kGhostRange = 10;                // ghosts: |j - sel| <= 10
inline constexpr double kGhostOpacity = 0.22;         // styles.css .item.item-ghost
inline constexpr double kGhostScale = 0.75;
inline constexpr double kGhostAboveFactor = 0.95;     // pulled toward the spine (above)
inline constexpr double kGhostBelowFactor = 0.89;
inline constexpr double kDetailOffsetX = 150.0 / 1920.0;  // description rectangle anchor
inline constexpr double kDetailY = 417.0 / 1080.0;
inline constexpr int kGridCols = 5;
inline constexpr double kGridX0 = 5.0;                // px at 1920, from the drilled spine
inline constexpr double kGridDx = 243.0;              // px at 1920 between columns
inline constexpr double kGridBoxW = 207.0;            // px at 1920 (unselected)
inline constexpr double kGridBoxH = 155.0;            // px at 1080
inline constexpr double kGridBoxSelW = 255.0;         // px at 1920 (selected)
inline constexpr double kGridBoxSelH = 190.0;         // px at 1080
inline constexpr double kGridRowStep = 255.0 / 1080.0;  // first row above / below the selection
inline constexpr double kGridRowGap = 160.0 / 1080.0;   // further rows
inline constexpr int kGridVisibleRows = 4;            // |r| <= 4 visible
inline constexpr double kGridArtPadY = 0.0065;        // highlight pad, fraction of height
inline constexpr double kGridLabelGapY = 0.004;       // label gap under the frame

// MaXMB spineNow: 0.5 before anyone logs in, SPINE_X afterwards.
[[nodiscard]] double spine_fraction(bool locked) noexcept;

// MaXMB drillX(li, active): x (fraction of width) of level `li` when
// `active_level` is the open level. 0 <= level_index <= active_level; any
// active_level <= 0 gives the root spine (as MaXMB's `active === 0` branch).
[[nodiscard]] double drill_x(int level_index, int active_level, bool locked) noexcept;

// MaXMB _drillOffset(active): drillX(active, active) - spineNow.
[[nodiscard]] double drill_offset(int active_level, bool locked) noexcept;

// MaXMB onPx (Math.round(v * dpr) / dpr, rounding halves up as JavaScript).
[[nodiscard]] double snap_to_pixel(double value, double pixel_ratio) noexcept;

// ------------------------------------------------------------- categories

struct category_placement {
  int index = 0;
  double x = 0.0;  // px, icon centre
  double y = 0.0;
  double opacity = 1.0;
  bool selected = false;
  bool label_visible = false;
};

// MaXMB _layoutCats + layout constants. `active_level` 0 is the normal
// category row; > 0 is drilled (only the current category stays, above the
// root anchor). `bright_background` is MaXMB's brightDef (bright background
// with the reactive glass icon style: unselected categories 0.95 instead of
// 0.78). `selected` is clamped into [0, column_count - 1] when non-empty.
[[nodiscard]] std::vector<category_placement> layout_categories(
    int column_count, int selected, bool locked, int active_level,
    double width, double height, bool bright_background = false);

// ------------------------------------------------------------------- rows

// MaXMB rowH: game rows use GAME_PITCH, every other kind ITEM_PITCH.
[[nodiscard]] double row_pitch(xmb_item_kind kind, double height) noexcept;

// MaXMB _rowTops: row centres (px) around `selected`. Root levels
// (level_index == 0) start rows above the selection at ITEM_ABOVE_Y; drilled
// levels mirror the below gap (ITEM_SPINE_Y - (ITEM_BELOW_Y - ITEM_SPINE_Y)).
// `selected` is clamped into [0, items.size() - 1] when non-empty; empty items
// give an empty vector.
[[nodiscard]] std::vector<double> row_tops(const std::vector<xmb_item>& items,
                                           int selected, int level_index,
                                           double height);

struct item_placement {
  int index = 0;
  double x = 0.0;  // px, item box centre (pixel-snapped)
  double y = 0.0;
  double opacity = 1.0;
  int z = 1;
  bool selected = false;
};

// MaXMB _layoutItems for one flat level (all items, not only the visible
// window): x is the level's spine (no card kinds yet), y is row_tops snapped
// to whole device pixels; selected rows are opaque with z 5, the others 0.55
// with z 1.
[[nodiscard]] std::vector<item_placement> layout_flat_items(
    const std::vector<xmb_item>& items, int selected, int level_index,
    bool locked, int active_level, double width, double height,
    double pixel_ratio = 1.0);

// ------------------------------------------------------------------- grid

// MaXMB grid dy(r): signed offset (px) of a cell row relative to the selected
// row (255 at r = ±1, then 160 more per further row; 0 at r = 0).
[[nodiscard]] double grid_row_dy(int row, double height) noexcept;

struct grid_cell_placement {
  int index = 0;
  int row = 0;   // relative to the selected row
  int col = 0;   // 0 .. GRID_COLS - 1
  double x = 0.0;  // px, cell centre
  double y = 0.0;
  int z = 1;
  bool selected = false;
  bool visible = true;  // |row| <= 4 (MaXMB sets visibility hidden past that)
  double box_w = 0.0;   // art-frame box (selected 255x190, else 207x155, scaled)
  double box_h = 0.0;
};

// MaXMB _layoutGrid for every item of a picture folder: 5 columns 243 px
// apart from the drilled active spine (GRID_X0 on top of DRILL_ACTIVE_X) and
// rows around the selected row. The frame box is the selected / normal
// GRID_BOX scaled to the viewport.
[[nodiscard]] std::vector<grid_cell_placement> layout_grid_cells(
    const std::vector<xmb_item>& items, int selected, bool locked,
    double width, double height);

// MaXMB grid dy for rows: [-5, 6] cell rows around the selected row.
// Flat lists: [sel - (snap ? 14 : 9), sel + 14].
struct window_range {
  int first = 0;
  int last = -1;  // last < first: empty
  [[nodiscard]] bool empty() const noexcept { return last < first; }
};

[[nodiscard]] window_range window_range_for(int item_count, int selected,
                                             bool grid, bool snap_scroll);

// _ensureWindow keeps rows in [first - 4, last + 4].
[[nodiscard]] window_range window_keep_range(const window_range& range) noexcept;

// MaXMB _gridCell: fit a picture inside the selected / normal box, the
// highlight frame around the fitted picture (pad = 0.0065 * height) and the
// selected label's left / top relative to the cell (the cell's left / top as
// MaXMB writes them on .item-label). With image_width/height <= 0 the box is
// still sized, the art / frame / label values are 0.
struct grid_art_fit {
  double box_w = 0.0;
  double box_h = 0.0;
  double art_w = 0.0;
  double art_h = 0.0;
  double frame_w = 0.0;  // .grid-hl width  (art + 2 * pad)
  double frame_h = 0.0;
  double pad = 0.0;
  double label_left = 0.0;
  double label_top = 0.0;
};

[[nodiscard]] grid_art_fit fit_grid_art(double image_width, double image_height,
                                         bool selected, double width,
                                         double height) noexcept;

// ------------------------------------------------------------ description

struct xmb_point {
  double x = 0.0;
  double y = 0.0;
};

// MaXMB _showPanel: left/top of the content-information rectangle (item-detail)
// beside the active spine of `active_level` (fraction 150/1920 right of the
// spine, top at 417/1080).
[[nodiscard]] xmb_point detail_panel_position(int active_level, bool locked,
                                                double width, double height) noexcept;

// MaXMB _snapScroll column test (music, photo, video, game, friends, sec:*;
// Trophy Collection lists are not modelled).
[[nodiscard]] bool is_snap_scroll_column(std::string_view column_id) noexcept;

// ------------------------------------------------------------ navigation

// The cursor and level stack of one XMB session (the pure state part of
// MaXMB's Xmb without DOM / audio / timers). It owns the column list it was
// given; levels are stored as a drill path of item indices into the current
// column, so the model stays valid when moved or copied.
class xmb_navigator {
 public:
  xmb_navigator() = default;
  explicit xmb_navigator(std::vector<xmb_column> columns, bool locked = false);

  // Replaces the columns and resets to the first category, first row, root
  // level; clears the remembered per-column rows (like a fresh menu build).
  void reset(std::vector<xmb_column> columns, bool locked = false);

  [[nodiscard]] const std::vector<xmb_column>& columns() const noexcept {
    return columns_;
  }
  [[nodiscard]] bool locked() const noexcept { return locked_; }
  // The caller keeps the columns consistent (locked: only the users column).
  void set_locked(bool locked) noexcept { locked_ = locked; }

  [[nodiscard]] int selected_category() const noexcept { return selected_category_; }
  [[nodiscard]] const xmb_column* current_column() const noexcept;

  // Levels: 0 when there are no columns, otherwise 1 + drill depth.
  [[nodiscard]] std::size_t level_count() const noexcept;
  [[nodiscard]] const std::vector<xmb_item>* items_at_level(
      std::size_t level_index) const noexcept;
  [[nodiscard]] int selected_at_level(std::size_t level_index) const noexcept;
  [[nodiscard]] const xmb_item* selected_item_at_level(
      std::size_t level_index) const noexcept;
  [[nodiscard]] bool is_grid_at_level(std::size_t level_index) const noexcept;
  [[nodiscard]] bool blur_background_at_level(std::size_t level_index) const noexcept;

  // The active (last) level.
  [[nodiscard]] const std::vector<xmb_item>* current_items() const noexcept;
  [[nodiscard]] const xmb_item* selected_item() const noexcept;
  [[nodiscard]] bool current_is_grid() const noexcept;
  [[nodiscard]] bool current_blurs_background() const noexcept;

  [[nodiscard]] bool snap_scroll() const noexcept;
  [[nodiscard]] window_range current_window() const noexcept;

  // MaXMB _gotoCat: remembers the leaving column's top-level row when at the
  // root level only, switches to `index`, restores the remembered row
  // (clamped to the column's rows) and resets the level stack. False when
  // `index` is out of range or already selected.
  bool goto_category(int index);

  // MaXMB _navSide(dir), dir = -1 (left) / +1 (right): on a picture grid
  // moves between cells in the row; on the root level switches categories
  // (unless locked); inside a submenu does nothing.
  bool move_horizontal(int direction);

  // MaXMB up / down: dir = -1 / +1. `repeat_count` is 0 for a fresh press and
  // the number of held repeat events since it (MaXMB's _smoothN): the step
  // grows 1 / 2 / 4 / 10 rows at 45 / 90 / 150 repeats, capped at a tenth of
  // the list's rows (rows in a grid), at least one. Picture grids move a row
  // in the same column (clamped to the first / last row; at the top and
  // bottom edges past the list stops). False when the selection did not move.
  bool move_vertical(int direction, int repeat_count = 0);

  // MaXMB _drill via _activate for a `drill` row: pushes a level on the
  // drilled row's children, selection 0. A non-empty folder whose children
  // are all photos is shown as a grid; the background blurs in the Settings
  // column and is inherited by deeper levels. False for other kinds.
  bool drill_selected();

  // MaXMB _back: leaves the current submenu. False at the root level.
  bool back();

 private:
  struct level_state {
    int selected = 0;
    bool grid = false;
    bool blur = false;
  };

  [[nodiscard]] const std::vector<xmb_item>* items_for_depth(
      std::size_t level_index) const noexcept;

  std::vector<xmb_column> columns_;
  int selected_category_ = 0;
  bool locked_ = false;
  std::vector<level_state> levels_;
  std::vector<std::size_t> drill_path_;  // drill_path_[i]: row chosen at level i
  std::map<std::string, int> remembered_rows_;  // _colSel by column id
};

// ---------------------------------------------------------- frame layout

struct layout_options {
  double width = 1920.0;
  double height = 1080.0;
  double pixel_ratio = 1.0;
  bool bright_background = false;
};

struct anchor_placement {
  int level_index = 0;
  int item_index = 0;
  double x = 0.0;  // px, icon centre
  double y = 0.0;
  double opacity = 0.8;  // parent 0.8, further ancestors 0.5
  int z = 1;
};

struct ghost_placement {
  int level_index = 0;
  int item_index = 0;
  double x = 0.0;  // px, icon centre
  double y = 0.0;
  double opacity = kGhostOpacity;
  double scale = kGhostScale;
  int z = 1;
};

// Everything one frame of the XMB cross draws, from the navigator's state:
// category slots, ancestor anchors (levels before the active one), the
// active level's rows or grid cells inside the visible window, the parent's
// ghosts (only level active - 1, icons of rows within GHOST_RANGE of its
// selection, pulled toward the spine), and the description panel anchor.
struct xmb_frame_layout {
  bool drilled = false;
  bool grid = false;
  double spine_x = 0.0;      // active level's spine, px
  double item_spine_y = 0.0; // px
  std::vector<category_placement> categories;
  std::vector<anchor_placement> anchors;
  std::vector<ghost_placement> ghosts;
  std::vector<item_placement> items;           // flat active level
  std::vector<grid_cell_placement> grid_cells; // grid active level
  xmb_point detail_panel;
};

[[nodiscard]] xmb_frame_layout build_frame_layout(
    const xmb_navigator& navigator, const layout_options& options = {});

}  // namespace maxmb
