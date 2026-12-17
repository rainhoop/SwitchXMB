#include "maxmb/xmb_layout.hpp"

#include <algorithm>
#include <cmath>
#include <string_view>

namespace maxmb {
namespace {

[[nodiscard]] int clamp_selected(int selected, std::size_t count) noexcept {
  if (count == 0) return 0;
  const int last = static_cast<int>(count - 1);
  return std::clamp(selected, 0, last);
}

[[nodiscard]] double js_sign(int value) noexcept {
  return value > 0 ? 1.0 : value < 0 ? -1.0 : 0.0;
}

// MaXMB Math.round: halves round toward +infinity.
[[nodiscard]] double js_round(double value) noexcept {
  return std::floor(value + 0.5);
}

[[nodiscard]] double strip_pixel_ratio(double pixel_ratio) noexcept {
  return pixel_ratio > 0.0 ? pixel_ratio : 1.0;
}

[[nodiscard]] grid_cell_placement grid_cell_at(
    int index, int selected, double sx, double sy, double width,
    double height) {
  const int row0 = selected / kGridCols;
  const int row = index / kGridCols - row0;
  const int col = index % kGridCols;
  grid_cell_placement cell;
  cell.index = index;
  cell.row = row;
  cell.col = col;
  cell.x = sx + (kGridX0 + col * kGridDx) / 1920.0 * width;
  cell.y = sy + grid_row_dy(row, height);
  cell.selected = index == selected;
  cell.z = cell.selected ? 5 : 1;
  cell.visible = std::abs(row) <= kGridVisibleRows;
  cell.box_w = (cell.selected ? kGridBoxSelW : kGridBoxW) / 1920.0 * width;
  cell.box_h = (cell.selected ? kGridBoxSelH : kGridBoxH) / 1080.0 * height;
  return cell;
}

}  // namespace

// ------------------------------------------------------------- metrics

double spine_fraction(bool locked) noexcept {
  return locked ? kSpineLockedX : kSpineX;
}

double drill_x(int level_index, int active_level, bool locked) noexcept {
  if (active_level <= 0) return spine_fraction(locked);
  if (level_index == active_level) return kDrillActiveX;
  return kDrillAnchorX - (active_level - 1 - level_index) * kDrillStep;
}

double drill_offset(int active_level, bool locked) noexcept {
  return drill_x(active_level, active_level, locked) - spine_fraction(locked);
}

double snap_to_pixel(double value, double pixel_ratio) noexcept {
  const double ratio = strip_pixel_ratio(pixel_ratio);
  return js_round(value * ratio) / ratio;
}

// ------------------------------------------------------------- categories

std::vector<category_placement> layout_categories(
    int column_count, int selected, bool locked, int active_level,
    double width, double height, bool bright_background) {
  std::vector<category_placement> out;
  if (column_count <= 0) return out;
  out.reserve(static_cast<std::size_t>(column_count));
  const int sel = clamp_selected(selected, static_cast<std::size_t>(column_count));

  if (active_level > 0) {
    // Drilled: only the current category stays, directly above the root
    // anchor of the open sub-menu; all others are hidden.
    const double anchor_x = width * drill_x(0, active_level, locked);
    const double cy = height * kCatSelectedY;
    for (int i = 0; i < column_count; ++i) {
      category_placement slot;
      slot.index = i;
      slot.x = anchor_x;
      slot.y = cy;
      slot.selected = i == sel;
      slot.opacity = slot.selected ? 0.85 : 0.0;
      slot.label_visible = false;
      out.push_back(slot);
    }
    return out;
  }

  const double cx = width * spine_fraction(locked);
  for (int i = 0; i < column_count; ++i) {
    const int d = i - sel;
    const int ad = std::abs(d);
    const double off =
        ad == 0 ? 0.0
                : js_sign(d) * (kCatGapSelected + (ad - 1) * kCatGap) * width;
    category_placement slot;
    slot.index = i;
    slot.x = cx + off;
    slot.y = height * (d == 0 ? kCatSelectedY : kCatY);
    slot.selected = d == 0;
    slot.opacity = d == 0 ? 1.0 : (bright_background ? 0.95 : 0.78);
    slot.label_visible = d == 0;
    out.push_back(slot);
  }
  return out;
}

// ------------------------------------------------------------------- rows

double row_pitch(xmb_item_kind kind, double height) noexcept {
  return (kind == xmb_item_kind::game ? kGamePitch : kItemPitch) * height;
}

std::vector<double> row_tops(const std::vector<xmb_item>& items, int selected,
                             int level_index, double height) {
  const int n = static_cast<int>(items.size());
  std::vector<double> tops(static_cast<std::size_t>(n), 0.0);
  if (n == 0) return tops;
  const int sel = clamp_selected(selected, items.size());
  const double sy = height * kItemSpineY;
  tops[static_cast<std::size_t>(sel)] = sy;

  // Root levels leave the category row between the selection and the first
  // row above; drilled levels mirror the gap below.
  const double first_above =
      level_index == 0 ? height * kItemAboveY : sy - (height * kItemBelowY - sy);

  for (int j = sel + 1; j < n; ++j) {
    const double r = row_pitch(items[static_cast<std::size_t>(j)].kind, height);
    if (j == sel + 1) {
      tops[static_cast<std::size_t>(j)] =
          height * kItemBelowY + (r - kItemPitch * height) / 2.0;
    } else {
      const double prev =
          row_pitch(items[static_cast<std::size_t>(j - 1)].kind, height);
      tops[static_cast<std::size_t>(j)] =
          tops[static_cast<std::size_t>(j - 1)] + (prev + r) / 2.0;
    }
  }
  for (int j = sel - 1; j >= 0; --j) {
    const double r = row_pitch(items[static_cast<std::size_t>(j)].kind, height);
    if (j == sel - 1) {
      tops[static_cast<std::size_t>(j)] =
          first_above - (r - kItemPitch * height) / 2.0;
    } else {
      const double next =
          row_pitch(items[static_cast<std::size_t>(j + 1)].kind, height);
      tops[static_cast<std::size_t>(j)] =
          tops[static_cast<std::size_t>(j + 1)] - (next + r) / 2.0;
    }
  }
  return tops;
}

std::vector<item_placement> layout_flat_items(
    const std::vector<xmb_item>& items, int selected, int level_index,
    bool locked, int active_level, double width, double height,
    double pixel_ratio) {
  std::vector<item_placement> out;
  if (items.empty()) return out;
  const int sel = clamp_selected(selected, items.size());
  const double sx = width * drill_x(active_level, active_level, locked);
  const std::vector<double> tops = row_tops(items, sel, level_index, height);
  const double ratio = strip_pixel_ratio(pixel_ratio);
  out.reserve(items.size());
  for (std::size_t j = 0; j < items.size(); ++j) {
    item_placement slot;
    slot.index = static_cast<int>(j);
    slot.x = snap_to_pixel(sx, ratio);
    slot.y = snap_to_pixel(tops[j], ratio);
    slot.selected = static_cast<int>(j) == sel;
    slot.opacity = slot.selected ? 1.0 : 0.55;
    slot.z = slot.selected ? 5 : 1;
    out.push_back(slot);
  }
  return out;
}

// ------------------------------------------------------------------- grid

double grid_row_dy(int row, double height) noexcept {
  if (row == 0) return 0.0;
  return js_sign(row) * (255.0 + (std::abs(row) - 1) * 160.0) / 1080.0 * height;
}

std::vector<grid_cell_placement> layout_grid_cells(
    const std::vector<xmb_item>& items, int selected, bool locked,
    double width, double height) {
  std::vector<grid_cell_placement> out;
  if (items.empty()) return out;
  const int sel = clamp_selected(selected, items.size());
  const double sx = width * drill_x(1, 1, locked);  // grids are always drilled
  const double sy = height * kItemSpineY;
  out.reserve(items.size());
  for (std::size_t j = 0; j < items.size(); ++j) {
    out.push_back(grid_cell_at(static_cast<int>(j), sel, sx, sy, width, height));
  }
  return out;
}

window_range window_range_for(int item_count, int selected, bool grid,
                              bool snap_scroll) {
  if (item_count <= 0) return {0, -1};
  const int n = item_count;
  const int s = clamp_selected(selected, static_cast<std::size_t>(item_count));
  if (grid) {
    const int r = s / kGridCols;
    window_range range;
    range.first = std::max(0, (r - 5) * kGridCols);
    range.last = std::min(n - 1, (r + 6) * kGridCols - 1);
    return range;
  }
  window_range range;
  range.first = std::max(0, s - (snap_scroll ? 14 : 9));
  range.last = std::min(n - 1, s + 14);
  return range;
}

window_range window_keep_range(const window_range& range) noexcept {
  return {range.first - 4, range.last + 4};
}

grid_art_fit fit_grid_art(double image_width, double image_height,
                          bool selected, double width,
                          double height) noexcept {
  grid_art_fit fit;
  fit.box_w = (selected ? kGridBoxSelW : kGridBoxW) / 1920.0 * width;
  fit.box_h = (selected ? kGridBoxSelH : kGridBoxH) / 1080.0 * height;
  fit.pad = kGridArtPadY * height;
  if (image_width <= 0.0 || image_height <= 0.0) return fit;
  const double k = std::min(fit.box_w / image_width, fit.box_h / image_height);
  fit.art_w = image_width * k;
  fit.art_h = image_height * k;
  fit.frame_w = fit.art_w + 2.0 * fit.pad;
  fit.frame_h = fit.art_h + 2.0 * fit.pad;
  fit.label_left = (fit.box_w - fit.art_w) / 2.0 - fit.pad;
  fit.label_top = fit.box_h / 2.0 + fit.art_h / 2.0 + fit.pad +
                  kGridLabelGapY * height;
  return fit;
}

// ------------------------------------------------------------ description

xmb_point detail_panel_position(int active_level, bool locked, double width,
                                double height) noexcept {
  const double sx = width * drill_x(active_level, active_level, locked);
  return {sx + kDetailOffsetX * width, height * kDetailY};
}

bool is_snap_scroll_column(std::string_view column_id) noexcept {
  return column_id == "music" || column_id == "photo" ||
         column_id == "video" || column_id == "game" ||
         column_id == "friends" || column_id.starts_with("sec:");
}

// ------------------------------------------------------------ navigation

xmb_navigator::xmb_navigator(std::vector<xmb_column> columns, bool locked) {
  reset(std::move(columns), locked);
}

void xmb_navigator::reset(std::vector<xmb_column> columns, bool locked) {
  columns_ = std::move(columns);
  locked_ = locked;
  selected_category_ = 0;
  drill_path_.clear();
  levels_.clear();
  remembered_rows_.clear();
  if (!columns_.empty()) levels_.push_back(level_state{0, false, false});
}

const xmb_column* xmb_navigator::current_column() const noexcept {
  if (selected_category_ < 0 ||
      static_cast<std::size_t>(selected_category_) >= columns_.size()) {
    return nullptr;
  }
  return &columns_[static_cast<std::size_t>(selected_category_)];
}

const std::vector<xmb_item>* xmb_navigator::items_for_depth(
    std::size_t level_index) const noexcept {
  const xmb_column* column = current_column();
  if (!column || level_index >= levels_.size()) return nullptr;
  const std::vector<xmb_item>* items = &column->items;
  for (std::size_t step = 0; step < level_index; ++step) {
    const std::size_t row = drill_path_[step];
    if (!items || row >= items->size()) return nullptr;
    items = &(*items)[row].children;
  }
  return items;
}

std::size_t xmb_navigator::level_count() const noexcept {
  if (columns_.empty()) return 0;
  return levels_.size();
}

const std::vector<xmb_item>* xmb_navigator::items_at_level(
    std::size_t level_index) const noexcept {
  return items_for_depth(level_index);
}

int xmb_navigator::selected_at_level(std::size_t level_index) const noexcept {
  if (level_index >= levels_.size()) return -1;
  return levels_[level_index].selected;
}

const xmb_item* xmb_navigator::selected_item_at_level(
    std::size_t level_index) const noexcept {
  const std::vector<xmb_item>* items = items_for_depth(level_index);
  if (!items || level_index >= levels_.size()) return nullptr;
  const int selected = levels_[level_index].selected;
  if (selected < 0 || static_cast<std::size_t>(selected) >= items->size()) {
    return nullptr;
  }
  return &(*items)[static_cast<std::size_t>(selected)];
}

bool xmb_navigator::is_grid_at_level(std::size_t level_index) const noexcept {
  if (level_index >= levels_.size()) return false;
  return levels_[level_index].grid;
}

bool xmb_navigator::blur_background_at_level(
    std::size_t level_index) const noexcept {
  if (level_index >= levels_.size()) return false;
  return levels_[level_index].blur;
}

const std::vector<xmb_item>* xmb_navigator::current_items() const noexcept {
  if (levels_.empty()) return nullptr;
  return items_for_depth(levels_.size() - 1);
}

const xmb_item* xmb_navigator::selected_item() const noexcept {
  if (levels_.empty()) return nullptr;
  return selected_item_at_level(levels_.size() - 1);
}

bool xmb_navigator::current_is_grid() const noexcept {
  return levels_.empty() ? false : levels_.back().grid;
}

bool xmb_navigator::current_blurs_background() const noexcept {
  return levels_.empty() ? false : levels_.back().blur;
}

bool xmb_navigator::snap_scroll() const noexcept {
  const xmb_column* column = current_column();
  return column ? is_snap_scroll_column(column->id) : false;
}

window_range xmb_navigator::current_window() const noexcept {
  const std::vector<xmb_item>* items = current_items();
  if (!items || levels_.empty()) return {0, -1};
  return window_range_for(static_cast<int>(items->size()),
                          levels_.back().selected, levels_.back().grid,
                          snap_scroll());
}

bool xmb_navigator::goto_category(int index) {
  if (index < 0 || static_cast<std::size_t>(index) >= columns_.size()) {
    return false;
  }
  if (index == selected_category_) return false;
  // Remember the top-level row of the column we leave (only at the root).
  if (levels_.size() == 1) {
    remembered_rows_[columns_[static_cast<std::size_t>(selected_category_)].id] =
        levels_[0].selected;
  }
  selected_category_ = index;
  const xmb_column& column = columns_[static_cast<std::size_t>(index)];
  int selected = 0;
  if (const auto it = remembered_rows_.find(column.id);
      it != remembered_rows_.end()) {
    selected = it->second;
  }
  if (selected < 0) selected = 0;
  if (static_cast<std::size_t>(selected) >= column.items.size()) {
    selected = column.items.empty() ? 0 : static_cast<int>(column.items.size() - 1);
  }
  drill_path_.clear();
  levels_.clear();
  levels_.push_back(level_state{selected, false, false});
  return true;
}

bool xmb_navigator::move_horizontal(int direction) {
  if (direction != -1 && direction != 1) return false;
  if (levels_.empty()) return false;
  const std::vector<xmb_item>* items = current_items();
  if (levels_.back().grid) {
    if (!items || items->empty()) return false;
    const int n = static_cast<int>(items->size());
    int& selected = levels_.back().selected;
    selected = clamp_selected(selected, items->size());
    if (direction < 0 && selected % kGridCols == 0) return false;
    if (direction > 0 &&
        (selected % kGridCols == kGridCols - 1 || selected >= n - 1)) {
      return false;
    }
    const int to = selected + direction;
    if (to < 0 || to >= n || to == selected) return false;
    selected = to;
    return true;
  }
  // A `setting` row blocks horizontal movement in MaXMB; that kind is not
  // modelled yet.
  if (levels_.size() > 1) return false;
  const int next = selected_category_ + direction;
  if (!locked_ && next >= 0 &&
      static_cast<std::size_t>(next) < columns_.size()) {
    return goto_category(next);
  }
  return false;
}

bool xmb_navigator::move_vertical(int direction, int repeat_count) {
  if (direction != -1 && direction != 1) return false;
  if (levels_.empty()) return false;
  const std::vector<xmb_item>* items = current_items();
  if (!items) return false;
  const int n = static_cast<int>(items->size());
  // MaXMB _smoothList: only lists of more than one row scroll; a single-row
  // list cannot move in either mode.
  if (n <= 1) return false;

  level_state& level = levels_.back();
  const int selected = clamp_selected(level.selected, items->size());
  const int repeats = std::max(0, repeat_count);
  const int rows = level.grid ? (n + kGridCols - 1) / kGridCols : n;
  const int multiplier =
      repeats < 45 ? 1 : repeats < 90 ? 2 : repeats < 150 ? 4 : 10;
  const int step = std::max(1, std::min(multiplier, rows / 10));

  int to = 0;
  if (level.grid) {
    // MaXMB _smoothStep grid branch: a row at a time in the same column; past
    // the first / last row the cursor lands on the same column's first row or
    // the list's last item; at the very edges it stays.
    to = selected + direction * kGridCols * step;
    if (to < 0) {
      if (selected < kGridCols) return false;
      to = selected % kGridCols;
    }
    if (to >= n) {
      if (selected / kGridCols == (n - 1) / kGridCols) return false;
      to = n - 1;
    }
  } else {
    to = std::clamp(selected + direction * step, 0, n - 1);
  }
  if (to == selected) return false;
  level.selected = to;
  return true;
}

bool xmb_navigator::drill_selected() {
  if (levels_.empty()) return false;
  const std::vector<xmb_item>* items = current_items();
  if (!items) return false;
  const int selected = levels_.back().selected;
  if (selected < 0 || static_cast<std::size_t>(selected) >= items->size()) {
    return false;
  }
  const xmb_item& item = (*items)[static_cast<std::size_t>(selected)];
  if (item.kind != xmb_item_kind::drill) return false;

  bool grid = !item.children.empty();
  for (const xmb_item& child : item.children) {
    if (child.kind != xmb_item_kind::photo) {
      grid = false;
      break;
    }
  }
  const xmb_column* column = current_column();
  const bool blur = (column && column->id == "settings") || levels_.back().blur;

  drill_path_.push_back(static_cast<std::size_t>(selected));
  levels_.push_back(level_state{0, grid, blur});
  return true;
}

bool xmb_navigator::back() {
  if (levels_.size() <= 1) return false;
  levels_.pop_back();
  drill_path_.pop_back();
  return true;
}

// ---------------------------------------------------------- frame layout

xmb_frame_layout build_frame_layout(const xmb_navigator& navigator,
                                    const layout_options& options) {
  xmb_frame_layout frame;
  const std::size_t levels = navigator.level_count();
  if (levels == 0) return frame;
  const int active = static_cast<int>(levels - 1);
  const double w = options.width;
  const double h = options.height;
  const double ratio = strip_pixel_ratio(options.pixel_ratio);
  const bool locked = navigator.locked();

  frame.drilled = active > 0;
  frame.grid = navigator.is_grid_at_level(levels - 1);
  frame.spine_x = w * drill_x(active, active, locked);
  frame.item_spine_y = h * kItemSpineY;

  frame.categories = layout_categories(
      static_cast<int>(navigator.columns().size()),
      navigator.selected_category(), locked, active, w, h,
      options.bright_background);

  // Active level: rows or picture-grid cells inside the visible window.
  const std::vector<xmb_item>* items = navigator.current_items();
  const int count = items ? static_cast<int>(items->size()) : 0;
  const int selected = navigator.selected_at_level(levels - 1);
  const window_range range = navigator.current_window();
  if (items && !range.empty()) {
    const int first = std::clamp(range.first, 0, count - 1);
    const int last = std::clamp(range.last, 0, count - 1);
    if (frame.grid) {
      const int sel = clamp_selected(selected, items->size());
      for (int j = first; j <= last; ++j) {
        frame.grid_cells.push_back(
            grid_cell_at(j, sel, frame.spine_x, frame.item_spine_y, w, h));
      }
    } else {
      const std::vector<double> tops =
          row_tops(*items, selected, active, h);
      const double x = snap_to_pixel(frame.spine_x, ratio);
      for (int j = first; j <= last; ++j) {
        item_placement slot;
        slot.index = j;
        slot.x = x;
        slot.y = snap_to_pixel(tops[static_cast<std::size_t>(j)], ratio);
        slot.selected = j == selected;
        slot.opacity = slot.selected ? 1.0 : 0.55;
        slot.z = slot.selected ? 5 : 1;
        frame.items.push_back(slot);
      }
    }
  }

  // Ancestor anchors: one per level below the active one.
  for (int li = 0; li < active; ++li) {
    const xmb_item* item =
        navigator.selected_item_at_level(static_cast<std::size_t>(li));
    if (!item) continue;
    anchor_placement anchor;
    anchor.level_index = li;
    anchor.item_index = navigator.selected_at_level(static_cast<std::size_t>(li));
    anchor.x = w * drill_x(li, active, locked);
    anchor.y = frame.item_spine_y;
    anchor.opacity = li == active - 1 ? 0.8 : 0.5;
    anchor.z = 1;
    frame.anchors.push_back(anchor);
  }

  // Ghosts: the parent level's other rows (icons only), within 10 rows of
  // its selection. Only the level just before the active one has them.
  if (active > 0) {
    const int parent = active - 1;
    const std::vector<xmb_item>* parent_items =
        navigator.items_at_level(static_cast<std::size_t>(parent));
    if (parent_items && !parent_items->empty()) {
      const int parent_sel =
          clamp_selected(navigator.selected_at_level(static_cast<std::size_t>(parent)),
                         parent_items->size());
      const std::vector<double> tops =
          row_tops(*parent_items, parent_sel, parent, h);
      const double gx =
          w * drill_x(parent, active, locked) + kGhostDx * w;
      const double sy = frame.item_spine_y;
      const int n = static_cast<int>(parent_items->size());
      const int from = std::max(0, parent_sel - kGhostRange);
      const int to = std::min(n - 1, parent_sel + kGhostRange);
      for (int j = from; j <= to; ++j) {
        if (j == parent_sel) continue;
        const double t = tops[static_cast<std::size_t>(j)];
        ghost_placement ghost;
        ghost.level_index = parent;
        ghost.item_index = j;
        ghost.x = gx;
        ghost.y = sy + (t - sy) *
                          (t < sy ? kGhostAboveFactor : kGhostBelowFactor);
        frame.ghosts.push_back(ghost);
      }
    }
  }

  frame.detail_panel =
      detail_panel_position(active, locked, w, h);
  return frame;
}

}  // namespace maxmb
