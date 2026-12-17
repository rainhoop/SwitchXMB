// Unit tests for the MaXMB XMB view model (switch/src/maxmb/xmb_view_model.cpp).
//
// Usage: maxmb_xmb_view_model_tests
// Prints one "PASS  <label>" / "FAIL  <label>" line per check (mapped by
// switch/tools/run_tests.sh); details go to stderr and the exit code is
// non-zero when any check failed.

#include "maxmb/xmb_view_model.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <functional>
#include <iostream>
#include <string>
#include <string_view>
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

std::string num(double value) {
  return std::to_string(value);
}

using namespace maxmb;

constexpr double kW = 1920.0;
constexpr double kH = 1080.0;

double vw(double value, double width = kW) { return value * width / 100.0; }
double vh(double value, double height = kH) { return value * height / 100.0; }

// Baseline inside a CSS line box: line_top + line/2 + 0.35 em of the font.
double baseline(double line_top, double line_height, double font) {
  return line_top + line_height * 0.5 + 0.35 * font;
}

icon_ref sys_icon(std::string name) {
  icon_ref icon;
  icon.type = icon_ref::kind::sys;
  icon.path = std::move(name);
  return icon;
}

icon_ref art_icon(std::string path) {
  icon_ref icon;
  icon.type = icon_ref::kind::art;
  icon.path = std::move(path);
  return icon;
}

icon_ref folder_icon(item_kind folder) {
  icon_ref icon;
  icon.type = icon_ref::kind::folder;
  icon.folder = folder;
  return icon;
}

icon_ref avatar_icon(std::string path = {}) {
  icon_ref icon;
  icon.type = icon_ref::kind::avatar;
  icon.path = std::move(path);
  return icon;
}

icon_ref custom_icon(std::string path = {}) {
  icon_ref icon;
  icon.type = icon_ref::kind::custom;
  icon.path = std::move(path);
  return icon;
}

xmb_item make_item(xmb_item_kind kind, std::string title, icon_ref icon = {}) {
  xmb_item item;
  item.kind = kind;
  item.title = std::move(title);
  item.icon = std::move(icon);
  return item;
}

xmb_item make_item(xmb_item_kind kind, std::string title, icon_ref icon,
                   std::vector<xmb_item> children) {
  xmb_item item = make_item(kind, std::move(title), std::move(icon));
  item.children = std::move(children);
  return item;
}

xmb_column make_column(std::string id, std::string label, icon_ref icon,
                       std::vector<xmb_item> items = {}) {
  xmb_column column;
  column.id = std::move(id);
  column.label = std::move(label);
  column.icon = std::move(icon);
  column.items = std::move(items);
  return column;
}

view_options make_options(double width = kW, double height = kH) {
  view_options options;
  options.width = width;
  options.height = height;
  options.pixel_ratio = 1.0;
  return options;
}

xmb_frame_layout layout_of(const xmb_navigator& navigator, double width = kW,
                           double height = kH) {
  layout_options options;
  options.width = width;
  options.height = height;
  options.pixel_ratio = 1.0;
  return build_frame_layout(navigator, options);
}

const view_icon_draw* find_icon(const xmb_view_scene& scene, view_element element,
                                int index) {
  for (const view_icon_draw& draw : scene.icons) {
    if (draw.element == element && draw.index == index) return &draw;
  }
  return nullptr;
}

const view_text_draw* find_text(const xmb_view_scene& scene, view_text_role role,
                                std::string_view text) {
  for (const view_text_draw& draw : scene.texts) {
    if (draw.role == role && draw.text == text) return &draw;
  }
  return nullptr;
}

std::vector<const view_text_draw*> texts_with_role(const xmb_view_scene& scene,
                                                   view_text_role role) {
  std::vector<const view_text_draw*> out;
  for (const view_text_draw& draw : scene.texts) {
    if (draw.role == role) out.push_back(&draw);
  }
  return out;
}

int count_role(const xmb_view_scene& scene, view_text_role role) {
  return static_cast<int>(texts_with_role(scene, role).size());
}

int count_icons(const xmb_view_scene& scene, view_element element) {
  int count = 0;
  for (const view_icon_draw& draw : scene.icons) {
    if (draw.element == element) ++count;
  }
  return count;
}

std::string describe(const view_text_draw* draw) {
  if (draw == nullptr) return "null";
  return "text=\"" + draw->text + "\" x=" + num(draw->x) +
         " baseline=" + num(draw->baseline) + " alpha=" + num(draw->alpha);
}

// ------------------------------------------------------------ icon table

void test_icon_resources() {
  const std::pair<std::string_view, std::string_view> mappings[] = {
      {"tex_user", "romfs:/icons/categories/icon_category_users.png"},
      {"tex_sysconf", "romfs:/icons/categories/icon_category_settings.png"},
      {"tex_photo", "romfs:/icons/categories/icon_category_photo.png"},
      {"tex_game", "romfs:/icons/categories/icon_category_game.png"},
      {"tex_psn", "romfs:/icons/categories/icon_category_network.png"},
      {"psn_sphere", "romfs:/icons/categories/icon_category_network.png"},
      {"icon_music", "romfs:/icons/categories/icon_category_music.png"},
      {"icon_video", "romfs:/icons/categories/icon_category_video.png"},
      {"icon_video_upload", "romfs:/icons/categories/icon_category_video.png"},
      {"icon_network", "romfs:/icons/categories/icon_category_network.png"},
      {"icon_friend", "romfs:/icons/categories/icon_category_friends.png"},
      {"icon_setting", "romfs:/icons/categories/icon_category_settings.png"},
      {"icon_tv", "romfs:/icons/categories/icon_category_tv.png"},
      {"mychannels", "romfs:/icons/categories/icon_category_tv.png"},
      {"icon_poweroff", "romfs:/icons/items/icon_action_poweroff.png"},
      {"icon_newuser", "romfs:/icons/items/icon_category_application.png"},
      {"icon_gamedata", "romfs:/icons/icon_files_folder.png"},
      {"icon_savedata", "romfs:/icons/items/icon_files_file.png"},
      {"icon_savedata_minis", "romfs:/icons/items/icon_files_file.png"},
      {"icon_vmc", "romfs:/icons/icon_files_folder.png"},
      {"icon_default_h", "romfs:/icons/ps3/default.png"},
      {"icon_music_default", "romfs:/icons/ps3/music.png"},
      {"icon_playlist", "romfs:/icons/ps3/music.png"},
      {"icon_browser", "romfs:/icons/theme/icon_browser.png"},
      {"icon_onlinemanual", "romfs:/icons/ps3/wifi.png"},
      {"icon_remoteplay", "romfs:/icons/ps3/wifi.png"},
      {"icon_inet_search", "romfs:/icons/ps3/wifi.png"},
      {"icon_mediaserver_search", "romfs:/icons/ps3/wifi.png"},
      {"icon_download", "romfs:/icons/ps3/menu_ui.png"},
      {"store", "romfs:/icons/ps3/menu_ui.png"},
      {"photo_gallery", "romfs:/icons/categories/icon_category_photo.png"},
  };
  for (const auto& [name, expected] : mappings) {
    check("icon map " + std::string(name),
          sys_icon_resource(name) == expected,
          std::string(sys_icon_resource(name)));
    check("icon map .png " + std::string(name),
          sys_icon_resource(std::string(name) + ".png") == expected);
  }
  check("icon map strips directory",
        sys_icon_resource("icons/tex_photo.png") ==
            "romfs:/icons/categories/icon_category_photo.png");
  check("icon map strips windows-style directory",
        sys_icon_resource("icons\\tex_game.png") ==
            "romfs:/icons/categories/icon_category_game.png");
  check("icon map unknown falls back",
        sys_icon_resource("no_such_icon.png") == default_view_icon_resource());
  check("icon map case sensitive",
        sys_icon_resource("TEX_USER.png") == default_view_icon_resource());
  check("icon map only strips trailing .png",
        sys_icon_resource("tex_user.png.png") == default_view_icon_resource());
  check("default icon path",
        default_view_icon_resource() == "romfs:/icons/ps3/default.png");
  check("folder icon path",
        folder_view_icon_resource() ==
            "romfs:/icons/icon_files_folder.png");
  check("default avatar path",
        default_avatar_resource() ==
            "romfs:/icons/categories/icon_category_users.png");
  check("back arrow path",
        back_arrow_resource() ==
            "romfs:/icons/buttons/icon_button_default_left.png");
  check("all mapped resources live under romfs:/",
        std::all_of(std::begin(mappings), std::end(mappings),
                    [](const auto& entry) {
                      return entry.second.starts_with("romfs:/");
                    }));

  {
    icon_ref icon;
    const view_icon resolved = resolve_view_icon(icon);
    check("resolve none", resolved.kind == view_icon_kind::none &&
                              resolved.resource.empty());
  }
  {
    const view_icon resolved = resolve_view_icon(sys_icon("tex_game.png"));
    check("resolve sys",
          resolved.kind == view_icon_kind::glyph &&
              resolved.resource ==
                  "romfs:/icons/categories/icon_category_game.png");
  }
  {
    const view_icon resolved = resolve_view_icon(art_icon("sdmc:/art/x.png"));
    check("resolve art",
          resolved.kind == view_icon_kind::art &&
              resolved.resource == "sdmc:/art/x.png");
  }
  {
    icon_ref icon = art_icon("sdmc:/art/x.png");
    icon.full = "sdmc:/art/full.png";
    const view_icon resolved = resolve_view_icon(icon);
    check("resolve art prefers path over full",
          resolved.resource == "sdmc:/art/x.png");
    icon.path.clear();
    check("resolve art falls back to full",
          resolve_view_icon(icon).resource == "sdmc:/art/full.png");
  }
  {
    icon_ref icon = art_icon("sdmc:/art/x.png");
    icon.no_icon = true;
    const view_icon resolved = resolve_view_icon(icon);
    check("resolve art no_icon clears resource",
          resolved.kind == view_icon_kind::art && resolved.resource.empty());
  }
  {
    const view_icon resolved =
        resolve_view_icon(folder_icon(item_kind::photo));
    check("resolve folder",
          resolved.kind == view_icon_kind::folder &&
              resolved.folder == item_kind::photo &&
              resolved.resource == folder_view_icon_resource());
  }
  {
    const view_icon empty = resolve_view_icon(avatar_icon());
    check("resolve avatar default",
          empty.kind == view_icon_kind::avatar &&
              empty.resource == default_avatar_resource());
    const view_icon with_path = resolve_view_icon(avatar_icon("sdmc:/u.png"));
    check("resolve avatar path",
          with_path.kind == view_icon_kind::avatar &&
              with_path.resource == "sdmc:/u.png");
  }
  {
    const view_icon empty = resolve_view_icon(custom_icon());
    check("resolve custom default",
          empty.kind == view_icon_kind::custom &&
              empty.resource == default_view_icon_resource());
    const view_icon with_path =
        resolve_view_icon(custom_icon("sdmc:/sec.png"));
    check("resolve custom path",
          with_path.kind == view_icon_kind::custom &&
              with_path.resource == "sdmc:/sec.png");
  }
}

void test_view_shows_panel() {
  xmb_item item = make_item(xmb_item_kind::action, "Store");
  check("panel: no background no sub", !view_shows_panel(item));
  item.background = "bg.png";
  check("panel: background without sub", !view_shows_panel(item));
  item.sub = "Description";
  check("panel: action background + sub", view_shows_panel(item));
  item.kind = xmb_item_kind::game;
  check("panel: game never shows panel", !view_shows_panel(item));
  item.kind = xmb_item_kind::drill;
  check("panel: drill row with background + sub", view_shows_panel(item));
  item.kind = xmb_item_kind::photo;
  check("panel: photo row with background + sub", view_shows_panel(item));
  item.kind = xmb_item_kind::action;
  item.background.clear();
  check("panel: sub without background", !view_shows_panel(item));
}

// ------------------------------------------------------------ category row

void test_category_row() {
  std::vector<xmb_column> columns;
  columns.push_back(make_column("users", "Users", sys_icon("tex_user.png")));
  columns.push_back(make_column("game", "Game", sys_icon("tex_game.png")));
  columns.back().cat_label = "Game\n& Media";
  columns.push_back(make_column("music", "Music", sys_icon("icon_music.png")));

  xmb_navigator navigator(std::move(columns));
  check("category: goto game", navigator.goto_category(1));
  const xmb_view_scene scene = build_view_scene(navigator, make_options());
  const xmb_frame_layout frame = layout_of(navigator);

  check("category: scene size", approx(scene.width, kW) &&
                                    approx(scene.height, kH) &&
                                    approx(scene.scale, 1.0));
  check("category: scene flags",
        !scene.locked && !scene.drilled && !scene.grid && !scene.panel);
  check("category: category id", scene.category_id == "game");
  check("category: icon count equals visible slots",
        count_icons(scene, view_element::category) ==
            static_cast<int>(frame.categories.size()),
        std::to_string(count_icons(scene, view_element::category)));

  const category_placement& sel_slot = frame.categories[1];
  const category_placement& left_slot = frame.categories[0];
  const view_icon_draw* sel = find_icon(scene, view_element::category, 1);
  const view_icon_draw* left = find_icon(scene, view_element::category, 0);
  check("category selected icon present", sel != nullptr);
  if (sel != nullptr) {
    check("category selected icon resource",
          sel->icon.kind == view_icon_kind::glyph &&
              sel->icon.resource ==
                  "romfs:/icons/categories/icon_category_game.png");
    check("category selected icon size",
          approx(sel->width, 16.51 * kH / 100.0) &&
              approx(sel->height, 16.51 * kH / 100.0),
          num(sel->width) + " x " + num(sel->height));
    check("category selected icon center",
          approx(sel->center_x, sel_slot.x) &&
              approx(sel->center_y, sel_slot.y));
    check("category selected icon alpha", approx(sel->alpha, 0.9));
    check("category selected icon z and texture flag",
          sel->z == 5 && sel->draw_texture && !sel->frame_backdrop);
    check("category selected icon no corner radius",
          approx(sel->corner_radius, 0.0));
  }
  check("category neighbour icon present", left != nullptr);
  if (left != nullptr) {
    check("category neighbour icon size",
          approx(left->width, 11.25 * kH / 100.0) &&
              approx(left->height, 11.25 * kH / 100.0));
    check("category neighbour icon center",
          approx(left->center_x, left_slot.x) &&
              approx(left->center_y, left_slot.y));
    check("category neighbour icon alpha",
          approx(left->alpha, 0.78 * 0.85));
    check("category neighbour icon z", left->z == 1);
    check("category neighbour resource",
          left->icon.resource ==
              "romfs:/icons/categories/icon_category_users.png");
  }

  const auto category_texts = texts_with_role(scene, view_text_role::category);
  check("category label split into two lines", category_texts.size() == 2,
        std::to_string(category_texts.size()));
  if (category_texts.size() == 2) {
    const double font = 2.04 * kH / 100.0;
    const double line = 1.95 * kH / 100.0;
    const double top = sel_slot.y + 5.66 * kH / 100.0;
    const view_text_draw* first = category_texts[0];
    const view_text_draw* second = category_texts[1];
    check("category label first line", first->text == "Game");
    check("category label second line", second->text == "& Media");
    check("category label first position",
          first->centered && approx(first->x, sel_slot.x) &&
              approx(first->baseline, baseline(top, line, font)),
          describe(first));
    check("category label second position",
          second->centered && approx(second->x, sel_slot.x) &&
              approx(second->baseline, baseline(top + line, line, font)),
          describe(second));
    check("category label style",
          approx(first->alpha, 1.0) && !first->glow && first->z == 10 &&
              first->item_index == -1 && approx(first->max_width, 0.0));
    check("category label style second line",
          approx(second->alpha, 1.0) && !second->glow && second->z == 10 &&
              second->item_index == -1);
  }
  check("category: no item labels at root without items",
        count_role(scene, view_text_role::item_title) == 0);

  // cat_label empty falls back to the column label.
  {
    std::vector<xmb_column> cols;
    cols.push_back(make_column("game", "Game", sys_icon("tex_game.png")));
    xmb_navigator nav(std::move(cols));
    const xmb_view_scene s = build_view_scene(nav, make_options());
    const view_text_draw* label =
        find_text(s, view_text_role::category, "Game");
    check("category label uses column label when no cat_label",
          label != nullptr && count_role(s, view_text_role::category) == 1);
  }

  // Empty label draws nothing.
  {
    std::vector<xmb_column> cols;
    cols.push_back(make_column("game", "", sys_icon("tex_game.png")));
    xmb_navigator nav(std::move(cols));
    const xmb_view_scene s = build_view_scene(nav, make_options());
    check("category empty label skipped",
          count_role(s, view_text_role::category) == 0 &&
              count_icons(s, view_element::category) == 1);
  }

  // Locked ("Log In") column: spine at 0.5 w, one category.
  {
    std::vector<xmb_column> cols;
    cols.push_back(make_column("users", "Log In", sys_icon("tex_user.png")));
    xmb_navigator nav(std::move(cols), true);
    const xmb_view_scene s = build_view_scene(nav, make_options());
    const xmb_frame_layout f = layout_of(nav);
    const view_icon_draw* icon = find_icon(s, view_element::category, 0);
    check("locked: scene locked flag", s.locked);
    check("locked: spine at half width",
          icon != nullptr && approx(icon->center_x, 0.5 * kW) &&
              approx(f.categories[0].x, 0.5 * kW));
    const view_text_draw* label =
        find_text(s, view_text_role::category, "Log In");
    check("locked: label centred on spine",
          label != nullptr && label->centered &&
              approx(label->x, 0.5 * kW));
  }

  // Category without an icon still gets its label, but no icon draw.
  {
    std::vector<xmb_column> cols;
    cols.push_back(make_column("bare", "Bare", {}));
    xmb_navigator nav(std::move(cols));
    const xmb_view_scene s = build_view_scene(nav, make_options());
    check("category without icon: no icon draw",
          count_icons(s, view_element::category) == 0);
    check("category without icon: label still drawn",
          find_text(s, view_text_role::category, "Bare") != nullptr);
  }

  // Many categories: at root the layout gives every placed slot a positive
  // opacity, so all are drawn; once drilled the other categories fade to
  // opacity 0 and are skipped.
  {
    std::vector<xmb_column> cols;
    for (int i = 0; i < 18; ++i) {
      std::vector<xmb_item> items;
      if (i == 9) {
        std::vector<xmb_item> kids;
        kids.push_back(make_item(xmb_item_kind::action, "Child",
                                 sys_icon("tex_game.png")));
        items.push_back(make_item(xmb_item_kind::drill, "Folder",
                                  folder_icon(item_kind::game),
                                  std::move(kids)));
      }
      cols.push_back(make_column("c" + std::to_string(i),
                                 "C" + std::to_string(i),
                                 sys_icon("tex_game.png"), std::move(items)));
    }
    xmb_navigator nav(std::move(cols));
    check("category crowd: goto middle", nav.goto_category(9));
    {
      const xmb_view_scene s = build_view_scene(nav, make_options());
      const xmb_frame_layout f = layout_of(nav);
      bool all_positive = true;
      for (const view_icon_draw& draw : s.icons) {
        if (draw.element == view_element::category && draw.alpha <= 0.0) {
          all_positive = false;
        }
      }
      check("category crowd: all root slots drawn",
            count_icons(s, view_element::category) ==
                    static_cast<int>(f.categories.size()) &&
                f.categories.size() == 18 && all_positive,
            std::to_string(count_icons(s, view_element::category)) + " of " +
                std::to_string(f.categories.size()));
    }
    check("category crowd: drill", nav.drill_selected());
    {
      const xmb_view_scene s = build_view_scene(nav, make_options());
      const view_icon_draw* only = find_icon(s, view_element::category, 9);
      check("category crowd: drilled hides faded slots",
            count_icons(s, view_element::category) == 1 &&
                only != nullptr && only->alpha > 0.0 && only->z == 5,
            std::to_string(count_icons(s, view_element::category)));
    }
  }
}

// --------------------------------------------------------- flat rows / icons

struct flat_fixture {
  std::vector<xmb_column> columns;
  int selected_category = 1;
};

flat_fixture make_flat_fixture() {
  flat_fixture fx;
  fx.columns.push_back(make_column(
      "users", "Users", sys_icon("tex_user.png"),
      {make_item(xmb_item_kind::action, "Turn Off System",
                 sys_icon("tex_user.png"))}));

  std::vector<xmb_item> items;
  // 0: selected game with art, pre and multi-line sub.
  {
    xmb_item it = make_item(xmb_item_kind::game, "Game One",
                            art_icon("romfs:/covers/cover_0.png"));
    it.pre = "PS3";
    it.sub = "Version\nSecond";
    items.push_back(std::move(it));
  }
  // 1: non-selected game with art and a hidden label.
  {
    xmb_item it = make_item(xmb_item_kind::game, "Hidden Game",
                            art_icon("romfs:/covers/cover_1.png"));
    it.sub = "x";
    items.push_back(std::move(it));
  }
  // 2: custom-section game keeps its label.
  {
    xmb_item it = make_item(xmb_item_kind::game, "Section Game",
                            art_icon("romfs:/covers/cover_2.png"));
    it.section_item = true;
    items.push_back(std::move(it));
  }
  // 3: game without art: backdrop frame only.
  items.push_back(make_item(xmb_item_kind::game, "No Art Game",
                            art_icon("")));
  // 4: music folder with count line.
  {
    xmb_item it = make_item(xmb_item_kind::drill, "Albums",
                            folder_icon(item_kind::music));
    it.sub = "3 Tracks";
    items.push_back(std::move(it));
  }
  // 5: photo folder with count line.
  {
    xmb_item it = make_item(xmb_item_kind::drill, "Camera",
                            folder_icon(item_kind::photo));
    it.sub = "4 Images";
    items.push_back(std::move(it));
  }
  // 6: video folder without sub.
  items.push_back(make_item(xmb_item_kind::drill, "Clips",
                            folder_icon(item_kind::video)));
  // 7: user-sub row (game utility).
  {
    xmb_item it = make_item(xmb_item_kind::action, "Save Data",
                            sys_icon("tex_savedata.png"));
    it.sub = "User 1";
    it.user_sub = true;
    items.push_back(std::move(it));
  }
  // 8: video row with art and a resting sub line.
  {
    xmb_item it = make_item(xmb_item_kind::video, "Clip 1",
                            art_icon("romfs:/covers/cover_3.png"));
    it.sub = "0:42";
    items.push_back(std::move(it));
  }
  // 9: user avatar with the default picture.
  items.push_back(
      make_item(xmb_item_kind::user, "Player", avatar_icon()));
  // 10: action without an icon.
  items.push_back(make_item(xmb_item_kind::action, "Nothing", {}));
  // 11: photo row with art.
  items.push_back(make_item(xmb_item_kind::photo, "Photo 1",
                            art_icon("romfs:/covers/cover_4.png")));
  // 12: music row with cover art.
  items.push_back(make_item(xmb_item_kind::music, "Song 1",
                            art_icon("romfs:/covers/cover_5.png")));
  // 13: YouTube row (game art, yt-art class, action kind).
  {
    xmb_item it = make_item(xmb_item_kind::action, "YouTube",
                            art_icon("romfs:/covers/cover_6.png"));
    it.icon.game_art = true;
    it.icon.art_class = "yt-art";
    items.push_back(std::move(it));
  }
  // 14: custom icon with empty path -> default icon.
  items.push_back(make_item(xmb_item_kind::action, "Custom",
                            custom_icon("")));

  fx.columns.push_back(make_column("game", "Game", sys_icon("tex_game.png"),
                                   std::move(items)));
  return fx;
}

void test_flat_rows_and_icons() {
  flat_fixture fx = make_flat_fixture();
  xmb_navigator navigator(std::move(fx.columns));
  check("flat: goto game", navigator.goto_category(fx.selected_category));
  const xmb_view_scene scene = build_view_scene(navigator, make_options());
  const xmb_frame_layout frame = layout_of(navigator);

  auto slot_of = [&](int index) -> const item_placement* {
    for (const item_placement& slot : frame.items) {
      if (slot.index == index) return &slot;
    }
    return nullptr;
  };
  const item_placement* slot0 = slot_of(0);
  check("flat: selected slot present", slot0 != nullptr);
  if (slot0 == nullptr) return;
  const double label_top0 = slot0->y + vh(-1.47);
  const double title_line0 = vh(3.6);
  const double title_font0 = vh(2.95);
  const double title_bottom0 = label_top0 + title_line0;

  // Selected game with art.
  const view_icon_draw* game0 = find_icon(scene, view_element::item, 0);
  check("flat: selected game icon present", game0 != nullptr);
  if (game0 != nullptr) {
    const double expected_w = vw(16.56);
    check("flat: selected game icon geometry",
          approx(game0->width, expected_w) &&
              approx(game0->height, expected_w * 9.0 / 16.0) &&
              approx(game0->center_x, slot0->x) &&
              approx(game0->center_y, slot0->y),
          num(game0->width) + " x " + num(game0->height));
    check("flat: selected game icon flags",
          game0->draw_texture && !game0->frame_backdrop &&
              approx(game0->alpha, 1.0) && game0->z == 5 &&
              game0->icon.resource == "romfs:/covers/cover_0.png" &&
              approx(game0->corner_radius, 0.0));
  }

  // Selected pre line.
  const view_text_draw* pre = find_text(scene, view_text_role::item_pre, "PS3");
  check("flat: selected pre present", pre != nullptr);
  if (pre != nullptr) {
    const double pre_font = vh(1.86);
    const double pre_line = pre_font * 1.3;
    const double pre_bottom = label_top0 + vh(0.5);
    check("flat: selected pre geometry",
          approx(pre->x, slot0->x + vw(10.21)) &&
              approx(pre->baseline,
                     baseline(pre_bottom - pre_line, pre_line, pre_font)) &&
              approx(pre->alpha, 1.0) && !pre->glow && pre->z == 20 &&
              pre->item_index == 0 && !pre->centered &&
              approx(pre->max_width, 0.0),
          describe(pre));
  }

  // Selected title: glow, wider game margin.
  const view_text_draw* title0 =
      find_text(scene, view_text_role::item_title, "Game One");
  check("flat: selected title present", title0 != nullptr);
  if (title0 != nullptr) {
    check("flat: selected title geometry",
          approx(title0->x, slot0->x + vw(10.21)) &&
              approx(title0->baseline, baseline(label_top0, title_line0,
                                                title_font0)) &&
              approx(title0->alpha, 1.0) && title0->glow && title0->z == 20 &&
              title0->item_index == 0 && !title0->centered &&
              approx(title0->max_width, 0.0),
          describe(title0));
  }

  // Selected d-sub split into two lines.
  const view_text_draw* sub1 =
      find_text(scene, view_text_role::item_sub, "Version");
  const view_text_draw* sub2 =
      find_text(scene, view_text_role::item_sub, "Second");
  check("flat: selected sub first line", sub1 != nullptr);
  check("flat: selected sub second line", sub2 != nullptr);
  if (sub1 != nullptr && sub2 != nullptr) {
    const double sub_font = vh(1.86);
    const double sub_line = sub_font * 1.32;
    const double sub_top = title_bottom0 - vh(0.37);
    check("flat: selected sub first line geometry",
          approx(sub1->x, slot0->x + vw(10.21)) &&
              approx(sub1->baseline, baseline(sub_top, sub_line, sub_font)) &&
              approx(sub1->alpha, 0.82) && !sub1->glow && sub1->z == 20 &&
              approx(sub1->max_width, vw(49.5)) && sub1->item_index == 0,
          describe(sub1));
    check("flat: selected sub second line geometry",
          approx(sub2->baseline,
                 baseline(sub_top + sub_line, sub_line, sub_font)) &&
              approx(sub2->max_width, vw(49.5)),
          describe(sub2));
  }

  // Non-selected game with art: dimmed 0.55, label hidden.
  const item_placement* slot1 = slot_of(1);
  const view_icon_draw* game1 = find_icon(scene, view_element::item, 1);
  check("flat: non-selected game icon", game1 != nullptr && slot1 != nullptr);
  if (game1 != nullptr && slot1 != nullptr) {
    check("flat: non-selected game geometry",
          approx(game1->width, vw(7.5)) &&
              approx(game1->height, vw(7.5) * 9.0 / 16.0) &&
              approx(game1->center_x, slot1->x) &&
              approx(game1->center_y, slot1->y) &&
              approx(game1->alpha, 0.55) && game1->z == 1 &&
              game1->draw_texture && !game1->frame_backdrop);
  }
  check("flat: non-selected game label hidden",
        find_text(scene, view_text_role::item_title, "Hidden Game") == nullptr);
  check("flat: non-selected game sub hidden",
        find_text(scene, view_text_role::item_sub, "x") == nullptr);

  // Custom-section game keeps its label (normal margin, dimmed).
  const item_placement* slot2 = slot_of(2);
  const view_text_draw* section_title =
      find_text(scene, view_text_role::item_title, "Section Game");
  check("flat: section game label present", section_title != nullptr);
  if (section_title != nullptr && slot2 != nullptr) {
    check("flat: section game label geometry",
          approx(section_title->x, slot2->x + vw(6.04)) &&
              approx(section_title->alpha, 0.55) && !section_title->glow &&
              section_title->z == 10 && section_title->item_index == 2,
          describe(section_title));
  }

  // Game without art: translucent backdrop, no texture.
  const view_icon_draw* game3 = find_icon(scene, view_element::item, 3);
  check("flat: empty game frame backdrop",
        game3 != nullptr && game3->frame_backdrop && !game3->draw_texture &&
            approx(game3->width, vw(7.5)) &&
            approx(game3->height, vw(7.5) * 9.0 / 16.0) &&
            approx(game3->alpha, 0.55) && game3->z == 1,
        game3 == nullptr ? "null" : num(game3->width));
  check("flat: empty game label hidden",
        find_text(scene, view_text_role::item_title, "No Art Game") == nullptr);

  // Music folder: normal geometry, 5.83vw margin, resting count line.
  const item_placement* slot4 = slot_of(4);
  const view_icon_draw* folder4 = find_icon(scene, view_element::item, 4);
  check("flat: music folder icon", folder4 != nullptr && slot4 != nullptr);
  if (folder4 != nullptr) {
    check("flat: music folder geometry",
          approx(folder4->width, vh(8.6)) && approx(folder4->height, vh(8.6)) &&
              folder4->icon.kind == view_icon_kind::folder &&
              folder4->icon.folder == item_kind::music &&
              folder4->icon.resource == folder_view_icon_resource() &&
              approx(folder4->alpha, 0.55));
  }
  const view_text_draw* albums =
      find_text(scene, view_text_role::item_title, "Albums");
  const view_text_draw* tracks =
      find_text(scene, view_text_role::item_sub, "3 Tracks");
  check("flat: music folder title", albums != nullptr && slot4 != nullptr);
  if (albums != nullptr && slot4 != nullptr) {
    check("flat: music folder title geometry",
          approx(albums->x, slot4->x + vw(5.83)) &&
              approx(albums->baseline,
                     baseline(slot4->y + vh(-1.47), title_line0, title_font0)) &&
              approx(albums->alpha, 0.55) && !albums->glow && albums->z == 10 &&
              albums->item_index == 4,
          describe(albums));
  }
  check("flat: music folder count line", tracks != nullptr && slot4 != nullptr);
  if (tracks != nullptr && slot4 != nullptr) {
    const double sub_font = vh(1.86);
    const double sub_line = sub_font * 1.32;
    const double top = slot4->y + vh(-1.47);
    const double title_bottom = top + title_line0;
    check("flat: music folder count line geometry",
          approx(tracks->x, slot4->x + vw(5.83)) &&
              approx(tracks->baseline,
                     baseline(title_bottom - vh(0.37), sub_line, sub_font)) &&
              approx(tracks->alpha, 0.55) && !tracks->glow &&
              approx(tracks->max_width, vw(49.5)) && tracks->z == 10 &&
              tracks->item_index == 4,
          describe(tracks));
  }

  // Photo and video folders: normal geometry and margins.
  const view_icon_draw* folder5 = find_icon(scene, view_element::item, 5);
  check("flat: photo folder geometry",
        folder5 != nullptr && approx(folder5->width, vh(11.45)) &&
            approx(folder5->height, vh(8.6)) &&
            folder5->icon.folder == item_kind::photo);
  const view_icon_draw* folder6 = find_icon(scene, view_element::item, 6);
  check("flat: video folder geometry",
        folder6 != nullptr && approx(folder6->width, vh(15.17)) &&
            approx(folder6->height, vh(8.6)) &&
            folder6->icon.folder == item_kind::video);
  const item_placement* slot5 = slot_of(5);
  const view_text_draw* camera =
      find_text(scene, view_text_role::item_title, "Camera");
  check("flat: photo folder title margin",
        camera != nullptr && slot5 != nullptr &&
            approx(camera->x, slot5->x + vw(6.04)) &&
            approx(camera->alpha, 0.55));
  const view_text_draw* images =
      find_text(scene, view_text_role::item_sub, "4 Images");
  check("flat: photo folder count line present", images != nullptr);

  // user_sub row: resting body alpha 1.0 times the row's 0.55.
  const item_placement* slot7 = slot_of(7);
  const view_text_draw* save_title =
      find_text(scene, view_text_role::item_title, "Save Data");
  const view_text_draw* user_line =
      find_text(scene, view_text_role::item_sub, "User 1");
  check("flat: user-sub row label", save_title != nullptr &&
                                        slot7 != nullptr && user_line != nullptr);
  if (save_title != nullptr && user_line != nullptr && slot7 != nullptr) {
    const double sub_font = vh(1.86);
    const double sub_line = sub_font * 1.32;
    const double top = slot7->y + vh(-1.47);
    check("flat: user-sub title geometry",
          approx(save_title->x, slot7->x + vw(6.04)) &&
              approx(save_title->alpha, 0.55));
    check("flat: user-sub resting body geometry",
          approx(user_line->baseline,
                 baseline(top + title_line0 - vh(0.37), sub_line, sub_font)) &&
              approx(user_line->alpha, 0.55) &&
              approx(user_line->max_width, vw(49.5)) && user_line->z == 10,
          describe(user_line));
  }

  // Video row: video-art geometry, resting vsub 1.8vh with 0.95 opacity.
  const view_icon_draw* video8 = find_icon(scene, view_element::item, 8);
  const item_placement* slot8 = slot_of(8);
  check("flat: video art geometry",
        video8 != nullptr && approx(video8->width, vw(7.29)) &&
            approx(video8->height, vw(7.29) * 211.0 / 367.0),
        video8 == nullptr ? "null" : num(video8->width));
  const view_text_draw* clip_title =
      find_text(scene, view_text_role::item_title, "Clip 1");
  const view_text_draw* clip_sub =
      find_text(scene, view_text_role::item_sub, "0:42");
  check("flat: video title and sub",
        clip_title != nullptr && clip_sub != nullptr && slot8 != nullptr);
  if (clip_title != nullptr && clip_sub != nullptr && slot8 != nullptr) {
    const double sub_font = vh(1.8);
    const double sub_line = sub_font * 1.32;
    const double top = slot8->y + vh(-1.47);
    check("flat: video title geometry",
          approx(clip_title->x, slot8->x + vw(6.04)) &&
              approx(clip_title->alpha, 0.55));
    check("flat: video resting sub geometry",
          approx(clip_sub->x, slot8->x + vw(6.04)) &&
              approx(clip_sub->baseline,
                     baseline(top + title_line0 - vh(0.3), sub_line,
                              sub_font)) &&
              approx(clip_sub->alpha, 0.55 * 0.95) &&
              approx(clip_sub->max_width, vw(49.5)),
          describe(clip_sub));
  }

  // Avatar: default picture, rounded corners.
  const view_icon_draw* avatar9 = find_icon(scene, view_element::item, 9);
  check("flat: avatar icon",
        avatar9 != nullptr &&
            approx(avatar9->width, vh(4.45)) &&
            approx(avatar9->height, vh(4.45)) &&
            approx(avatar9->corner_radius, vh(0.5)) &&
            avatar9->icon.kind == view_icon_kind::avatar &&
            avatar9->icon.resource == default_avatar_resource() &&
            approx(avatar9->alpha, 0.55),
        avatar9 == nullptr ? "null" : num(avatar9->width));

  // Action without an icon: nothing drawn, label still shown.
  check("flat: icon-less item has no icon draw",
        find_icon(scene, view_element::item, 10) == nullptr);
  const view_text_draw* nothing =
      find_text(scene, view_text_role::item_title, "Nothing");
  check("flat: icon-less item label shown",
        nothing != nullptr && approx(nothing->alpha, 0.55));

  // Photo / music art geometry.
  const view_icon_draw* photo11 = find_icon(scene, view_element::item, 11);
  check("flat: photo thumbnail geometry",
        photo11 != nullptr && approx(photo11->width, vh(6.6)) &&
            approx(photo11->height, vh(6.6)));
  const view_icon_draw* music12 = find_icon(scene, view_element::item, 12);
  check("flat: music cover geometry",
        music12 != nullptr && approx(music12->width, vh(7.6)) &&
            approx(music12->height, vh(7.6)));

  // YouTube row: yt-art 7.3vw ratio 600:239.
  const view_icon_draw* yt13 = find_icon(scene, view_element::item, 13);
  const item_placement* slot13 = slot_of(13);
  check("flat: youtube art geometry",
        yt13 != nullptr && approx(yt13->width, vw(7.3)) &&
            approx(yt13->height, vw(7.3) * 239.0 / 600.0) &&
            yt13->draw_texture && !yt13->frame_backdrop,
        yt13 == nullptr ? "null" : num(yt13->width));
  const view_text_draw* yt_title =
      find_text(scene, view_text_role::item_title, "YouTube");
  check("flat: youtube label normal margin",
        yt_title != nullptr && slot13 != nullptr &&
            approx(yt_title->x, slot13->x + vw(6.04)) &&
            approx(yt_title->alpha, 0.55));

  // Custom empty path -> default icon, glyph size.
  const view_icon_draw* custom14 = find_icon(scene, view_element::item, 14);
  check("flat: custom empty path uses default icon",
        custom14 != nullptr && approx(custom14->width, vh(7.7)) &&
            approx(custom14->height, vh(7.7)) &&
            custom14->icon.kind == view_icon_kind::custom &&
            custom14->icon.resource == default_view_icon_resource());

  // Paint order: category icons first, then non-selected rows ascending,
  // selected row last.
  {
    int first_item_pos = -1;
    for (int i = 0; i < static_cast<int>(scene.icons.size()); ++i) {
      if (scene.icons[static_cast<std::size_t>(i)].element ==
          view_element::item) {
        first_item_pos = i;
        break;
      }
    }
    bool categories_first = first_item_pos > 0;
    for (int i = 0; i < first_item_pos; ++i) {
      if (scene.icons[static_cast<std::size_t>(i)].element !=
          view_element::category) {
        categories_first = false;
      }
    }
    std::vector<int> order;
    for (const view_icon_draw& draw : scene.icons) {
      if (draw.element == view_element::item) order.push_back(draw.index);
    }
    std::vector<int> expected{1, 2, 3, 4, 5, 6, 7, 8, 9, 11, 12, 13, 14, 0};
    check("flat: icon paint order", categories_first && order == expected,
          "order size " + std::to_string(order.size()));
    check("flat: last icon is selected", !scene.icons.empty() &&
                                            scene.icons.back().index == 0 &&
                                            scene.icons.back().z == 5);
  }

  // Text order: category label first, then non-selected labels (z 10), then
  // selected label (z 20) last.
  {
    int saw_selected = -1;
    bool category_prefix = true;
    for (std::size_t i = 0; i < scene.texts.size(); ++i) {
      const view_text_draw& draw = scene.texts[i];
      if (draw.role != view_text_role::category &&
          draw.item_index < 0) {
        category_prefix = false;
      }
      if (draw.z == 20) {
        if (saw_selected < 0) saw_selected = static_cast<int>(i);
      } else if (saw_selected >= 0) {
        category_prefix = false;
      }
    }
    check("flat: text paint order",
          category_prefix && saw_selected > 0 &&
              scene.texts.front().role == view_text_role::category &&
              scene.texts.back().z == 20);
  }
}

void test_selected_icon_variants() {
  auto single_scene = [](xmb_item item) -> xmb_view_scene {
    std::vector<xmb_item> items;
    items.push_back(std::move(item));
    std::vector<xmb_column> cols;
    cols.push_back(make_column("test", "Test", sys_icon("tex_game.png"),
                               std::move(items)));
    xmb_navigator nav(std::move(cols));
    return build_view_scene(nav, make_options());
  };

  // Selected photo folder.
  {
    const xmb_view_scene s =
        single_scene(make_item(xmb_item_kind::drill, "Photos",
                               folder_icon(item_kind::photo)));
    const view_icon_draw* icon = find_icon(s, view_element::item, 0);
    check("selected photo folder geometry",
          icon != nullptr && approx(icon->width, vh(21.3)) &&
              approx(icon->height, vh(16.0)) && approx(icon->alpha, 1.0) &&
              icon->z == 5);
  }
  // Selected video folder.
  {
    const xmb_view_scene s =
        single_scene(make_item(xmb_item_kind::drill, "Videos",
                               folder_icon(item_kind::video)));
    const view_icon_draw* icon = find_icon(s, view_element::item, 0);
    check("selected video folder geometry",
          icon != nullptr && approx(icon->width, vh(28.2)) &&
              approx(icon->height, vh(16.0)));
  }
  // Selected game folder uses the selected video/game width too.
  {
    const xmb_view_scene s =
        single_scene(make_item(xmb_item_kind::drill, "Games",
                               folder_icon(item_kind::game)));
    const view_icon_draw* icon = find_icon(s, view_element::item, 0);
    check("selected game folder geometry",
          icon != nullptr && approx(icon->width, vh(28.2)) &&
              approx(icon->height, vh(16.0)));
  }
  // Selected avatar with explicit picture.
  {
    const xmb_view_scene s = single_scene(
        make_item(xmb_item_kind::user, "Me", avatar_icon("sdmc:/u.png")));
    const view_icon_draw* icon = find_icon(s, view_element::item, 0);
    check("selected avatar geometry",
          icon != nullptr && approx(icon->width, vh(10.4)) &&
              approx(icon->height, vh(10.4)) &&
              approx(icon->corner_radius, vh(1.1)) &&
              icon->icon.resource == "sdmc:/u.png");
  }
  // Selected photo / music art squares.
  {
    const xmb_view_scene s = single_scene(
        make_item(xmb_item_kind::photo, "P", art_icon("sdmc:/p.png")));
    const view_icon_draw* icon = find_icon(s, view_element::item, 0);
    check("selected photo art geometry",
          icon != nullptr && approx(icon->width, vh(13.3)) &&
              approx(icon->height, vh(13.3)));
  }
  {
    const xmb_view_scene s = single_scene(
        make_item(xmb_item_kind::music, "M", art_icon("sdmc:/m.png")));
    const view_icon_draw* icon = find_icon(s, view_element::item, 0);
    check("selected music art geometry",
          icon != nullptr && approx(icon->width, vh(17.96)) &&
              approx(icon->height, vh(17.96)));
  }
  // Selected video art.
  {
    const xmb_view_scene s = single_scene(
        make_item(xmb_item_kind::video, "V", art_icon("sdmc:/v.png")));
    const view_icon_draw* icon = find_icon(s, view_element::item, 0);
    check("selected video art geometry",
          icon != nullptr && approx(icon->width, vw(19.11)) &&
              approx(icon->height, vw(19.11) * 211.0 / 367.0));
  }
  // Missing art on photo / music / video rows: nothing drawn.
  {
    const xmb_view_scene s1 =
        single_scene(make_item(xmb_item_kind::photo, "P", art_icon("")));
    const xmb_view_scene s2 =
        single_scene(make_item(xmb_item_kind::music, "M", art_icon("")));
    const xmb_view_scene s3 =
        single_scene(make_item(xmb_item_kind::video, "V", art_icon("")));
    check("missing photo art not drawn",
          find_icon(s1, view_element::item, 0) == nullptr);
    check("missing music art not drawn",
          find_icon(s2, view_element::item, 0) == nullptr);
    check("missing video art not drawn",
          find_icon(s3, view_element::item, 0) == nullptr);
  }
  // Selected game without any icon kind: backdrop still drawn.
  {
    xmb_item item = make_item(xmb_item_kind::game, "Empty Game", {});
    const xmb_view_scene s = single_scene(item);
    const view_icon_draw* icon = find_icon(s, view_element::item, 0);
    const view_text_draw* title =
        find_text(s, view_text_role::item_title, "Empty Game");
    check("selected empty game frame",
          icon != nullptr && icon->frame_backdrop && !icon->draw_texture &&
              approx(icon->width, vw(16.56)) &&
              approx(icon->height, vw(16.56) * 9.0 / 16.0) &&
              approx(icon->alpha, 1.0) && icon->z == 5);
    check("selected empty game label margin",
          title != nullptr && approx(title->alpha, 1.0) && title->glow);
  }
  // Selected game with plain_label YouTube art: selected yt geometry, normal
  // margin; a YouTube row without art is not drawn.
  {
    xmb_item plain = make_item(xmb_item_kind::action, "YT Plain",
                               art_icon("romfs:/covers/cover_0.png"));
    plain.icon.game_art = true;
    plain.icon.art_class = "yt-art";
    plain.icon.plain_label = true;
    std::vector<xmb_item> items;
    items.push_back(std::move(plain));
    xmb_item missing = make_item(xmb_item_kind::action, "YT Missing",
                                 art_icon(""));
    missing.icon.game_art = true;
    missing.icon.art_class = "yt-art";
    items.push_back(std::move(missing));
    std::vector<xmb_column> cols;
    cols.push_back(make_column("tv", "TV", sys_icon("icon_tv.png"),
                               std::move(items)));
    xmb_navigator nav(std::move(cols));
    const xmb_view_scene s = build_view_scene(nav, make_options());
    const xmb_frame_layout frame = layout_of(nav);
    const item_placement* slot0 = nullptr;
    for (const item_placement& slot : frame.items) {
      if (slot.index == 0) slot0 = &slot;
    }
    const view_icon_draw* yt0 = find_icon(s, view_element::item, 0);
    check("selected youtube plain label geometry",
          yt0 != nullptr && approx(yt0->width, vw(9.0)) &&
              approx(yt0->height, vw(9.0) * 239.0 / 600.0));
    const view_text_draw* title =
        find_text(s, view_text_role::item_title, "YT Plain");
    check("selected youtube plain label margin",
          title != nullptr && slot0 != nullptr &&
              approx(title->x, slot0->x + vw(6.04)) && title->glow);
    check("missing youtube art not drawn",
          find_icon(s, view_element::item, 1) == nullptr);
    const view_text_draw* missing_title =
        find_text(s, view_text_role::item_title, "YT Missing");
    check("missing youtube label still drawn",
          missing_title != nullptr &&
              approx(missing_title->alpha, 0.55));
  }
  // Glyph selected size.
  {
    const xmb_view_scene s = single_scene(make_item(
        xmb_item_kind::action, "Sys", sys_icon("tex_photo.png")));
    const view_icon_draw* icon = find_icon(s, view_element::item, 0);
    check("selected glyph geometry",
          icon != nullptr && approx(icon->width, vh(16.64)) &&
              approx(icon->height, vh(16.64)) &&
              icon->icon.resource ==
                  "romfs:/icons/categories/icon_category_photo.png");
  }
}

// ------------------------------------------------------- anchors / ghosts

void test_drill_anchor_ghost() {
  std::vector<xmb_item> children;
  children.push_back(make_item(xmb_item_kind::action, "Child 0",
                               sys_icon("tex_photo.png")));
  children.push_back(make_item(xmb_item_kind::action, "Child 1", {}));
  std::vector<xmb_item> deep;
  deep.push_back(make_item(xmb_item_kind::action, "Deep",
                           sys_icon("tex_game.png")));
  children.push_back(make_item(xmb_item_kind::drill, "Sub B", icon_ref{},
                               std::move(deep)));

  std::vector<xmb_item> root;
  root.push_back(make_item(xmb_item_kind::drill, "Folder A",
                           folder_icon(item_kind::music), std::move(children)));
  root.push_back(make_item(xmb_item_kind::action, "G1",
                           sys_icon("tex_game.png")));
  root.push_back(make_item(xmb_item_kind::action, "G2", {}));
  root.push_back(
      make_item(xmb_item_kind::user, "G3", avatar_icon("sdcard:/avatar.png")));

  std::vector<xmb_column> columns;
  columns.push_back(make_column("users", "Users", sys_icon("tex_user.png")));
  columns.push_back(make_column("test", "Test", sys_icon("tex_photo.png"),
                                std::move(root)));

  xmb_navigator navigator(std::move(columns));
  check("anchor: goto test", navigator.goto_category(1));
  check("anchor: drill folder", navigator.drill_selected());
  {
    const xmb_view_scene scene = build_view_scene(navigator, make_options());
    const xmb_frame_layout frame = layout_of(navigator);
    check("anchor: scene drilled", scene.drilled && !scene.grid &&
                                      !scene.panel);
    check("anchor: one anchor placement", frame.anchors.size() == 1);

    const view_icon_draw* anchor_icon =
        find_icon(scene, view_element::anchor, 0);
    const anchor_placement& anchor = frame.anchors[0];
    check("anchor: icon present", anchor_icon != nullptr);
    if (anchor_icon != nullptr) {
      check("anchor: selected-size music folder icon",
            anchor_icon->icon.kind == view_icon_kind::folder &&
                anchor_icon->icon.folder == item_kind::music &&
                approx(anchor_icon->width, vh(16.0)) &&
                approx(anchor_icon->height, vh(16.0)) &&
                approx(anchor_icon->center_x, anchor.x) &&
                approx(anchor_icon->center_y, anchor.y) &&
                approx(anchor_icon->alpha, anchor.opacity) &&
                approx(anchor_icon->alpha, 0.8) &&
                anchor_icon->z == anchor.z &&
                anchor_icon->icon.resource == folder_view_icon_resource());
    }
    check("anchor: one back arrow", scene.arrows.size() == 1);
    if (scene.arrows.size() == 1) {
      const view_arrow_draw& arrow = scene.arrows[0];
      check("anchor: arrow geometry",
            arrow.level_index == 0 &&
                approx(arrow.center_x, anchor.x + vw(6.35)) &&
                approx(arrow.center_y, anchor.y) &&
                approx(arrow.height, vh(2.2)) &&
                approx(arrow.alpha, 0.85 * anchor.opacity));
    }

    // Ghosts: G1 (glyph) and G3 (avatar); G2 has no icon.
    bool ghost_order_ok = true;
    std::vector<int> ghost_indices;
    for (const view_icon_draw& draw : scene.icons) {
      if (draw.element == view_element::ghost) {
        ghost_indices.push_back(draw.index);
      }
    }
    const std::vector<int> expected_ghosts{1, 3};
    check("anchor: ghost indices", ghost_indices == expected_ghosts);
    for (const ghost_placement& ghost : frame.ghosts) {
      const view_icon_draw* draw =
          find_icon(scene, view_element::ghost, ghost.item_index);
      if (draw == nullptr) {
        // G2 has no icon kind; the view skips it.
        if (ghost.item_index != 2) ghost_order_ok = false;
        continue;
      }
      const double base = ghost.item_index == 3 ? vh(4.45) : vh(7.7);
      if (!approx(draw->center_x, ghost.x) ||
          !approx(draw->center_y, ghost.y) ||
          !approx(draw->alpha, ghost.opacity) ||
          !approx(draw->width, base * ghost.scale) ||
          !approx(draw->height, base * ghost.scale) ||
          draw->z != ghost.z) {
        ghost_order_ok = false;
      }
    }
    check("anchor: ghost geometry", ghost_order_ok);

    const view_icon_draw* ghost_avatar =
        find_icon(scene, view_element::ghost, 3);
    check("anchor: ghost avatar scaled radius",
          ghost_avatar != nullptr &&
              approx(ghost_avatar->width, vh(4.45) * 0.75) &&
              approx(ghost_avatar->corner_radius, vh(0.5) * 0.75) &&
              ghost_avatar->icon.resource == "sdcard:/avatar.png",
          ghost_avatar == nullptr ? "null"
                                  : num(ghost_avatar->corner_radius));
    check("anchor: ghost glyph resource",
          find_icon(scene, view_element::ghost, 1) != nullptr &&
              find_icon(scene, view_element::ghost, 1)->icon.resource ==
                  "romfs:/icons/categories/icon_category_game.png");

    // Active level: only Child 0 has a drawable icon (selected, 16.64vh).
    const view_icon_draw* child0 = find_icon(scene, view_element::item, 0);
    check("anchor: selected child glyph geometry",
          child0 != nullptr && approx(child0->width, vh(16.64)) &&
              approx(child0->height, vh(16.64)) &&
              approx(child0->alpha, 1.0) && child0->z == 5);
    check("anchor: icon-less active rows skipped",
          find_icon(scene, view_element::item, 1) == nullptr &&
              find_icon(scene, view_element::item, 2) == nullptr);

    const view_text_draw* child_title =
        find_text(scene, view_text_role::item_title, "Child 0");
    const view_text_draw* child1_title =
        find_text(scene, view_text_role::item_title, "Child 1");
    const view_text_draw* subb_title =
        find_text(scene, view_text_role::item_title, "Sub B");
    check("anchor: active labels",
          child_title != nullptr && child_title->glow &&
              child1_title != nullptr && !child1_title->glow &&
              approx(child1_title->alpha, 0.55) && subb_title != nullptr &&
              approx(subb_title->alpha, 0.55));
  }

  // Go deeper: Children -> Sub B -> Deep (level 2).
  check("deep: select Child 1", navigator.move_vertical(1));
  check("deep: select Sub B", navigator.move_vertical(1));
  check("deep: drill Sub B", navigator.drill_selected());
  {
    const xmb_view_scene scene = build_view_scene(navigator, make_options());
    const xmb_frame_layout frame = layout_of(navigator);
    check("deep: two anchors placed", frame.anchors.size() == 2);
    check("deep: anchors opacities",
          approx(frame.anchors[0].opacity, 0.5) &&
              approx(frame.anchors[1].opacity, 0.8));
    // Anchor icons: level 0 folder drawn at 0.5; level 1 "Sub B" has no icon.
    int anchor_icon_count = 0;
    for (const view_icon_draw& draw : scene.icons) {
      if (draw.element == view_element::anchor) ++anchor_icon_count;
    }
    check("deep: only drawable anchor icon", anchor_icon_count == 1);
    const view_icon_draw* anchor0 =
        find_icon(scene, view_element::anchor, 0);
    check("deep: far anchor icon dimmed",
          anchor0 != nullptr &&
              approx(anchor0->alpha, 0.5) &&
              approx(anchor0->center_x, frame.anchors[0].x) &&
              approx(anchor0->center_y, frame.anchors[0].y) &&
              approx(anchor0->width, vh(16.0)));
    check("deep: two arrows", scene.arrows.size() == 2);
    if (scene.arrows.size() == 2) {
      check("deep: arrow 0 geometry",
            scene.arrows[0].level_index == 0 &&
                approx(scene.arrows[0].center_x,
                       frame.anchors[0].x + vw(6.35)) &&
                approx(scene.arrows[0].alpha, 0.85 * 0.5));
      check("deep: arrow 1 geometry",
            scene.arrows[1].level_index == 1 &&
                approx(scene.arrows[1].center_x,
                       frame.anchors[1].x + vw(6.35)) &&
                approx(scene.arrows[1].alpha, 0.85 * 0.8));
    }
    // Ghosts now come from level 1: Child 0 only (Child 1 has no icon).
    int ghost_count = 0;
    const view_icon_draw* ghost_zero = nullptr;
    for (const view_icon_draw& draw : scene.icons) {
      if (draw.element == view_element::ghost) {
        ++ghost_count;
        if (draw.index == 0) ghost_zero = &draw;
      }
    }
    check("deep: parent ghosts from level 1", ghost_count == 1 &&
                                                  ghost_zero != nullptr &&
                                                  frame.ghosts.size() == 2,
          std::to_string(ghost_count) + "/" +
              std::to_string(frame.ghosts.size()));
    if (ghost_zero != nullptr && frame.ghosts.size() == 2) {
      check("deep: ghost position and scale",
            approx(ghost_zero->center_x, frame.ghosts[0].x) &&
                approx(ghost_zero->center_y, frame.ghosts[0].y) &&
                approx(ghost_zero->alpha, 0.22) &&
                approx(ghost_zero->width, vh(7.7) * 0.75) &&
                ghost_zero->icon.resource ==
                    "romfs:/icons/categories/icon_category_photo.png");
    }
    const view_icon_draw* deep_icon = find_icon(scene, view_element::item, 0);
    const view_text_draw* deep_title =
        find_text(scene, view_text_role::item_title, "Deep");
    check("deep: selected item icon and label",
          deep_icon != nullptr && approx(deep_icon->width, vh(16.64)) &&
              approx(deep_icon->alpha, 1.0) && deep_icon->z == 5 &&
              deep_title != nullptr && deep_title->glow &&
              deep_title->z == 20);
  }
}

// ------------------------------------------------------------- picture grid

xmb_column make_photo_album_column(int photo_count) {
  std::vector<xmb_item> photos;
  for (int i = 0; i < photo_count; ++i) {
    xmb_item photo = make_item(
        xmb_item_kind::photo, "P" + std::to_string(i),
        art_icon("romfs:/covers/cover_" + std::to_string(i % 8) + ".png"));
    photo.sub = "2024-01-01\n10:00";
    photos.push_back(std::move(photo));
  }
  std::vector<xmb_item> items;
  items.push_back(make_item(xmb_item_kind::drill, "Album",
                            folder_icon(item_kind::photo), std::move(photos)));
  return make_column("photo", "Photo", sys_icon("tex_photo.png"),
                     std::move(items));
}

void test_grid() {
  xmb_navigator navigator(std::vector<xmb_column>{make_photo_album_column(30)});
  check("grid: drill album", navigator.drill_selected());

  view_options options = make_options();
  options.art_size_of = [](const view_icon&) { return art_size{400.0, 300.0}; };
  const xmb_view_scene scene = build_view_scene(navigator, options);
  const xmb_frame_layout frame = layout_of(navigator);

  check("grid: scene flags", scene.grid && scene.drilled && !scene.panel);
  check("grid: frame has grid cells", frame.grid && frame.grid_cells.size() == 30);

  // Every visible cell has an icon fitted into its box. With rows |r| <= 4
  // visible, the 6th row of 30 photos is outside the visible window.
  bool all_match = true;
  int visible_count = 0;
  bool hidden_skipped = true;
  for (const grid_cell_placement& cell : frame.grid_cells) {
    const view_icon_draw* draw =
        find_icon(scene, view_element::grid_cell, cell.index);
    if (!cell.visible) {
      if (draw != nullptr) hidden_skipped = false;
      continue;
    }
    ++visible_count;
    if (draw == nullptr) {
      all_match = false;
      continue;
    }
    const grid_art_fit fit =
        fit_grid_art(400.0, 300.0, cell.selected, kW, kH);
    if (!approx(draw->center_x, cell.x) ||
        !approx(draw->center_y, cell.y) ||
        !approx(draw->width, fit.art_w) ||
        !approx(draw->height, fit.art_h) ||
        !approx(draw->alpha, 1.0) || draw->z != cell.z ||
        !draw->draw_texture || draw->frame_backdrop ||
        draw->icon.resource !=
            "romfs:/covers/cover_" + std::to_string(cell.index % 8) + ".png") {
      all_match = false;
    }
  }
  check("grid: visible cells drawn and fitted",
        all_match && hidden_skipped &&
            count_icons(scene, view_element::grid_cell) == visible_count &&
            visible_count == 25,
        std::to_string(count_icons(scene, view_element::grid_cell)) + " vs " +
            std::to_string(visible_count));

  const grid_cell_placement& cell0 = frame.grid_cells[0];
  const grid_art_fit fit0 = fit_grid_art(400.0, 300.0, true, kW, kH);
  check("grid: selected art fit values",
        approx(fit0.box_w, 255.0) && approx(fit0.box_h, 190.0) &&
            approx(fit0.art_w, 400.0 * 190.0 / 300.0) &&
            approx(fit0.art_h, 190.0) &&
            approx(fit0.frame_w, fit0.art_w + 2.0 * 7.02) &&
            approx(fit0.frame_h, 190.0 + 2.0 * 7.02));
  const view_icon_draw* sel_icon =
      find_icon(scene, view_element::grid_cell, 0);
  check("grid: selected cell icon",
        sel_icon != nullptr && approx(sel_icon->center_x, cell0.x) &&
            approx(sel_icon->center_y, cell0.y) &&
            approx(sel_icon->width, fit0.art_w) &&
            approx(sel_icon->height, fit0.art_h) && sel_icon->z == 5 &&
            sel_icon->icon.resource == "romfs:/covers/cover_0.png");
  const view_icon_draw* other_icon =
      find_icon(scene, view_element::grid_cell, 1);
  const grid_art_fit fit_other =
      fit_grid_art(400.0, 300.0, false, kW, kH);
  check("grid: non-selected cell icon",
        other_icon != nullptr &&
            approx(other_icon->width, fit_other.art_w) &&
            approx(other_icon->height, fit_other.art_h) &&
            approx(other_icon->alpha, 1.0) && other_icon->z == 1 &&
            approx(fit_other.box_w, 207.0) &&
            approx(fit_other.box_h, 155.0));

  // Highlight frame around the selected picture.
  check("grid: selected frame",
        scene.grid_frames.size() == 1 &&
            scene.grid_frames[0].item_index == 0 &&
            approx(scene.grid_frames[0].center_x, cell0.x) &&
            approx(scene.grid_frames[0].center_y, cell0.y) &&
            approx(scene.grid_frames[0].width, fit0.frame_w) &&
            approx(scene.grid_frames[0].height, fit0.frame_h) &&
            approx(scene.grid_frames[0].corner_radius, vh(0.25)));
  const double label_x0 = cell0.x - fit0.box_w / 2.0 + fit0.label_left;
  const double label_top0 =
      cell0.y - fit0.box_h / 2.0 + fit0.label_top;

  const auto grid_titles =
      texts_with_role(scene, view_text_role::grid_title);
  const auto grid_subs = texts_with_role(scene, view_text_role::grid_sub);
  check("grid: only the selected cell has a label",
        grid_titles.size() == 1 && grid_subs.size() == 2,
        std::to_string(grid_titles.size()) + "/" +
            std::to_string(grid_subs.size()));
  if (grid_titles.size() == 1) {
    const view_text_draw* title = grid_titles[0];
    const double title_font = vh(2.2);
    const double title_line = vh(2.6);
    check("grid: selected title",
          title->text == "P0" &&
              approx(title->x, label_x0) &&
              approx(title->baseline, baseline(label_top0, title_line,
                                               title_font)) &&
              approx(title->alpha, 1.0) && title->glow && title->z == 20 &&
              title->item_index == 0 && !title->centered &&
              approx(title->max_width, 0.0),
          describe(title));
    check("grid: title geometry constants",
          approx(label_top0, cell0.y - 95.0 + 95.0 + 95.0 + 7.02 + 4.32),
          num(label_top0));
  }
  if (grid_subs.size() == 2) {
    const double sub_font = vh(1.75);
    const double sub_line = sub_font * 1.32;
    const double sub_top = label_top0 + vh(2.6) - vh(0.37);
    check("grid: sub first line",
          grid_subs[0]->text == "2024-01-01" &&
              approx(grid_subs[0]->x, label_x0) &&
              approx(grid_subs[0]->baseline,
                     baseline(sub_top, sub_line, sub_font)) &&
              approx(grid_subs[0]->alpha, 0.82) && !grid_subs[0]->glow &&
              grid_subs[0]->z == 20 &&
              approx(grid_subs[0]->max_width, vw(49.5)) &&
              grid_subs[0]->item_index == 0,
          describe(grid_subs[0]));
    check("grid: sub second line",
          grid_subs[1]->text == "10:00" &&
              approx(grid_subs[1]->baseline,
                     baseline(sub_top + sub_line, sub_line, sub_font)) &&
              approx(grid_subs[1]->max_width, vw(49.5)));
  }
  check("grid: non-selected cells have no text",
        find_text(scene, view_text_role::grid_title, "P1") == nullptr);

  // Move to the next row (index 5): all 30 cells stay visible, highlight
  // follows the selection.
  check("grid: move down a row", navigator.move_vertical(1));
  {
    const xmb_view_scene s = build_view_scene(navigator, options);
    const xmb_frame_layout f = layout_of(navigator);
    const grid_cell_placement& cell = f.grid_cells[5];
    const grid_art_fit fit = fit_grid_art(400.0, 300.0, true, kW, kH);
    const view_icon_draw* icon = find_icon(s, view_element::grid_cell, 5);
    check("grid row 1: selected cell is 5",
          icon != nullptr && icon->z == 5 &&
              approx(icon->center_x, cell.x) &&
              approx(icon->center_y, cell.y) &&
              approx(icon->width, fit.art_w) &&
              approx(icon->height, fit.art_h));
    check("grid row 1: frame follows",
          s.grid_frames.size() == 1 && s.grid_frames[0].item_index == 5 &&
              approx(s.grid_frames[0].center_x, cell.x) &&
              approx(s.grid_frames[0].center_y, cell.y));
    const view_text_draw* title =
        find_text(s, view_text_role::grid_title, "P5");
    check("grid row 1: label follows", title != nullptr && title->glow &&
                                           title->item_index == 5);
    check("grid row 1: all 30 cells drawn",
          count_icons(s, view_element::grid_cell) == 30);
  }

  // Move to row 5 (index 25): the first row (indices 0..4) is hidden.
  for (int i = 0; i < 4; ++i) {
    if (!navigator.move_vertical(1)) {
      check("grid: move down to row 5", false, "move failed");
      break;
    }
  }
  {
    const xmb_view_scene s = build_view_scene(navigator, options);
    const xmb_frame_layout f = layout_of(navigator);
    int expected_visible = 0;
    for (const grid_cell_placement& cell : f.grid_cells) {
      if (cell.visible) ++expected_visible;
    }
    bool hidden_skipped = true;
    for (int i = 0; i < 5; ++i) {
      if (find_icon(s, view_element::grid_cell, i) != nullptr) {
        hidden_skipped = false;
      }
    }
    check("grid row 5: hidden cells skipped",
          hidden_skipped &&
              count_icons(s, view_element::grid_cell) == expected_visible &&
              expected_visible == 25,
          std::to_string(count_icons(s, view_element::grid_cell)) + " vs " +
              std::to_string(expected_visible));
    const view_icon_draw* icon = find_icon(s, view_element::grid_cell, 25);
    check("grid row 5: selected cell 25",
          icon != nullptr && icon->z == 5 &&
              approx(icon->width,
                     fit_grid_art(400.0, 300.0, true, kW, kH).art_w));
    const view_text_draw* title =
        find_text(s, view_text_role::grid_title, "P25");
    check("grid row 5: label is P25",
          title != nullptr && title->item_index == 25);
    // Paint order: non-selected visible cells ascending, selected last.
    std::vector<int> order;
    for (const view_icon_draw& draw : s.icons) {
      if (draw.element == view_element::grid_cell) order.push_back(draw.index);
    }
    check("grid: cell paint order",
          !order.empty() && order.back() == 25 &&
              std::is_sorted(order.begin(), order.end() - 1));
  }

  // Without an art-size callback the grid falls back to the box size and
  // draws no highlight frame; the label sits under the box.
  {
    xmb_navigator plain(std::vector<xmb_column>{make_photo_album_column(30)});
    check("grid fallback: drill", plain.drill_selected());
    const xmb_view_scene s = build_view_scene(plain, make_options());
    const xmb_frame_layout f = layout_of(plain);
    const grid_cell_placement& cell = f.grid_cells[0];
    const view_icon_draw* icon = find_icon(s, view_element::grid_cell, 0);
    check("grid fallback: icon uses box size",
          icon != nullptr && approx(icon->width, 255.0) &&
              approx(icon->height, 190.0) &&
              approx(icon->center_x, cell.x) &&
              approx(icon->center_y, cell.y));
    check("grid fallback: no frame", s.grid_frames.empty());
    const view_text_draw* title =
        find_text(s, view_text_role::grid_title, "P0");
    const double fallback_top = cell.y + cell.box_h / 2.0 + vh(0.4);
    check("grid fallback: label under the box",
          title != nullptr &&
              approx(title->x, cell.x - cell.box_w / 2.0) &&
              approx(title->baseline,
                     baseline(fallback_top, vh(2.6), vh(2.2))),
          describe(title));
  }

  // Panel on a photo cell replaces the grid label.
  {
    std::vector<xmb_item> photos;
    xmb_item first = make_item(xmb_item_kind::photo, "P0",
                               art_icon("romfs:/covers/cover_0.png"));
    first.sub = "desc";
    first.background = "bg.png";
    photos.push_back(std::move(first));
    photos.push_back(make_item(xmb_item_kind::photo, "P1",
                               art_icon("romfs:/covers/cover_1.png")));
    std::vector<xmb_item> items;
    items.push_back(make_item(xmb_item_kind::drill, "Album",
                              folder_icon(item_kind::photo),
                              std::move(photos)));
    std::vector<xmb_column> cols;
    cols.push_back(make_column("photo", "Photo", sys_icon("tex_photo.png"),
                               std::move(items)));
    xmb_navigator nav(std::move(cols));
    check("grid panel: drill", nav.drill_selected());
    view_options opts = make_options();
    opts.art_size_of = [](const view_icon&) { return art_size{400.0, 300.0}; };
    const xmb_view_scene s = build_view_scene(nav, opts);
    check("grid panel: panel shown and labels hidden",
          s.panel && count_role(s, view_text_role::grid_title) == 0 &&
              count_role(s, view_text_role::grid_sub) == 0 &&
              find_text(s, view_text_role::panel_title, "P0") != nullptr &&
              find_text(s, view_text_role::panel_body, "desc") != nullptr);
    check("grid panel: frame still drawn", s.grid_frames.size() == 1);
    check("grid panel: both cells drawn",
          count_icons(s, view_element::grid_cell) == 2);
  }
}

// ---------------------------------------------------- content-info panel

void test_panel() {
  std::vector<xmb_item> items;
  {
    xmb_item store = make_item(xmb_item_kind::action, "PlayStation Store",
                               sys_icon("store.png"));
    store.sub = "Line 1\n\nLine 3\n";
    store.background = "bg.png";
    items.push_back(std::move(store));
  }
  {
    xmb_item other = make_item(xmb_item_kind::action, "Other Item",
                               sys_icon("tex_photo.png"));
    other.sub = "Some sub";
    other.pre = "PRE";
    items.push_back(std::move(other));
  }
  std::vector<xmb_column> cols;
  cols.push_back(make_column("network", "Network", sys_icon("tex_psn.png"),
                             std::move(items)));
  xmb_navigator navigator(std::move(cols));
  const xmb_view_scene scene = build_view_scene(navigator, make_options());
  const xmb_frame_layout frame = layout_of(navigator);

  check("panel: scene panel flag", scene.panel);
  check("panel: item labels hidden, categories kept",
        count_role(scene, view_text_role::item_title) == 0 &&
            count_role(scene, view_text_role::item_sub) == 0 &&
            count_role(scene, view_text_role::item_pre) == 0 &&
            find_text(scene, view_text_role::category, "Network") != nullptr);
  const view_panel_geometry& panel = scene.panel_geometry;
  check("panel: anchor position",
        approx(panel.left, frame.detail_panel.x) &&
            approx(panel.top, frame.detail_panel.y),
        num(panel.left) + "," + num(panel.top));
  const double width = vw(52.34);
  const double pad_top = vh(2.7);
  const double pad_bottom = vh(2.96);
  const double pad_left = vw(2.4);
  const double pad_right = vw(1.9);
  const double title_line = vh(4.9);
  const double body_margin = vh(4.26);
  const double body_line = vh(3.15);
  const int body_lines = 3;  // "Line 1", "", "Line 3" (trailing break dropped)
  const double title_top = panel.top + pad_top + vh(0.5);
  const double body_top = panel.top + pad_top + title_line + body_margin;
  const double height =
      pad_top + title_line + body_margin + body_lines * body_line + pad_bottom;
  check("panel: geometry",
        approx(panel.width, width) && approx(panel.pad_top, pad_top) &&
            approx(panel.pad_bottom, pad_bottom) &&
            approx(panel.pad_left, pad_left) &&
            approx(panel.pad_right, pad_right) &&
            approx(panel.title_top, title_top) &&
            approx(panel.body_top, body_top) &&
            approx(panel.height, height),
        "h=" + num(panel.height) + " expected=" + num(height));

  const double text_x = panel.left + pad_left;
  const view_text_draw* title =
      find_text(scene, view_text_role::panel_title, "PlayStation Store");
  check("panel: title present", title != nullptr);
  if (title != nullptr) {
    check("panel: title geometry",
          approx(title->x, text_x) &&
              approx(title->baseline,
                     baseline(title_top, title_line, vh(3.88))) &&
              approx(title->alpha, 1.0) && !title->glow && title->z == 30 &&
              title->item_index == 0 && !title->centered &&
              approx(title->max_width, 0.0),
          describe(title));
  }
  const auto bodies = texts_with_role(scene, view_text_role::panel_body);
  check("panel: body lines", bodies.size() == 2,
        std::to_string(bodies.size()));
  if (bodies.size() == 2) {
    const double body_font = vh(2.25);
    check("panel: first body line",
          bodies[0]->text == "Line 1" && approx(bodies[0]->x, text_x) &&
              approx(bodies[0]->baseline,
                     baseline(body_top, body_line, body_font)) &&
              approx(bodies[0]->alpha, 1.0) && !bodies[0]->glow &&
              bodies[0]->z == 30 && bodies[0]->item_index == 0 &&
              approx(bodies[0]->max_width, width - pad_left - pad_right),
          describe(bodies[0]));
    check("panel: third source line skips the empty second line",
          bodies[1]->text == "Line 3" && approx(bodies[1]->x, text_x) &&
              approx(bodies[1]->baseline,
                     baseline(body_top + 2.0 * body_line, body_line,
                              body_font)),
          describe(bodies[1]));
  }
  check("panel: no empty body draw",
        find_text(scene, view_text_role::panel_body, "") == nullptr);

  // A game keeps its labels even with background + sub.
  {
    std::vector<xmb_item> game_items;
    xmb_item game = make_item(xmb_item_kind::game, "Game Panel",
                              art_icon("romfs:/covers/cover_0.png"));
    game.sub = "Version 1";
    game.background = "bg.png";
    game_items.push_back(std::move(game));
    std::vector<xmb_column> game_cols;
    game_cols.push_back(make_column("game", "Game", sys_icon("tex_game.png"),
                                    std::move(game_items)));
    xmb_navigator game_nav(std::move(game_cols));
    const xmb_view_scene s = build_view_scene(game_nav, make_options());
    const view_text_draw* gtitle =
        find_text(s, view_text_role::item_title, "Game Panel");
    const view_text_draw* gsub =
        find_text(s, view_text_role::item_sub, "Version 1");
    check("panel: game does not open a panel",
          !s.panel && count_role(s, view_text_role::panel_title) == 0 &&
              count_role(s, view_text_role::panel_body) == 0);
    check("panel: game labels drawn", gtitle != nullptr && gtitle->glow &&
                                          gsub != nullptr &&
                                          approx(gsub->alpha, 0.82));
  }

  // Action with background but no sub: no panel, labels drawn.
  {
    std::vector<xmb_item> action_items;
    xmb_item action = make_item(xmb_item_kind::action, "No Sub",
                                sys_icon("store.png"));
    action.background = "bg.png";
    action_items.push_back(std::move(action));
    std::vector<xmb_column> action_cols;
    action_cols.push_back(make_column("network", "Network",
                                      sys_icon("tex_psn.png"),
                                      std::move(action_items)));
    xmb_navigator action_nav(std::move(action_cols));
    const xmb_view_scene s = build_view_scene(action_nav, make_options());
    check("panel: background without sub keeps labels",
          !s.panel && find_text(s, view_text_role::item_title, "No Sub") !=
                          nullptr);
  }

  // 720p scaling of the panel.
  {
    std::vector<xmb_item> scaled_items;
    xmb_item store = make_item(xmb_item_kind::action, "Store",
                               sys_icon("store.png"));
    store.sub = "A\nB";
    store.background = "bg.png";
    scaled_items.push_back(std::move(store));
    std::vector<xmb_column> scaled_cols;
    scaled_cols.push_back(make_column("network", "Network",
                                      sys_icon("tex_psn.png"),
                                      std::move(scaled_items)));
    xmb_navigator scaled_nav(std::move(scaled_cols));
    const xmb_view_scene s =
        build_view_scene(scaled_nav, make_options(1280.0, 720.0));
    const xmb_frame_layout f = layout_of(scaled_nav, 1280.0, 720.0);
    const double w720 = vw(52.34, 1280.0);
    check("panel 720p: geometry scales with height and width",
          s.panel && approx(s.panel_geometry.left, f.detail_panel.x) &&
              approx(s.panel_geometry.top, f.detail_panel.y) &&
              approx(s.panel_geometry.width, w720) &&
              approx(s.panel_geometry.pad_top, vh(2.7, 720.0)) &&
              approx(s.panel_geometry.height,
                     vh(2.7 + 4.9 + 4.26 + 2.0 * 3.15 + 2.96, 720.0)),
          num(s.panel_geometry.width) + " vs " + num(w720));
    const auto scaled_bodies =
        texts_with_role(s, view_text_role::panel_body);
    check("panel 720p: body clip width scales",
          scaled_bodies.size() == 2 &&
              approx(scaled_bodies[0]->max_width,
                     w720 - vw(2.4, 1280.0) - vw(1.9, 1280.0)));
  }
}

// ---------------------------------------------------------- scaling / empty

void test_scaling_720p() {
  std::vector<xmb_item> items;
  xmb_item game = make_item(xmb_item_kind::game, "A",
                            art_icon("romfs:/covers/cover_0.png"));
  game.pre = "P";
  game.sub = "S";
  items.push_back(std::move(game));
  std::vector<xmb_column> cols;
  cols.push_back(make_column("game", "Game", sys_icon("tex_game.png"),
                             std::move(items)));
  xmb_navigator navigator(std::move(cols));
  constexpr double w = 1280.0;
  constexpr double h = 720.0;
  const xmb_view_scene scene = build_view_scene(navigator, make_options(w, h));
  const xmb_frame_layout frame = layout_of(navigator, w, h);
  const item_placement& slot = frame.items[0];

  check("720p: scene size and scale",
        approx(scene.width, w) && approx(scene.height, h) &&
            approx(scene.scale, h / 1080.0));
  const view_icon_draw* cat = find_icon(scene, view_element::category, 0);
  check("720p: category icon height-scaled",
        cat != nullptr && approx(cat->width, vh(16.51, h)) &&
            approx(cat->height, vh(16.51, h)) && approx(cat->alpha, 0.9));
  const view_icon_draw* icon = find_icon(scene, view_element::item, 0);
  check("720p: selected game icon width-scaled and 16:9",
        icon != nullptr && approx(icon->width, vw(16.56, w)) &&
            approx(icon->height, vw(16.56, w) * 9.0 / 16.0));
  const double label_top = slot.y + vh(-1.47, h);
  const view_text_draw* title =
      find_text(scene, view_text_role::item_title, "A");
  check("720p: selected title geometry",
        title != nullptr && approx(title->x, slot.x + vw(10.21, w)) &&
            approx(title->baseline,
                   baseline(label_top, vh(3.6, h), vh(2.95, h))) &&
            title->glow,
        describe(title));
  const view_text_draw* pre = find_text(scene, view_text_role::item_pre, "P");
  const double pre_font = vh(1.86, h);
  const double pre_line = pre_font * 1.3;
  check("720p: pre line geometry",
        pre != nullptr && approx(pre->x, slot.x + vw(10.21, w)) &&
            approx(pre->baseline,
                   baseline(label_top + vh(0.5, h) - pre_line, pre_line,
                            pre_font)),
        describe(pre));
  const view_text_draw* sub = find_text(scene, view_text_role::item_sub, "S");
  const double sub_font = vh(1.86, h);
  const double sub_line = sub_font * 1.32;
  check("720p: sub line geometry",
        sub != nullptr &&
            approx(sub->baseline,
                   baseline(label_top + vh(3.6, h) - vh(0.37, h), sub_line,
                            sub_font)) &&
            approx(sub->max_width, vw(49.5, w)),
        describe(sub));
}

void test_empty_and_defaults() {
  {
    xmb_navigator empty;
    const xmb_view_scene s = build_view_scene(empty, make_options());
    check("empty navigator: blank scene",
          s.category_id.empty() && s.icons.empty() && s.texts.empty() &&
              s.arrows.empty() && s.grid_frames.empty() && !s.panel);
  }
  {
    std::vector<xmb_column> cols;
    cols.push_back(make_column("empty", "Empty", sys_icon("tex_game.png")));
    xmb_navigator nav(std::move(cols));
    const xmb_view_scene s = build_view_scene(nav, make_options());
    check("empty column: category only",
          s.category_id == "empty" &&
              count_icons(s, view_element::category) == 1 &&
              count_role(s, view_text_role::category) == 1 &&
              count_role(s, view_text_role::item_title) == 0 && !s.panel);
  }
  {
    xmb_navigator empty;
    view_options options;
    options.width = 0.0;
    options.height = -5.0;
    const xmb_view_scene s = build_view_scene(empty, options);
    check("view options: non-positive size falls back to 1080p",
          approx(s.width, 1920.0) && approx(s.height, 1080.0) &&
              approx(s.scale, 1.0));
  }
}

}  // namespace

int main() {
  test_icon_resources();
  test_view_shows_panel();
  test_category_row();
  test_flat_rows_and_icons();
  test_selected_icon_variants();
  test_drill_anchor_ghost();
  test_grid();
  test_panel();
  test_scaling_720p();
  test_empty_and_defaults();
  return g_failures == 0 ? 0 : 1;
}
