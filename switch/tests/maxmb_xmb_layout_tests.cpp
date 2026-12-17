// Unit tests for the MaXMB XMB layout and navigation model
// (switch/src/maxmb/xmb_layout.cpp).
//
// Usage: maxmb_xmb_layout_tests
// Prints one "PASS  <label>" / "FAIL  <label>" line per check (mapped by
// switch/tools/run_tests.sh); details go to stderr and the exit code is
// non-zero when any check failed.

#include "maxmb/xmb_layout.hpp"

#include <cmath>
#include <cstddef>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

namespace {

int g_failures = 0;

void check(const std::string& label, bool ok, const std::string& detail = {}) {
  if (ok) {
    std::cout << "PASS  " << label << '\n';
  } else {
    ++g_failures;
    std::cout << "FAIL  " << label << '\n';
    if (!detail.empty()) std::cerr << "    " << label << ": " << detail << '\n';
  }
}

bool approx(double actual, double expected, double eps = 1e-6) {
  return std::fabs(actual - expected) <= eps;
}

using namespace maxmb;

xmb_item make_item(xmb_item_kind kind, std::string title,
                   std::vector<xmb_item> children = {}) {
  xmb_item item;
  item.kind = kind;
  item.title = std::move(title);
  item.children = std::move(children);
  return item;
}

std::vector<xmb_item> make_actions(int count, const std::string& prefix) {
  std::vector<xmb_item> items;
  items.reserve(static_cast<std::size_t>(count));
  for (int i = 0; i < count; ++i) {
    items.push_back(make_item(xmb_item_kind::action, prefix + std::to_string(i + 1)));
  }
  return items;
}

xmb_column make_column(std::string id, std::vector<xmb_item> items = {}) {
  xmb_column column;
  column.id = std::move(id);
  column.label = column.id;
  column.items = std::move(items);
  return column;
}

std::vector<xmb_column> fixture_columns() {
  std::vector<xmb_item> photo_items;
  photo_items.push_back(make_item(xmb_item_kind::action, "Media Servers"));
  std::vector<xmb_item> album;
  for (int i = 1; i <= 7; ++i) {
    album.push_back(make_item(xmb_item_kind::photo, "P" + std::to_string(i)));
  }
  photo_items.push_back(make_item(xmb_item_kind::drill, "Album Folder", std::move(album)));
  photo_items.push_back(make_item(xmb_item_kind::drill, "Empty Folder"));
  photo_items.push_back(make_item(xmb_item_kind::action, "Photo Gallery"));
  photo_items.push_back(make_item(xmb_item_kind::action, "Playlists"));

  std::vector<xmb_item> settings_root;
  std::vector<xmb_item> display_children;
  display_children.push_back(make_item(xmb_item_kind::action, "Resolution"));
  display_children.push_back(
      make_item(xmb_item_kind::drill, "Sub Menu", make_actions(13, "Sub ")));
  display_children.push_back(make_item(xmb_item_kind::action, "Sound Settings"));
  settings_root.push_back(
      make_item(xmb_item_kind::drill, "Display Settings", std::move(display_children)));
  settings_root.push_back(make_item(
      xmb_item_kind::drill, "Theme Settings",
      std::vector<xmb_item>{make_item(xmb_item_kind::action, "Theme A"),
                            make_item(xmb_item_kind::action, "Theme B")}));

  std::vector<xmb_column> columns;
  columns.push_back(make_column(
      "users",
      std::vector<xmb_item>{
          make_item(xmb_item_kind::action, "Turn Off System"),
          make_item(xmb_item_kind::drill, "Create New User",
                    std::vector<xmb_item>{
                        make_item(xmb_item_kind::action, "Profile A"),
                        make_item(xmb_item_kind::action, "Profile B")}),
          make_item(xmb_item_kind::action, "Extra")}));
  columns.push_back(make_column("music", make_actions(100, "Song ")));
  columns.push_back(make_column("photo", std::move(photo_items)));
  columns.push_back(make_column("settings", std::move(settings_root)));
  columns.push_back(make_column("sec:abc", make_actions(10, "S")));
  columns.push_back(make_column("empty"));
  return columns;
}

void select_index(xmb_navigator& nav, int target) {
  for (int guard = 0; guard < 1000 && nav.selected_at_level(nav.level_count() - 1) != target;
       ++guard) {
    const int current = nav.selected_at_level(nav.level_count() - 1);
    if (!nav.move_vertical(target > current ? 1 : -1)) break;
  }
}

// ------------------------------------------------------------------ metrics

void test_metrics() {
  check("spine fraction unlocked is 0.295", approx(spine_fraction(false), 0.295));
  check("spine fraction locked is 0.5", approx(spine_fraction(true), 0.5));

  check("drill_x active 0 returns the spine",
        approx(drill_x(0, 0, false), 0.295));
  check("drill_x active 0 locked returns the centred spine",
        approx(drill_x(2, 0, true), 0.5));
  check("drill_x active 1: root anchor is 303/1920",
        approx(drill_x(0, 1, false), 303.0 / 1920.0));
  check("drill_x active 1: active column is 625/1920",
        approx(drill_x(1, 1, false), 625.0 / 1920.0));
  check("drill_x active 2: root ancestor steps left by DRILL_STEP",
        approx(drill_x(0, 2, false), (303.0 - 322.0) / 1920.0));
  check("drill_x active 2: middle level is the anchor (303/1920)",
        approx(drill_x(1, 2, false), 303.0 / 1920.0));
  check("drill_x active 2: active level is 625/1920",
        approx(drill_x(2, 2, false), 625.0 / 1920.0));

  check("drill_offset at the root is 0", approx(drill_offset(0, false), 0.0));
  check("drill_offset active 1 unlocked is 625/1920 - 0.295",
        approx(drill_offset(1, false), 625.0 / 1920.0 - 0.295));
  check("drill_offset active 1 locked is 625/1920 - 0.5",
        approx(drill_offset(1, true), 625.0 / 1920.0 - 0.5));
  check("drill_offset active 2 equals active 1 (active spine is 625)",
        approx(drill_offset(2, false), drill_offset(1, false)));

  check("snap_to_pixel at dpr 1 rounds down fractions below half",
        approx(snap_to_pixel(566.4, 1.0), 566.0));
  check("snap_to_pixel at dpr 1 rounds 336.6667 up to 337",
        approx(snap_to_pixel(336.6666667, 1.0), 337.0));
  check("snap_to_pixel at dpr 2 snaps to halves",
        approx(snap_to_pixel(566.4, 2.0), 566.5));
  check("snap_to_pixel rounds halves toward +infinity like Math.round",
        approx(snap_to_pixel(-1.5, 1.0), -1.0));
  check("snap_to_pixel rounds -1.6 to -2",
        approx(snap_to_pixel(-1.6, 1.0), -2.0));
  check("snap_to_pixel treats a non-positive pixel ratio as 1",
        approx(snap_to_pixel(566.4, 0.0), 566.0));

  check("snap scroll includes music/photo/video/game/friends/sec",
        is_snap_scroll_column("music") && is_snap_scroll_column("photo") &&
            is_snap_scroll_column("video") && is_snap_scroll_column("game") &&
            is_snap_scroll_column("friends") && is_snap_scroll_column("sec:x"));
  check("snap scroll excludes users/settings/network/psn/tvvideo",
        !is_snap_scroll_column("users") && !is_snap_scroll_column("settings") &&
            !is_snap_scroll_column("network") && !is_snap_scroll_column("psn") &&
            !is_snap_scroll_column("tvvideo"));
}

// --------------------------------------------------------------- categories

void test_categories() {
  const auto slots = layout_categories(5, 2, false, 0, 1920.0, 1080.0);
  check("category row has one slot per column", slots.size() == 5);
  if (slots.size() == 5) {
    check("selected category sits on the spine at CAT_SEL_Y",
          approx(slots[2].x, 566.4) && approx(slots[2].y, 281.0));
    check("selected category is opaque, selected and labelled",
          approx(slots[2].opacity, 1.0) && slots[2].selected &&
              slots[2].label_visible);
    check("right neighbour is CAT_GAP_SEL away at CAT_Y",
          approx(slots[3].x, 776.4) && approx(slots[3].y, 290.0));
    check("left neighbour is CAT_GAP_SEL away at CAT_Y",
          approx(slots[1].x, 356.4) && approx(slots[1].y, 290.0));
    check("second right neighbour adds CAT_GAP",
          approx(slots[4].x, 566.4 + 210.0 + 199.0) &&
              approx(slots[4].y, 290.0));
    check("second left neighbour subtracts CAT_GAP_SEL + CAT_GAP",
          approx(slots[0].x, 566.4 - 210.0 - 199.0));
    check("unselected categories dim to 0.78 without labels",
          approx(slots[1].opacity, 0.78) && !slots[1].selected &&
              !slots[1].label_visible && approx(slots[4].opacity, 0.78));
  }

  const auto bright =
      layout_categories(3, 0, false, 0, 1920.0, 1080.0, true);
  check("bright background raises unselected categories to 0.95",
        bright.size() == 3 && approx(bright[1].opacity, 0.95) &&
            approx(bright[2].opacity, 0.95) && approx(bright[0].opacity, 1.0));

  const auto locked = layout_categories(2, 1, true, 0, 1920.0, 1080.0);
  check("locked spine centres the selected category at x 960",
        locked.size() == 2 && approx(locked[1].x, 960.0) &&
            approx(locked[1].y, 281.0) && approx(locked[0].x, 750.0) &&
            approx(locked[0].y, 290.0));

  const auto drilled = layout_categories(5, 2, false, 1, 1920.0, 1080.0);
  bool drilled_ok = drilled.size() == 5;
  for (const auto& slot : drilled) {
    drilled_ok = drilled_ok && approx(slot.x, 303.0) && approx(slot.y, 281.0) &&
                 !slot.label_visible;
    if (slot.index == 2) {
      drilled_ok = drilled_ok && slot.selected && approx(slot.opacity, 0.85);
    } else {
      drilled_ok = drilled_ok && !slot.selected && approx(slot.opacity, 0.0);
    }
  }
  check("drilled row keeps only the current category above the root anchor",
        drilled_ok);
  check("drilled at level 2 places categories at the root ancestor x (-19)",
        approx(layout_categories(3, 0, false, 2, 1920.0, 1080.0)[0].x, -19.0));

  const auto small = layout_categories(3, 0, false, 0, 1280.0, 720.0);
  check("category layout scales with the viewport",
        small.size() == 3 && approx(small[0].x, 377.6) &&
            approx(small[0].y, 281.0 * 2.0 / 3.0) &&
            approx(small[1].x, 377.6 + 140.0) &&
            approx(small[1].y, 290.0 * 2.0 / 3.0));
  check("category layout of zero columns is empty",
        layout_categories(0, 0, false, 0, 1920.0, 1080.0).empty());
  check("category layout clamps an out-of-range selection",
        approx(layout_categories(3, 10, false, 0, 1920.0, 1080.0)[2].x, 566.4) &&
            layout_categories(3, 10, false, 0, 1920.0, 1080.0)[2].selected);
}

// --------------------------------------------------------------------- rows

void test_row_tops() {
  const std::vector<xmb_item> five = make_actions(5, "A");

  const auto sel0 = row_tops(five, 0, 0, 1080.0);
  check("root sel 0: selected on the spine, rows below 680/760/840/920",
        sel0.size() == 5 && approx(sel0[0], 505.0) && approx(sel0[1], 680.0) &&
            approx(sel0[2], 760.0) && approx(sel0[3], 840.0) &&
            approx(sel0[4], 920.0));

  const auto sel2 = row_tops(five, 2, 0, 1080.0);
  check("root sel 2: rows below at 680/760",
        sel2.size() == 5 && approx(sel2[2], 505.0) && approx(sel2[3], 680.0) &&
            approx(sel2[4], 760.0));
  check("root sel 2: first row above jumps to ITEM_ABOVE_Y 120",
        approx(sel2[1], 120.0) && approx(sel2[0], 40.0));

  const auto sel4 = row_tops(five, 4, 0, 1080.0);
  check("root sel 4: rows above 120, 40, -40, -120",
        approx(sel4[4], 505.0) && approx(sel4[3], 120.0) &&
            approx(sel4[2], 40.0) && approx(sel4[1], -40.0) &&
            approx(sel4[0], -120.0));

  const std::vector<xmb_item> four = make_actions(4, "B");
  const auto drilled = row_tops(four, 1, 1, 1080.0);
  check("drilled sel 1: first row above mirrors the gap at 330",
        drilled.size() == 4 && approx(drilled[0], 330.0) &&
            approx(drilled[1], 505.0) && approx(drilled[2], 680.0) &&
            approx(drilled[3], 760.0));
  check("deeper drilled level (level 2) uses the same mirrored gap",
        approx(row_tops(four, 1, 2, 1080.0)[0], 330.0));

  const auto small = row_tops(five, 0, 0, 720.0);
  check("row tops scale with height (720p)",
        approx(small[0], 505.0 * 2.0 / 3.0) &&
            approx(small[1], 680.0 * 2.0 / 3.0) &&
            approx(small[2], 760.0 * 2.0 / 3.0));

  check("row pitch is 80 for non-game rows and 96 for games",
        approx(row_pitch(xmb_item_kind::action, 1080.0), 80.0) &&
            approx(row_pitch(xmb_item_kind::game, 1080.0), 96.0) &&
            approx(row_pitch(xmb_item_kind::photo, 1080.0), 80.0));
  check("row pitch scales with height (game 64 at 720p)",
        approx(row_pitch(xmb_item_kind::game, 720.0), 64.0) &&
            approx(row_pitch(xmb_item_kind::photo, 720.0), 160.0 / 3.0));

  const std::vector<xmb_item> mixed_below{
      make_item(xmb_item_kind::action, "A"),
      make_item(xmb_item_kind::game, "G"),
      make_item(xmb_item_kind::action, "C"),
  };
  const auto below = row_tops(mixed_below, 0, 0, 1080.0);
  check("game row below the selection is shifted by half the pitch difference",
        approx(below[0], 505.0) && approx(below[1], 688.0));
  check("next row after a game row uses the average of both pitches",
        approx(below[2], 776.0));

  const std::vector<xmb_item> mixed_above{
      make_item(xmb_item_kind::game, "G"),
      make_item(xmb_item_kind::action, "A"),
  };
  const auto above = row_tops(mixed_above, 1, 0, 1080.0);
  check("game row above the selection is shifted up by half the pitch difference",
        approx(above[0], 112.0) && approx(above[1], 505.0));

  const std::vector<xmb_item> drilled_game{
      make_item(xmb_item_kind::game, "G"),
      make_item(xmb_item_kind::action, "A"),
      make_item(xmb_item_kind::action, "B"),
  };
  const auto dg = row_tops(drilled_game, 1, 1, 1080.0);
  check("drilled game row above uses the mirrored gap (322)",
        approx(dg[0], 322.0) && approx(dg[1], 505.0) && approx(dg[2], 680.0));

  const std::vector<xmb_item> one{make_item(xmb_item_kind::action, "Only")};
  const auto single = row_tops(one, 0, 0, 1080.0);
  check("single row sits on the spine",
        single.size() == 1 && approx(single[0], 505.0));
  check("row tops of an empty list are empty",
        row_tops({}, 0, 0, 1080.0).empty());
}

// -------------------------------------------------------------- flat items

void test_flat_items() {
  const std::vector<xmb_item> three = make_actions(3, "R");

  const auto root = layout_flat_items(three, 1, 0, false, 0, 1920.0, 1080.0);
  check("flat layout has one placement per row", root.size() == 3);
  if (root.size() == 3) {
    check("selected flat row is snapped to the spine, opaque, z 5",
          approx(root[1].x, 566.0) && approx(root[1].y, 505.0) &&
              root[1].selected && approx(root[1].opacity, 1.0) && root[1].z == 5);
    check("row above is snapped to 120, dim 0.55, z 1",
          approx(root[0].x, 566.0) && approx(root[0].y, 120.0) &&
              !root[0].selected && approx(root[0].opacity, 0.55) &&
              root[0].z == 1);
    check("row below is snapped to 680, dim 0.55",
          approx(root[2].y, 680.0) && approx(root[2].opacity, 0.55));
  }

  const auto small = layout_flat_items(three, 1, 0, false, 0, 1280.0, 720.0);
  check("flat layout at 720p snaps x to 378 and y to 337/80/453",
        small.size() == 3 && approx(small[0].x, 378.0) &&
            approx(small[0].y, 80.0) && approx(small[1].x, 378.0) &&
            approx(small[1].y, 337.0) && approx(small[2].y, 453.0));

  const auto half = layout_flat_items(three, 0, 0, false, 0, 1920.0, 1080.0, 2.0);
  check("flat layout at dpr 2 snaps the spine to 566.5",
        approx(half[0].x, 566.5) && approx(half[0].y, 505.0));

  const auto locked = layout_flat_items(three, 0, 0, true, 0, 1920.0, 1080.0);
  check("locked flat layout sits on the centred spine 960",
        approx(locked[0].x, 960.0));

  const auto drilled = layout_flat_items(three, 0, 1, false, 1, 1920.0, 1080.0);
  check("drilled flat layout uses the active spine 625 and mirrored rows",
        drilled.size() == 3 && approx(drilled[0].x, 625.0) &&
            approx(drilled[0].y, 505.0) && approx(drilled[1].y, 680.0) &&
            approx(drilled[2].y, 760.0));

  const auto deeper = layout_flat_items(three, 2, 2, false, 2, 1920.0, 1080.0);
  check("level 2 flat layout keeps the active spine 625 and mirrored above rows",
        approx(deeper[0].x, 625.0) && approx(deeper[0].y, 250.0) &&
            approx(deeper[1].y, 330.0) && approx(deeper[2].y, 505.0));
  check("flat layout of an empty list is empty",
        layout_flat_items({}, 0, 0, false, 0, 1920.0, 1080.0).empty());
}

// --------------------------------------------------------------------- grid

void test_grid_cells() {
  std::vector<xmb_item> photos;
  for (int i = 1; i <= 12; ++i) {
    photos.push_back(make_item(xmb_item_kind::photo, "P" + std::to_string(i)));
  }

  const auto first = layout_grid_cells(photos, 0, false, 1920.0, 1080.0);
  check("grid layout has one cell per photo", first.size() == 12);
  if (first.size() == 12) {
    check("selected grid cell sits at (630, 505) with a 255x190 box",
          approx(first[0].x, 630.0) && approx(first[0].y, 505.0) &&
              first[0].selected && first[0].z == 5 && first[0].visible &&
              approx(first[0].box_w, 255.0) && approx(first[0].box_h, 190.0));
    check("grid columns are 243 px apart",
          approx(first[1].x, 873.0) && approx(first[2].x, 1116.0) &&
              approx(first[3].x, 1359.0) && approx(first[4].x, 1602.0));
    check("unselected grid cells have a 207x155 box, opacity not dimmed, z 1",
          !first[1].selected && first[1].z == 1 &&
              approx(first[1].box_w, 207.0) && approx(first[1].box_h, 155.0));
    check("second grid row is 255 px below the selected row",
          first[5].row == 1 && first[5].col == 0 && approx(first[5].x, 630.0) &&
              approx(first[5].y, 760.0));
    check("third grid row adds 160 px more (415 offset, y 920)",
          first[11].row == 2 && first[11].col == 1 &&
              approx(first[11].x, 873.0) && approx(first[11].y, 920.0));
  }

  const auto seven = layout_grid_cells(
      std::vector<xmb_item>(photos.begin(), photos.begin() + 7), 7 - 1, false,
      1920.0, 1080.0);
  check("selected cell at index 6 is in row 1 column 1",
        seven.size() == 7 && seven[6].row == 0 && seven[6].col == 1 &&
            seven[6].selected && approx(seven[6].x, 873.0) &&
            approx(seven[6].y, 505.0));
  check("row above the selected row is 255 px up (y 250)",
        approx(seven[0].row, -1.0) && approx(seven[0].x, 630.0) &&
            approx(seven[0].y, 250.0));
  check("cell 5 is in the selected row (relative row 0) at y 505",
        seven[5].row == 0 && approx(seven[5].x, 630.0) &&
            approx(seven[5].y, 505.0));

  const auto small = layout_grid_cells(photos, 0, false, 1280.0, 720.0);
  check("grid scales with the viewport at 720p",
        small.size() == 12 && approx(small[0].x, 420.0) &&
            approx(small[0].y, 505.0 * 2.0 / 3.0) &&
            approx(small[0].box_w, 170.0) &&
            approx(small[0].box_h, 190.0 * 2.0 / 3.0));
  check("unselected grid box scales to 138x103.333 at 720p",
        approx(small[1].box_w, 138.0) &&
            approx(small[1].box_h, 155.0 * 2.0 / 3.0));

  check("grid row offsets: 0, ±255, ±415, ±735 (px at 1080)",
        approx(grid_row_dy(0, 1080.0), 0.0) &&
            approx(grid_row_dy(1, 1080.0), 255.0) &&
            approx(grid_row_dy(-1, 1080.0), -255.0) &&
            approx(grid_row_dy(2, 1080.0), 415.0) &&
            approx(grid_row_dy(-2, 1080.0), -415.0) &&
            approx(grid_row_dy(4, 1080.0), 735.0));
  check("grid row offsets scale at 720p",
        approx(grid_row_dy(1, 720.0), 170.0) &&
            approx(grid_row_dy(2, 720.0), 415.0 * 2.0 / 3.0));

  std::vector<xmb_item> many;
  for (int i = 1; i <= 60; ++i) {
    many.push_back(make_item(xmb_item_kind::photo, "M" + std::to_string(i)));
  }
  const auto mid = layout_grid_cells(many, 25, false, 1920.0, 1080.0);
  check("grid rows up to 4 away stay visible",
        mid.size() == 60 && mid[20].row == -1 && mid[20].visible &&
            mid[25].row == 0 && mid[25].selected && mid[45].row == 4 &&
            mid[45].visible && mid[50].row == 5 && !mid[50].visible);
  check("grid row -4 sits at y 505 - 735 = -230",
        mid[5].row == -4 && approx(mid[5].y, -230.0) && mid[5].visible);
  check("grid row -5 is hidden and sits at y 505 - 895 = -390",
        mid[0].row == -5 && approx(mid[0].y, -390.0) && !mid[0].visible);
  check("grid row +5 is hidden and sits at y 505 + 895 = 1400",
        mid[50].row == 5 && approx(mid[50].y, 1400.0) && !mid[50].visible);
  check("grid layout of an empty folder is empty",
        layout_grid_cells({}, 0, false, 1920.0, 1080.0).empty());

  const auto locked = layout_grid_cells(photos, 0, true, 1920.0, 1080.0);
  check("a grid always uses the drilled active spine 625 even if locked",
        !locked.empty() && approx(locked[0].x, 630.0));
}

// ---------------------------------------------------- window range and fit

void test_window_and_fit() {
  auto same_range = [](window_range r, int first, int last) {
    return r.first == first && r.last == last;
  };
  check("flat window near 50 without snap scroll covers 41..64",
        same_range(window_range_for(100, 50, false, false), 41, 64));
  check("flat window near 50 with snap scroll covers 36..64",
        same_range(window_range_for(100, 50, false, true), 36, 64));
  check("flat window at the top clamps to 0..14",
        same_range(window_range_for(100, 0, false, false), 0, 14) &&
            same_range(window_range_for(100, 0, false, true), 0, 14));
  check("flat window at the bottom clamps to the last row",
        same_range(window_range_for(100, 99, false, false), 90, 99) &&
            same_range(window_range_for(100, 99, false, true), 85, 99));
  check("flat window of a short list covers every row",
        same_range(window_range_for(5, 2, false, false), 0, 4));
  check("grid window for row 0 covers cell rows 0..5",
        same_range(window_range_for(100, 0, true, true), 0, 29));
  check("grid window for row 10 covers rows 5..16 (25..79)",
        same_range(window_range_for(100, 53, true, false), 25, 79));
  check("grid window at the last row clamps to n-1",
        same_range(window_range_for(100, 99, true, true), 70, 99));
  check("grid window of a short folder covers all cells",
        same_range(window_range_for(12, 11, true, false), 0, 11) &&
            same_range(window_range_for(7, 0, true, true), 0, 6));
  check("empty list window is empty",
        same_range(window_range_for(0, 0, false, true), 0, -1) &&
            window_range_for(0, 0, true, true).empty());
  const window_range keep = window_keep_range({41, 64});
  check("keep range adds 4 rows of slack on both sides",
        keep.first == 37 && keep.last == 68);

  auto fit = fit_grid_art(320.0, 180.0, true, 1920.0, 1080.0);
  check("selected landscape art fits the 255x190 box by width",
        approx(fit.box_w, 255.0) && approx(fit.box_h, 190.0) &&
            approx(fit.art_w, 255.0) && approx(fit.art_h, 143.4375));
  check("highlight frame adds 2x 7.02 px pad",
        approx(fit.pad, 7.02) && approx(fit.frame_w, 269.04) &&
            approx(fit.frame_h, 157.4775));
  check("selected landscape label sits under the frame",
        approx(fit.label_left, -7.02) &&
            approx(fit.label_top, 95.0 + 71.71875 + 7.02 + 4.32));

  fit = fit_grid_art(100.0, 200.0, true, 1920.0, 1080.0);
  check("selected portrait art fits the box by height (95x190)",
        approx(fit.art_w, 95.0) && approx(fit.art_h, 190.0) &&
            approx(fit.frame_w, 109.04) && approx(fit.frame_h, 204.04));
  check("portrait label is placed relative to the cell",
        approx(fit.label_left, 73.0 - 0.02) &&
            approx(fit.label_top, 95.0 + 95.0 + 7.02 + 4.32));

  fit = fit_grid_art(320.0, 180.0, false, 1920.0, 1080.0);
  check("unselected landscape art fills the 207x155 box by width",
        approx(fit.box_w, 207.0) && approx(fit.box_h, 155.0) &&
            approx(fit.art_w, 207.0) && approx(fit.art_h, 116.4375));
  check("unselected highlight frame and label",
        approx(fit.frame_w, 221.04) && approx(fit.frame_h, 130.4775) &&
            approx(fit.label_left, -7.02) &&
            approx(fit.label_top, 77.5 + 58.21875 + 7.02 + 4.32));

  fit = fit_grid_art(320.0, 180.0, true, 1280.0, 720.0);
  check("720p selected landscape fit",
        approx(fit.box_w, 170.0) && approx(fit.box_h, 190.0 * 2.0 / 3.0) &&
            approx(fit.art_w, 170.0) && approx(fit.art_h, 95.625));
  check("720p pad is 4.68 and frame 179.36 x 104.985",
        approx(fit.pad, 4.68) && approx(fit.frame_w, 179.36) &&
            approx(fit.frame_h, 104.985));
  check("720p selected landscape label",
        approx(fit.label_left, -4.68) &&
            approx(fit.label_top, 190.0 / 3.0 + 47.8125 + 4.68 + 2.88));

  fit = fit_grid_art(100.0, 100.0, false, 1920.0, 1080.0);
  check("square art fits the box by height",
        approx(fit.art_w, 155.0) && approx(fit.art_h, 155.0) &&
            approx(fit.frame_w, 169.04) && approx(fit.frame_h, 169.04) &&
            approx(fit.label_left, 18.98) &&
            approx(fit.label_top, 77.5 + 77.5 + 7.02 + 4.32));

  fit = fit_grid_art(0.0, 0.0, false, 1920.0, 1080.0);
  check("art with no known picture size still gets the box; rest is zero",
        approx(fit.box_w, 207.0) && approx(fit.box_h, 155.0) &&
            approx(fit.pad, 7.02) && fit.art_w == 0.0 && fit.art_h == 0.0 &&
            fit.frame_w == 0.0 && fit.frame_h == 0.0 &&
            fit.label_left == 0.0 && fit.label_top == 0.0);
}

// ---------------------------------------------------------- detail panel

void test_detail_panel() {
  auto at = [](int level, bool locked, double w, double h) {
    return detail_panel_position(level, locked, w, h);
  };
  xmb_point p = at(0, false, 1920.0, 1080.0);
  check("root description panel sits 150 px right of the spine at y 417",
        approx(p.x, 716.4) && approx(p.y, 417.0));
  p = at(0, true, 1920.0, 1080.0);
  check("locked description panel follows the centred spine (x 1110)",
        approx(p.x, 1110.0) && approx(p.y, 417.0));
  p = at(1, false, 1920.0, 1080.0);
  check("drilled description panel sits beside the active spine 625",
        approx(p.x, 775.0) && approx(p.y, 417.0));
  p = at(2, false, 1920.0, 1080.0);
  check("deeper description panel stays beside 625",
        approx(p.x, 775.0) && approx(p.y, 417.0));
  p = at(0, false, 1280.0, 720.0);
  check("720p root description panel x/y scale",
        approx(p.x, 477.6) && approx(p.y, 278.0));
  p = at(1, false, 1280.0, 720.0);
  check("720p drilled description panel x/y scale",
        approx(p.x, 625.0 / 1920.0 * 1280.0 + 100.0) && approx(p.y, 278.0));
}

// -------------------------------------------------------------- navigation

void test_navigator_basics() {
  xmb_navigator nav(fixture_columns());
  check("navigator starts on the first category, root level",
        nav.selected_category() == 0 && nav.level_count() == 1 &&
            nav.current_column() != nullptr && nav.current_column()->id == "users");
  check("navigator starts on the first row",
        nav.selected_at_level(0) == 0 && nav.selected_item() != nullptr &&
            nav.selected_item()->title == "Turn Off System");

  check("horizontal move left at the first category does nothing",
        !nav.move_horizontal(-1) && nav.selected_category() == 0);
  check("horizontal move right switches to the music category",
        nav.move_horizontal(1) && nav.selected_category() == 1 &&
            nav.current_column()->id == "music");
  check("music column requests snap scrolling", nav.snap_scroll());
  check("goto_category rejects out-of-range or current columns",
        !nav.goto_category(-1) && !nav.goto_category(99) &&
            !nav.goto_category(1));

  xmb_navigator mem(fixture_columns());
  check("vertical move down selects row 1", mem.move_vertical(1) &&
        mem.selected_at_level(0) == 1 && mem.selected_item()->title == "Create New User");
  check("vertical move up returns to row 0",
        mem.move_vertical(-1) && mem.selected_at_level(0) == 0);
  check("vertical move up at the first row does nothing",
        !mem.move_vertical(-1) && mem.selected_at_level(0) == 0);
  check("vertical move with an invalid direction is rejected",
        !mem.move_vertical(0) && !mem.move_vertical(2));

  // Remember the row of the column we leave and restore it on return.
  mem.move_vertical(1);  // users row 1
  mem.goto_category(1);  // music, row 0
  select_index(mem, 29);
  check("music selection moved to row 29", mem.selected_at_level(0) == 29);
  mem.goto_category(2);  // photo, row 0
  check("photo column starts at row 0", mem.selected_at_level(0) == 0);
  mem.goto_category(1);
  check("returning to music restores row 29", mem.selected_at_level(0) == 29);
  mem.goto_category(0);
  check("returning to users restores row 1", mem.selected_at_level(0) == 1);
  mem.goto_category(5);  // empty column
  check("empty column has no selected item",
        mem.selected_category() == 5 && mem.level_count() == 1 &&
            mem.current_items() != nullptr && mem.current_items()->empty() &&
            mem.selected_item() == nullptr);
  check("vertical moves do nothing in an empty column", !mem.move_vertical(1));
  mem.goto_category(0);
  check("users row is still remembered after visiting an empty column",
        mem.selected_at_level(0) == 1);

  xmb_navigator locked(fixture_columns(), true);
  check("locked navigator blocks horizontal category changes with side keys",
        !locked.move_horizontal(1) && !locked.move_horizontal(-1) &&
            locked.selected_category() == 0);
  locked.set_locked(false);
  check("set_locked(false) allows side movement again",
        locked.move_horizontal(1) && locked.selected_category() == 1);
  locked.set_locked(true);
  check("set_locked(true) blocks side movement again",
        !locked.move_horizontal(1) && locked.selected_category() == 1);
}

void test_navigator_repeat_acceleration() {
  xmb_navigator nav(fixture_columns());
  nav.goto_category(1);  // music, 100 rows
  check("fresh down press moves one row",
        nav.move_vertical(1, 0) && nav.selected_at_level(0) == 1);
  check("45 repeats still move one row (threshold is 45)",
        nav.move_vertical(1, 44) && nav.selected_at_level(0) == 2);
  check("45 repeats move two rows",
        nav.move_vertical(1, 45) && nav.selected_at_level(0) == 4);
  check("90 repeats move four rows",
        nav.move_vertical(1, 90) && nav.selected_at_level(0) == 8);
  check("150 repeats move ten rows (a tenth of 100 rows)",
        nav.move_vertical(1, 150) && nav.selected_at_level(0) == 18);
  check("very long holds are capped at a tenth of the rows",
        nav.move_vertical(1, 10000) && nav.selected_at_level(0) == 28);
  check("large repeats keep moving ten rows (28 -> 38)",
        nav.move_vertical(1, 150) && nav.selected_at_level(0) == 38);
  select_index(nav, 95);
  check("repeat steps clamp at the last row",
        nav.move_vertical(1, 150) && nav.selected_at_level(0) == 99);

  xmb_navigator short_list(fixture_columns());
  short_list.goto_category(4);  // sec:abc, 10 rows -> cap 1
  check("short list cap keeps held steps at one row",
        short_list.move_vertical(1, 10000) &&
            short_list.selected_at_level(0) == 1);

  // Grid repeat acceleration: 100 photos = 20 rows -> cap 2, 90 repeats -> 2
  // rows at once, keeping the column.
  std::vector<xmb_item> photos;
  for (int i = 0; i < 100; ++i) {
    photos.push_back(make_item(xmb_item_kind::photo, "G" + std::to_string(i)));
  }
  xmb_navigator grid_nav(std::vector<xmb_column>{
      make_column("photo", std::vector<xmb_item>{make_item(
                               xmb_item_kind::drill, "Folder", std::move(photos))})});
  grid_nav.drill_selected();
  grid_nav.move_horizontal(1);
  grid_nav.move_horizontal(1);
  check("grid cursor starts at column 2", grid_nav.selected_at_level(1) == 2);
  check("grid held 90 repeats jumps two rows in the same column (2 -> 12)",
        grid_nav.move_vertical(1, 90) &&
            grid_nav.selected_at_level(1) == 12);
  check("grid held 150 repeats stays capped at two rows (12 -> 22)",
        grid_nav.move_vertical(1, 150) &&
            grid_nav.selected_at_level(1) == 22);
}

void test_navigator_drill_and_back() {
  xmb_navigator nav(fixture_columns());

  check("drilling an action row is rejected", !nav.drill_selected() &&
        nav.level_count() == 1);

  nav.move_vertical(1);  // Create New User (drill)
  check("drilling a drill row pushes a level with selection 0",
        nav.drill_selected() && nav.level_count() == 2 &&
            nav.selected_at_level(1) == 0 && nav.selected_item() != nullptr &&
            nav.selected_item()->title == "Profile A");
  check("root selection stays on the drilled row",
        nav.selected_at_level(0) == 1 &&
            nav.selected_item_at_level(0) != nullptr &&
            nav.selected_item_at_level(0)->title == "Create New User");
  check("children of the drill row are the active items",
        nav.items_at_level(1) != nullptr && nav.items_at_level(1)->size() == 2 &&
            !nav.is_grid_at_level(0) && !nav.is_grid_at_level(1));
  check("side keys do nothing inside a submenu",
        !nav.move_horizontal(1) && !nav.move_horizontal(-1) &&
            nav.selected_category() == 0);

  check("back returns to the parent and keeps its row",
        nav.back() && nav.level_count() == 1 && nav.selected_at_level(0) == 1 &&
            nav.selected_item()->title == "Create New User");
  check("back at the root does nothing", !nav.back() && nav.level_count() == 1);

  // Picture grid folder.
  nav.goto_category(2);  // photo
  nav.move_vertical(1);  // Album Folder
  check("drilling a folder of photos opens a grid at level 1",
        nav.drill_selected() && nav.level_count() == 2 && nav.current_is_grid() &&
            !nav.is_grid_at_level(0) && nav.current_items()->size() == 7 &&
            nav.selected_at_level(1) == 0 &&
            nav.selected_item()->title == "P1");
  check("grid left at the first column does nothing",
        !nav.move_horizontal(-1) && nav.selected_at_level(1) == 0);
  check("grid down from row 0 moves to row 1 in the same column",
        nav.move_vertical(1) && nav.selected_at_level(1) == 5);
  check("grid down on the last row does nothing",
        !nav.move_vertical(1) && nav.selected_at_level(1) == 5);
  check("grid up returns to row 0", nav.move_vertical(-1) &&
        nav.selected_at_level(1) == 0);
  check("grid up on the first row does nothing",
        !nav.move_vertical(-1) && nav.selected_at_level(1) == 0);
  check("grid right moves one cell", nav.move_horizontal(1) &&
        nav.move_horizontal(1) && nav.move_horizontal(1) &&
        nav.move_horizontal(1) && nav.selected_at_level(1) == 4);
  check("grid right at the last column does nothing",
        !nav.move_horizontal(1) && nav.selected_at_level(1) == 4);
  check("grid down from a partial row jumps to the last item",
        nav.move_vertical(1) && nav.selected_at_level(1) == 6);
  check("grid right at the last item does nothing",
        !nav.move_horizontal(1) && nav.selected_at_level(1) == 6);
  check("grid left from the partial row moves to cell 5",
        nav.move_horizontal(-1) && nav.selected_at_level(1) == 5);
  check("grid left at the first column of row 1 does nothing",
        !nav.move_horizontal(-1) && nav.selected_at_level(1) == 5);
  check("grid up from row 1 column 0 returns to cell 0",
        nav.move_vertical(-1) && nav.selected_at_level(1) == 0);

  check("grid held repeats are capped by one row in a 2-row folder",
        nav.move_vertical(1, 150) && nav.selected_at_level(1) == 5);

  check("back from a grid returns to the folder row",
        nav.back() && nav.level_count() == 1 && !nav.current_is_grid() &&
            nav.selected_at_level(0) == 1 &&
            nav.selected_item()->title == "Album Folder");

  // Empty drill folder.
  nav.move_vertical(1);  // Empty Folder
  check("empty drill folder has selection 0 and no items",
        nav.drill_selected() && nav.level_count() == 2 &&
            !nav.current_is_grid() && nav.current_items() != nullptr &&
            nav.current_items()->empty() && nav.selected_item() == nullptr);
  check("empty drilled level ignores vertical and horizontal movement",
        !nav.move_vertical(1) && !nav.move_horizontal(1) &&
            nav.level_count() == 2);
  check("back from an empty folder works", nav.back() && nav.level_count() == 1);

  // Action rows don't drill.
  nav.move_vertical(-1);  // Empty Folder is row 2: up to row 1 ...
  nav.move_vertical(-1);  // ... and row 0 Media Servers
  check("drilling an action row in a media column is rejected",
        !nav.drill_selected() && nav.level_count() == 1 &&
            nav.selected_item()->title == "Media Servers");

  // Settings blur and two-level drill.
  nav.goto_category(3);  // settings
  check("the settings root does not blur until a menu is opened",
        !nav.current_blurs_background() && !nav.blur_background_at_level(0));
  check("drilling a settings row sets the blur flag",
        nav.drill_selected() && nav.level_count() == 2 &&
            nav.current_blurs_background() && nav.blur_background_at_level(1) &&
            !nav.blur_background_at_level(0) && !nav.current_is_grid());
  nav.move_vertical(1);  // Sub Menu
  check("drilling deeper inherits the blur and keeps level 1 selection",
        nav.drill_selected() && nav.level_count() == 3 &&
            nav.selected_at_level(2) == 0 && nav.selected_item() != nullptr &&
            nav.selected_item()->title == "Sub 1" &&
            nav.selected_at_level(1) == 1 &&
            nav.blur_background_at_level(2) && nav.blur_background_at_level(1));
  check("items_at_level resolves each level's own list",
        nav.items_at_level(0) != nullptr && nav.items_at_level(0)->size() == 2 &&
            nav.items_at_level(1) != nullptr && nav.items_at_level(1)->size() == 3 &&
            nav.items_at_level(2) != nullptr && nav.items_at_level(2)->size() == 13);
  check("back from level 2 returns to the selected Sub Menu row",
        nav.back() && nav.level_count() == 2 && nav.selected_at_level(1) == 1 &&
            nav.selected_item()->title == "Sub Menu");
  check("back from level 1 returns to Display Settings",
        nav.back() && nav.level_count() == 1 && nav.selected_at_level(0) == 0 &&
            nav.selected_item()->title == "Display Settings" &&
            !nav.current_blurs_background());
  check("out-of-range level queries are safe",
        nav.items_at_level(5) == nullptr && nav.selected_at_level(5) == -1 &&
            nav.selected_item_at_level(5) == nullptr &&
            !nav.is_grid_at_level(5) && !nav.blur_background_at_level(5));

  // Photo drill does not blur.
  nav.goto_category(2);
  nav.move_vertical(1);
  nav.drill_selected();
  check("photo folders do not set the blur flag", !nav.current_blurs_background());

  // Reset clears memory and depth.
  nav.reset(fixture_columns());
  check("reset returns to users root row 0",
        nav.selected_category() == 0 && nav.level_count() == 1 &&
            nav.selected_at_level(0) == 0 &&
            nav.selected_item()->title == "Turn Off System");
}

void test_navigator_empty_and_window() {
  xmb_navigator empty;
  check("navigator without columns has no levels or selection",
        empty.level_count() == 0 && empty.current_column() == nullptr &&
            empty.current_items() == nullptr && empty.selected_item() == nullptr &&
            !empty.move_horizontal(1) && !empty.move_vertical(1) &&
            !empty.drill_selected() && !empty.back() &&
            !empty.goto_category(0) && !empty.snap_scroll() &&
            empty.current_window().empty());

  xmb_navigator nav(fixture_columns());
  nav.goto_category(1);  // music (snap scroll), 100 rows
  select_index(nav, 50);
  check("current_window of a 100-row snap list at row 50 is 36..64",
        nav.current_window().first == 36 && nav.current_window().last == 64);

  xmb_navigator users(fixture_columns());
  check("users column does not snap scroll and its short window is 0..2",
        !users.snap_scroll() && users.current_window().first == 0 &&
            users.current_window().last == 2);

  xmb_navigator grid_nav(fixture_columns());
  grid_nav.goto_category(2);
  grid_nav.move_vertical(1);
  grid_nav.drill_selected();
  const window_range grid_window = grid_nav.current_window();
  check("a 7-photo grid window is 0..6",
        grid_window.first == 0 && grid_window.last == 6);
}

// ------------------------------------------------------------- frame layout

void test_frame_root() {
  xmb_navigator nav(fixture_columns());
  layout_options options;
  xmb_frame_layout frame = build_frame_layout(nav, options);
  check("root frame: not drilled, not grid, spine 566.4, spine y 505",
        !frame.drilled && !frame.grid && approx(frame.spine_x, 566.4) &&
            approx(frame.item_spine_y, 505.0));
  check("root frame has a category slot per column",
        frame.categories.size() == 6 && approx(frame.categories[0].x, 566.4) &&
            approx(frame.categories[0].y, 281.0) &&
            frame.categories[0].selected && frame.categories[0].label_visible);
  check("root frame category neighbours at +210 and +210+4*199",
        approx(frame.categories[1].x, 776.4) &&
            approx(frame.categories[1].opacity, 0.78) &&
            approx(frame.categories[5].x, 566.4 + 210.0 + 4 * 199.0) &&
            approx(frame.categories[5].y, 290.0));
  check("root frame items are snapped, selected row opaque, others dim",
        frame.items.size() == 3 && frame.items[0].index == 0 &&
            approx(frame.items[0].x, 566.0) && approx(frame.items[0].y, 505.0) &&
            frame.items[0].selected && approx(frame.items[0].opacity, 1.0) &&
            frame.items[0].z == 5 && approx(frame.items[1].y, 680.0) &&
            approx(frame.items[1].opacity, 0.55) && frame.items[1].z == 1 &&
            approx(frame.items[2].y, 760.0));
  check("root frame has no anchors, ghosts or grid cells",
        frame.anchors.empty() && frame.ghosts.empty() &&
            frame.grid_cells.empty());
  check("root frame description panel is at (716.4, 417)",
        approx(frame.detail_panel.x, 716.4) &&
            approx(frame.detail_panel.y, 417.0));

  nav.move_vertical(1);
  frame = build_frame_layout(nav, options);
  check("moving down places row 0 above (120) and row 2 below (680)",
        frame.items.size() == 3 && approx(frame.items[0].y, 120.0) &&
            frame.items[0].index == 0 && approx(frame.items[1].y, 505.0) &&
            frame.items[1].selected && approx(frame.items[2].y, 680.0));

  options.bright_background = true;
  frame = build_frame_layout(nav, options);
  check("bright background option raises unselected category opacity",
        approx(frame.categories[1].opacity, 0.95));

  options = {};
  options.width = 1280.0;
  options.height = 720.0;
  xmb_navigator fresh(fixture_columns());
  frame = build_frame_layout(fresh, options);
  check("720p frame scales the spine and snaps item positions",
        approx(frame.spine_x, 377.6) && approx(frame.items[0].x, 378.0) &&
            approx(frame.items[0].y, 337.0) &&
            approx(frame.categories[0].x, 377.6) &&
            approx(frame.categories[0].y, 281.0 * 2.0 / 3.0));
  check("720p frame snaps the item spine y",
        approx(frame.item_spine_y, 505.0 * 2.0 / 3.0) &&
            approx(frame.detail_panel.x, 477.6) &&
            approx(frame.detail_panel.y, 278.0));

  options = {};
  options.pixel_ratio = 2.0;
  frame = build_frame_layout(fresh, options);
  check("dpr 2 option snaps active item x to 566.5",
        approx(frame.spine_x, 566.4) && approx(frame.items[0].x, 566.5));

  xmb_navigator locked(
      std::vector<xmb_column>{make_column(
          "users",
          std::vector<xmb_item>{make_item(xmb_item_kind::action, "Log In"),
                                make_item(xmb_item_kind::action, "Turn Off System")})},
      true);
  options = {};
  frame = build_frame_layout(locked, options);
  check("locked frame centres the category, items and panel on x 960",
        approx(frame.categories[0].x, 960.0) &&
            approx(frame.spine_x, 960.0) && approx(frame.items[0].x, 960.0) &&
            approx(frame.detail_panel.x, 1110.0));
}

void test_frame_drilled() {
  layout_options options;  // 1920x1080, dpr 1

  // Photo grid (active level 1).
  xmb_navigator photo(fixture_columns());
  photo.goto_category(2);
  photo.move_vertical(1);
  photo.drill_selected();
  xmb_frame_layout frame = build_frame_layout(photo, options);
  check("drilled grid frame: drilled, grid, spine 625",
        frame.drilled && frame.grid && approx(frame.spine_x, 625.0) &&
            approx(frame.item_spine_y, 505.0));
  bool cats_ok = frame.categories.size() == 6;
  for (const auto& slot : frame.categories) {
    cats_ok = cats_ok && approx(slot.x, 303.0) && approx(slot.y, 281.0) &&
              !slot.label_visible;
    if (slot.index == 2) {
      cats_ok = cats_ok && slot.selected && approx(slot.opacity, 0.85);
    } else {
      cats_ok = cats_ok && !slot.selected && approx(slot.opacity, 0.0);
    }
  }
  check("drilled grid frame keeps the current category above the root anchor",
        cats_ok);
  check("drilled grid frame has one root anchor at (303, 505), opacity 0.8",
        frame.anchors.size() == 1 && frame.anchors[0].level_index == 0 &&
            frame.anchors[0].item_index == 1 && approx(frame.anchors[0].x, 303.0) &&
            approx(frame.anchors[0].y, 505.0) &&
            approx(frame.anchors[0].opacity, 0.8) && frame.anchors[0].z == 1);
  check("drilled grid frame has ghosts for the parent's other 4 rows",
        frame.ghosts.size() == 4);
  if (frame.ghosts.size() == 4) {
    check("ghost 0: row 0 pulled toward the spine, x 455, y 139.25",
          frame.ghosts[0].item_index == 0 && approx(frame.ghosts[0].x, 455.0) &&
              approx(frame.ghosts[0].y, 139.25) &&
              approx(frame.ghosts[0].opacity, 0.22) &&
              approx(frame.ghosts[0].scale, 0.75) && frame.ghosts[0].z == 1);
    check("ghosts 1..3: rows 2..4 below, x 455",
          frame.ghosts[1].item_index == 2 &&
              approx(frame.ghosts[1].y, 660.75) &&
              frame.ghosts[2].item_index == 3 &&
              approx(frame.ghosts[2].y, 731.95) &&
              frame.ghosts[3].item_index == 4 &&
              approx(frame.ghosts[3].y, 803.15) &&
              approx(frame.ghosts[3].x, 455.0));
  }
  check("drilled grid frame has no flat items and uses grid cells",
        frame.items.empty() && frame.grid_cells.size() == 7);
  if (frame.grid_cells.size() == 7) {
    check("grid frame cell 0 selected at (630, 505), 255x190, z 5",
          frame.grid_cells[0].index == 0 &&
              approx(frame.grid_cells[0].x, 630.0) &&
              approx(frame.grid_cells[0].y, 505.0) &&
              frame.grid_cells[0].selected && frame.grid_cells[0].z == 5 &&
              frame.grid_cells[0].visible &&
              approx(frame.grid_cells[0].box_w, 255.0) &&
              approx(frame.grid_cells[0].box_h, 190.0));
    check("grid frame cell 6 at row 1 column 1 (873, 760), 207x155",
          frame.grid_cells[6].row == 1 && frame.grid_cells[6].col == 1 &&
              approx(frame.grid_cells[6].x, 873.0) &&
              approx(frame.grid_cells[6].y, 760.0) &&
              !frame.grid_cells[6].selected &&
              approx(frame.grid_cells[6].box_w, 207.0) &&
              approx(frame.grid_cells[6].box_h, 155.0));
  }
  check("drilled grid frame description panel is at (775, 417)",
        approx(frame.detail_panel.x, 775.0) &&
            approx(frame.detail_panel.y, 417.0));

  // Settings level 1: flat drilled rows and blur flag.
  xmb_navigator settings(fixture_columns());
  settings.goto_category(3);
  settings.drill_selected();
  frame = build_frame_layout(settings, options);
  check("settings level 1 frame: drilled flat, spine 625, cat at 303",
        frame.drilled && !frame.grid && approx(frame.spine_x, 625.0) &&
            approx(frame.categories[0].x, 303.0) &&
            frame.categories[3].selected &&
            approx(frame.categories[3].opacity, 0.85));
  check("settings level 1 anchor on Display Settings (item 0)",
        frame.anchors.size() == 1 && frame.anchors[0].level_index == 0 &&
            frame.anchors[0].item_index == 0 &&
            approx(frame.anchors[0].x, 303.0));
  check("settings level 1 ghosts: the 1 other root row at x 455",
        frame.ghosts.size() == 1 && frame.ghosts[0].item_index == 1 &&
            approx(frame.ghosts[0].x, 455.0) &&
            approx(frame.ghosts[0].y, 660.75));
  check("settings level 1 flat rows: snapped x 625, y 505/680/760",
        frame.items.size() == 3 && frame.grid_cells.empty() &&
            approx(frame.items[0].x, 625.0) &&
            approx(frame.items[0].y, 505.0) && frame.items[0].selected &&
            approx(frame.items[1].y, 680.0) && approx(frame.items[2].y, 760.0));

  // Settings level 2: two anchors, ghosts only from the parent, range ±10.
  settings.move_vertical(1);  // Sub Menu
  settings.drill_selected();
  frame = build_frame_layout(settings, options);
  check("level 2 frame: drilled flat, spine 625, category at root ancestor -19",
        frame.drilled && !frame.grid && approx(frame.spine_x, 625.0) &&
            frame.categories.size() == 6 &&
            approx(frame.categories[0].x, -19.0) &&
            frame.categories[3].selected &&
            approx(frame.categories[3].opacity, 0.85) &&
            approx(frame.categories[2].opacity, 0.0));
  check("level 2 frame has two anchors: root at -19 (0.5) and parent at 303 (0.8)",
        frame.anchors.size() == 2 && frame.anchors[0].level_index == 0 &&
            frame.anchors[0].item_index == 0 &&
            approx(frame.anchors[0].x, -19.0) &&
            approx(frame.anchors[0].opacity, 0.5) &&
            frame.anchors[1].level_index == 1 &&
            frame.anchors[1].item_index == 1 &&
            approx(frame.anchors[1].x, 303.0) &&
            approx(frame.anchors[1].opacity, 0.8));
  check("level 2 ghosts come only from the parent level (rows 0 and 2 of 3)",
        frame.ghosts.size() == 2 && frame.ghosts[0].level_index == 1 &&
            frame.ghosts[0].item_index == 0 && frame.ghosts[1].level_index == 1 &&
            frame.ghosts[1].item_index == 2);
  check("parent ghost row 0 uses the mirrored 330 line pulled to 338.75",
        approx(frame.ghosts[0].x, 303.0 + 152.0) &&
            approx(frame.ghosts[0].y, 338.75) &&
            approx(frame.ghosts[1].y, 660.75));
  check("level 2 flat rows use snapped x 625 and 13 rows y 505..1560",
        frame.items.size() == 13 && approx(frame.items[0].x, 625.0) &&
            approx(frame.items[0].y, 505.0) && frame.items[0].selected &&
            approx(frame.items[1].y, 680.0) && approx(frame.items[2].y, 760.0) &&
            approx(frame.items[12].y, 680.0 + 11.0 * 80.0));
  check("level 2 description panel is at (775, 417)",
        approx(frame.detail_panel.x, 775.0) &&
            approx(frame.detail_panel.y, 417.0));

  // Ghost range: a parent level with 13 rows only ghost-rows within ±10 of
  // its selection (row 0 and rows 2..11, never row 12).
  std::vector<xmb_item> wide_parent;
  for (int i = 0; i < 13; ++i) {
    if (i == 1) {
      wide_parent.push_back(make_item(
          xmb_item_kind::drill, "Sub Menu",
          std::vector<xmb_item>{make_item(xmb_item_kind::action, "Deep")}));
    } else {
      wide_parent.push_back(
          make_item(xmb_item_kind::action, "Row " + std::to_string(i)));
    }
  }
  xmb_navigator wide(std::vector<xmb_column>{make_column(
      "settings",
      std::vector<xmb_item>{make_item(xmb_item_kind::drill, "Display",
                                      std::move(wide_parent))})});
  wide.drill_selected();
  wide.move_vertical(1);
  wide.drill_selected();
  frame = build_frame_layout(wide, options);
  check("parent with 13 rows produces 11 ghosts within +-10 of row 1",
        frame.ghosts.size() == 11);
  if (frame.ghosts.size() == 11) {
    bool only_parent = true;
    bool has_12 = false;
    for (const auto& ghost : frame.ghosts) {
      only_parent = only_parent && ghost.level_index == 1;
      if (ghost.item_index == 12) has_12 = true;
    }
    check("ghosts all come from level 1 and row 12 is outside +-10",
          only_parent && !has_12);
    check("ghost range first row 0 at y 338.75, last row 11 at y 1301.55",
          frame.ghosts.front().item_index == 0 &&
              approx(frame.ghosts.front().y, 338.75) &&
              frame.ghosts.back().item_index == 11 &&
              approx(frame.ghosts.back().y,
                     505.0 + (1400.0 - 505.0) * 0.89));
  }
}

void test_frame_windows_and_grid_window() {
  layout_options options;  // 1920x1080, dpr 1
  xmb_navigator music(fixture_columns());
  music.goto_category(1);
  select_index(music, 50);
  xmb_frame_layout frame = build_frame_layout(music, options);
  check("music frame window at row 50 has 29 rows (36..64)",
        frame.items.size() == 29 && frame.items.front().index == 36 &&
            frame.items.back().index == 64);
  bool contiguous = true;
  for (std::size_t i = 0; i < frame.items.size(); ++i) {
    contiguous = contiguous && frame.items[i].index == 36 + static_cast<int>(i);
  }
  check("music frame window rows are contiguous", contiguous);
  const item_placement* selected = nullptr;
  const item_placement* next_below = nullptr;
  const item_placement* next_above = nullptr;
  for (const auto& slot : frame.items) {
    if (slot.index == 50) selected = &slot;
    if (slot.index == 51) next_below = &slot;
    if (slot.index == 49) next_above = &slot;
  }
  check("windowed selected row at index 50: x 566, y 505, opaque, z 5",
        selected && approx(selected->x, 566.0) &&
            approx(selected->y, 505.0) && selected->selected &&
            approx(selected->opacity, 1.0) && selected->z == 5);
  check("windowed rows around the selection: above 120 at 49, below 680 at 51",
        next_above && approx(next_above->y, 120.0) &&
            approx(next_above->opacity, 0.55) && next_below &&
            approx(next_below->y, 680.0) &&
            approx(next_below->opacity, 0.55));
  check("windowed first and last rows carry the extrapolated row tops",
        approx(frame.items.front().y, 120.0 - 13.0 * 80.0) &&
            approx(frame.items.back().y, 680.0 + 13.0 * 80.0));

  options.pixel_ratio = 2.0;
  frame = build_frame_layout(music, options);
  check("windowed frame respects the pixel ratio for snapped x",
        frame.items.size() == 29 && approx(frame.items.front().x, 566.5) &&
            approx(frame.spine_x, 566.4));

  options = {};
  xmb_navigator grid_nav(fixture_columns());
  grid_nav.goto_category(2);
  grid_nav.move_vertical(1);
  grid_nav.drill_selected();
  frame = build_frame_layout(grid_nav, options);
  check("7-photo grid frame covers all 7 cells in window 0..6",
        frame.grid_cells.size() == 7 && frame.grid_cells.front().index == 0 &&
            frame.grid_cells.back().index == 6);

  // 60-photo folder, cursor at row 5 column 2 (index 27): window 0..54.
  std::vector<xmb_item> photos;
  for (int i = 0; i < 60; ++i) {
    photos.push_back(make_item(xmb_item_kind::photo, "P" + std::to_string(i + 1)));
  }
  xmb_navigator big_grid(std::vector<xmb_column>{make_column(
      "photo", std::vector<xmb_item>{make_item(xmb_item_kind::drill,
                                               "Folder", std::move(photos))})});
  big_grid.drill_selected();
  for (int i = 0; i < 5; ++i) big_grid.move_vertical(1);
  big_grid.move_horizontal(1);
  big_grid.move_horizontal(1);
  check("big grid cursor reached row 5 column 2 (index 27)",
        big_grid.selected_at_level(1) == 27);
  frame = build_frame_layout(big_grid, options);
  check("60-photo grid at row 5 has window rows 0..10 (cells 0..54)",
        frame.grid_cells.size() == 55 &&
            frame.grid_cells.front().index == 0 &&
            frame.grid_cells.back().index == 54);
  const grid_cell_placement* sel_cell = nullptr;
  const grid_cell_placement* row_above1 = nullptr;
  const grid_cell_placement* row_above2 = nullptr;
  const grid_cell_placement* row_below1 = nullptr;
  for (const auto& cell : frame.grid_cells) {
    if (cell.index == 27) sel_cell = &cell;
    if (cell.index == 22) row_above1 = &cell;
    if (cell.index == 17) row_above2 = &cell;
    if (cell.index == 32) row_below1 = &cell;
  }
  check("selected cell 27 in window row 0 col 2 at (1116, 505)",
        sel_cell && sel_cell->row == 0 && sel_cell->col == 2 &&
            approx(sel_cell->x, 1116.0) && approx(sel_cell->y, 505.0) &&
            sel_cell->selected && sel_cell->visible);
  check("cells in window row -4 (index 7) are at y -230 and visible",
        frame.grid_cells[7].row == -4 &&
            approx(frame.grid_cells[7].y, -230.0) &&
            frame.grid_cells[7].visible);
  check("cells in window row -5 (index 2) are at y -390 and hidden",
        frame.grid_cells[2].row == -5 &&
            approx(frame.grid_cells[2].y, -390.0) &&
            !frame.grid_cells[2].visible);
  check("cells in window row +5 (last, index 54) are at y 1400 and hidden",
        frame.grid_cells.back().row == 5 &&
            approx(frame.grid_cells.back().y, 1400.0) &&
            !frame.grid_cells.back().visible);
  check("row helpers captured for ±1 rows exist and are visible",
        row_above1 && row_above2 && row_below1 && row_above1->visible &&
            row_below1->visible &&
            approx(row_above1->y, 505.0 - 255.0) &&
            approx(row_above2->y, 505.0 - 415.0) &&
            approx(row_below1->y, 505.0 + 255.0));

  // Non-snap flat window in an arbitrary column.
  xmb_navigator flat(std::vector<xmb_column>{make_column(
      "network", make_actions(30, "N"))});
  select_index(flat, 20);
  frame = build_frame_layout(flat, options);
  check("non-snap 30-row list at row 20 uses window 11..29",
        frame.items.size() == 19 && frame.items.front().index == 11 &&
            frame.items.back().index == 29 &&
            frame.categories.size() == 1);

  // Empty-column / no-column frames.
  xmb_navigator empty;
  frame = build_frame_layout(empty, options);
  check("frame of a navigator without columns is empty",
        !frame.drilled && !frame.grid && frame.categories.empty() &&
            frame.items.empty() && frame.grid_cells.empty() &&
            frame.anchors.empty() && frame.ghosts.empty() &&
            frame.detail_panel.x == 0.0 && frame.detail_panel.y == 0.0);

  xmb_navigator empty_col(std::vector<xmb_column>{make_column("empty")});
  frame = build_frame_layout(empty_col, options);
  check("frame of an empty column has categories but no rows",
        frame.categories.size() == 1 && frame.categories[0].selected &&
            frame.items.empty() && frame.grid_cells.empty() &&
            frame.anchors.empty() && frame.ghosts.empty() &&
            approx(frame.detail_panel.x, 716.4));
}

}  // namespace

int main() {
  test_metrics();
  test_categories();
  test_row_tops();
  test_flat_items();
  test_grid_cells();
  test_window_and_fit();
  test_detail_panel();
  test_navigator_basics();
  test_navigator_repeat_acceleration();
  test_navigator_drill_and_back();
  test_navigator_empty_and_window();
  test_frame_root();
  test_frame_drilled();
  test_frame_windows_and_grid_window();
  return g_failures == 0 ? 0 : 1;
}
