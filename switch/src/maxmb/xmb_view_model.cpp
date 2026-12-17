#include "maxmb/xmb_view_model.hpp"

#include <array>
#include <cmath>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace maxmb {
namespace {

// ---------------------------------------------------------------- metrics

// Text baseline inside a CSS line box. Play-Regular (romfs:/fonts) declares
// typo metrics with USE_TYPO_METRICS: ascent 937, descent 220, line gap 0 on a
// 1000 unit em (1.157 em content box). Centring that box in the line height
// puts the baseline at line_top + line_height / 2 + (0.937 - 1.157 / 2) em =
// line_top + line_height / 2 + 0.3585 em; 0.35 em is the rounded shift.
constexpr double kBaselineShift = 0.35;

constexpr double kLabelVw = 6.04;
constexpr double kLabelVwGameSelected = 10.21;
constexpr double kLabelVwFmusic = 5.83;
constexpr double kLabelVhTop = -0.5 * 3.6 + 0.33;  // .item-label translateY

constexpr double kTitleFontVh = 2.95;
constexpr double kTitleLineVh = 3.6;
constexpr double kPreFontVh = 1.86;
constexpr double kPreLineFactor = 1.3;
constexpr double kPreBottomVh = 0.5;  // .il-pre margin-bottom: -0.5vh
constexpr double kSubFontVh = 1.86;
constexpr double kVsubFontVh = 1.8;
constexpr double kSubLineFactor = 1.32;
constexpr double kSubMarginVh = 0.37;
constexpr double kVsubMarginVh = 0.3;
constexpr double kBodyMaxVw = 49.5;

constexpr double kCardTitleFontVh = 2.2;
constexpr double kCardTitleLineVh = 2.6;
constexpr double kCardSubFontVh = 1.75;
constexpr double kGridFrameRadiusVh = 0.25;

constexpr double kJumpScaleVh = 2.04;
constexpr double kJumpScaleLineVh = 1.95;
constexpr double kJumpScaleTopVh = 5.66;

constexpr double kPanelWidthVw = 52.34;
constexpr double kPanelPadTopVh = 2.7;
constexpr double kPanelPadBottomVh = 2.96;
constexpr double kPanelPadLeftVw = 2.4;
constexpr double kPanelPadRightVw = 1.9;
constexpr double kPanelTitleFontVh = 3.88;
constexpr double kPanelTitleLineVh = 4.9;
constexpr double kPanelTitleShiftVh = 0.5;
constexpr double kPanelBodyFontVh = 2.25;
constexpr double kPanelBodyLineVh = 3.15;
constexpr double kPanelBodyMarginVh = 4.26;

// Paint layers recorded in the display list's `z` fields. The renderer walks
// the vectors in the order the builder fills them; `z` names the CSS layer.
constexpr int kIconLayer = 1;
constexpr int kSelectedIconLayer = 5;
constexpr int kArrowLayer = 2;
constexpr int kGridFrameLayer = 3;
constexpr int kLabelLayer = 10;
constexpr int kSelectedLabelLayer = 20;
constexpr int kPanelLayer = 30;

[[nodiscard]] double vw(double value, double width) noexcept {
  return value * width / 100.0;
}

[[nodiscard]] double vh(double value, double height) noexcept {
  return value * height / 100.0;
}

[[nodiscard]] double line_baseline(double line_top, double line_height,
                                   double font_size) noexcept {
  return line_top + line_height * 0.5 + font_size * kBaselineShift;
}

// `white-space: nowrap` collapses line breaks into spaces.
[[nodiscard]] std::string single_line(std::string_view text) {
  std::string out;
  out.reserve(text.size());
  for (const char c : text) {
    if (c == '\r') continue;
    out.push_back(c == '\n' || c == '\t' ? ' ' : c);
  }
  return out;
}

// `white-space: pre-line` keeps every line box; a trailing line break at the
// end of the block does not add an extra box (CSS text processing).
[[nodiscard]] std::vector<std::string_view> split_lines(std::string_view text) {
  std::vector<std::string_view> lines;
  std::size_t start = 0;
  while (true) {
    const std::size_t pos = text.find('\n', start);
    std::string_view line =
        text.substr(start, pos == std::string_view::npos ? pos : pos - start);
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    lines.push_back(line);
    if (pos == std::string_view::npos) break;
    start = pos + 1;
  }
  while (lines.size() > 1 && lines.back().empty()) lines.pop_back();
  return lines;
}

// -------------------------------------------------------------- icon table

struct sys_icon_entry {
  std::string_view name;
  std::string_view resource;
};

constexpr std::string_view kCategoryIcons = "romfs:/icons/categories/";
constexpr std::string_view kItemIcons = "romfs:/icons/items/";
constexpr std::string_view kPs3Icons = "romfs:/icons/ps3/";

// MaXMB `sys:<name>` names used by the model mapped onto the repository's own
// MIT-licensed romfs icons (PS3 Icons + Sounds Pack). MaXMB's bundled icon set
// is not copied (see THIRD_PARTY_NOTICES.md).
constexpr std::array<sys_icon_entry, 31> kSysIcons{{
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
}};

// ------------------------------------------------------------ icon geometry

struct icon_geometry {
  bool draw = false;
  bool draw_texture = true;
  bool frame_backdrop = false;
  double width = 0.0;
  double height = 0.0;
  double corner_radius = 0.0;
};

[[nodiscard]] bool icon_has_resource(const view_icon& icon) noexcept {
  return icon.kind != view_icon_kind::none && !icon.resource.empty();
}

// One item's icon box for the selected / normal state (CSS sizes). `scale`
// lets the ghost caller apply the 0.75 transform to the whole shape.
[[nodiscard]] icon_geometry icon_geometry_for(const xmb_item& item,
                                              const view_icon& icon,
                                              bool selected, double width,
                                              double height) {
  icon_geometry geom;
  const bool game_art =
      item.kind == xmb_item_kind::game || item.icon.game_art;
  if (game_art) {
    if (item.icon.art_class == "yt-art") {
      geom.width = vw(selected ? 9.0 : 7.3, width);
      geom.height = geom.width * 239.0 / 600.0;
    } else {
      geom.width = vw(selected ? 16.56 : 7.5, width);
      geom.height = geom.width * 9.0 / 16.0;
    }
    const bool has_art = icon.kind == view_icon_kind::art && icon_has_resource(icon);
    geom.draw = has_art || item.kind == xmb_item_kind::game;
    geom.draw_texture = has_art;
    geom.frame_backdrop = !has_art && item.kind == xmb_item_kind::game;
    return geom;
  }
  switch (icon.kind) {
    case view_icon_kind::none:
      return geom;
    case view_icon_kind::folder: {
      if (selected) {
        geom.height = vh(16.0, height);
        geom.width = icon.folder == item_kind::music  ? geom.height
                     : icon.folder == item_kind::photo ? vh(21.3, height)
                                                       : vh(28.2, height);
      } else {
        geom.height = vh(8.6, height);
        geom.width = icon.folder == item_kind::music  ? geom.height
                     : icon.folder == item_kind::photo ? vh(11.45, height)
                                                       : vh(15.17, height);
      }
      geom.draw = true;
      return geom;
    }
    case view_icon_kind::avatar:
      geom.width = geom.height = vh(selected ? 10.4 : 4.45, height);
      geom.corner_radius = vh(selected ? 1.1 : 0.5, height);
      geom.draw = true;
      return geom;
    case view_icon_kind::art:
      if (item.kind == xmb_item_kind::video) {
        geom.width = vw(selected ? 19.11 : 7.29, width);
        geom.height = geom.width * 211.0 / 367.0;
      } else if (item.kind == xmb_item_kind::music) {
        geom.width = geom.height = vh(selected ? 17.96 : 7.6, height);
      } else {
        geom.width = geom.height = vh(selected ? 13.3 : 6.6, height);
      }
      geom.draw = icon_has_resource(icon);
      geom.draw_texture = geom.draw;
      return geom;
    case view_icon_kind::glyph:
    case view_icon_kind::custom:
      geom.width = geom.height = vh(selected ? 16.64 : 7.7, height);
      geom.draw = true;
      return geom;
  }
  return geom;
}

// -------------------------------------------------------------------- text

void add_category_labels(xmb_view_scene& scene, const xmb_column& column,
                         const category_placement& slot, double height) {
  const std::string& label =
      column.cat_label.empty() ? column.label : column.cat_label;
  if (label.empty()) return;
  const double font = vh(kJumpScaleVh, height);
  const double line = vh(kJumpScaleLineVh, height);
  double top = slot.y + vh(kJumpScaleTopVh, height);
  for (const std::string_view part : split_lines(label)) {
    std::string clean = single_line(part);
    if (!clean.empty()) {
      view_text_draw draw;
      draw.role = view_text_role::category;
      draw.text = std::move(clean);
      draw.x = slot.x;
      draw.baseline = line_baseline(top, line, font);
      draw.alpha = 1.0;
      draw.max_width = 0.0;
      draw.centered = true;
      draw.glow = false;
      draw.z = kLabelLayer;
      draw.item_index = -1;
      scene.texts.push_back(std::move(draw));
    }
    top += line;
  }
}

// Label margin-left (.item-label and its il-game / il-video / il-fmusic
// overrides).
[[nodiscard]] double label_margin(const xmb_item& item, bool selected,
                                  double width) noexcept {
  const bool music_folder = item.icon.type == icon_ref::kind::folder &&
                            item.icon.folder == item_kind::music;
  if (music_folder) return vw(kLabelVwFmusic, width);
  const bool game_label = item.kind == xmb_item_kind::game ||
                          (item.icon.game_art && !item.icon.plain_label);
  const bool video_thumb =
      item.kind == xmb_item_kind::video && item.icon.type == icon_ref::kind::art;
  if (selected && (game_label || video_thumb)) {
    return vw(kLabelVwGameSelected, width);
  }
  return vw(kLabelVw, width);
}

// Flat row label. `selected` picks the selected-row rules (d-sub, il-pre,
// glow, 10.21vw for game / video art). Non-selected rows also reach here for
// the user content rows; hidden game labels are filtered by the caller.
void add_flat_labels(std::vector<view_text_draw>& out, const xmb_item& item,
                     double x, double y, bool selected, double item_alpha,
                     int index, int z, double width, double height) {
  const double left = x + label_margin(item, selected, width);
  const double label_top = y + vh(kLabelVhTop, height);
  const double title_font = vh(kTitleFontVh, height);
  const double title_line = vh(kTitleLineVh, height);
  const double title_bottom = label_top + title_line;

  if (!selected) {
    std::string title = single_line(item.title);
    if (!title.empty()) {
      view_text_draw draw;
      draw.role = view_text_role::item_title;
      draw.text = std::move(title);
      draw.x = left;
      draw.baseline = line_baseline(label_top, title_line, title_font);
      draw.alpha = item_alpha;
      draw.max_width = 0.0;
      draw.centered = false;
      draw.glow = false;
      draw.z = z;
      draw.item_index = index;
      out.push_back(std::move(draw));
    }

    // restingBody(): userSub, video sub, folder count line.
    std::string body;
    double font = 0.0;
    double line = 0.0;
    double offset = 0.0;
    double alpha = 1.0;
    if (item.user_sub && !item.sub.empty()) {
      font = vh(kSubFontVh, height);
      line = font * kSubLineFactor;
      offset = vh(kSubMarginVh, height);
      body = single_line(item.sub);
    } else if (item.kind == xmb_item_kind::video && !item.sub.empty()) {
      font = vh(kVsubFontVh, height);
      line = font * kSubLineFactor;
      offset = vh(kVsubMarginVh, height);
      alpha = 0.95;
      body = single_line(item.sub);
    } else if (item.icon.type == icon_ref::kind::folder && !item.sub.empty()) {
      font = vh(kSubFontVh, height);
      line = font * kSubLineFactor;
      offset = vh(kSubMarginVh, height);
      body = single_line(item.sub);
    }
    if (!body.empty()) {
      view_text_draw draw;
      draw.role = view_text_role::item_sub;
      draw.text = std::move(body);
      draw.x = left;
      draw.baseline = line_baseline(title_bottom - offset, line, font);
      draw.alpha = item_alpha * alpha;
      draw.max_width = vw(kBodyMaxVw, width);
      draw.centered = false;
      draw.glow = false;
      draw.z = z;
      draw.item_index = index;
      out.push_back(std::move(draw));
    }
    return;
  }

  // .il-pre: selected rows only, positioned above the title block.
  std::string pre = single_line(item.pre);
  if (!pre.empty()) {
    const double pre_font = vh(kPreFontVh, height);
    const double pre_line = pre_font * kPreLineFactor;
    const double pre_bottom = label_top + vh(kPreBottomVh, height);
    view_text_draw draw;
    draw.role = view_text_role::item_pre;
    draw.text = std::move(pre);
    draw.x = left;
    draw.baseline = line_baseline(pre_bottom - pre_line, pre_line, pre_font);
    draw.alpha = 1.0;
    draw.max_width = 0.0;
    draw.centered = false;
    draw.glow = false;
    draw.z = z;
    draw.item_index = index;
    out.push_back(std::move(draw));
  }

  std::string title = single_line(item.title);
  if (!title.empty()) {
    view_text_draw draw;
    draw.role = view_text_role::item_title;
    draw.text = std::move(title);
    draw.x = left;
    draw.baseline = line_baseline(label_top, title_line, title_font);
    draw.alpha = 1.0;
    draw.max_width = 0.0;
    draw.centered = false;
    draw.glow = true;
    draw.z = z;
    draw.item_index = index;
    out.push_back(std::move(draw));
  }

  // Selected row: d-sub replaces the resting body when the sub line is set.
  if (!item.sub.empty()) {
    const double sub_font = vh(kSubFontVh, height);
    const double sub_line = sub_font * kSubLineFactor;
    const double sub_top = title_bottom - vh(kSubMarginVh, height);
    double top = sub_top;
    for (const std::string_view part : split_lines(item.sub)) {
      if (!part.empty()) {
        view_text_draw draw;
        draw.role = view_text_role::item_sub;
        draw.text = std::string(part);
        draw.x = left;
        draw.baseline = line_baseline(top, sub_line, sub_font);
        draw.alpha = 0.82;
        draw.max_width = vw(kBodyMaxVw, width);
        draw.centered = false;
        draw.glow = false;
        draw.z = z;
        draw.item_index = index;
        out.push_back(std::move(draw));
      }
      top += sub_line;
    }
  }
}

void add_grid_labels(std::vector<view_text_draw>& out, const xmb_item& item,
                     double left, double top, int index, double width,
                     double height) {
  const double title_font = vh(kCardTitleFontVh, height);
  const double title_line = vh(kCardTitleLineVh, height);
  std::string title = single_line(item.title);
  if (!title.empty()) {
    view_text_draw draw;
    draw.role = view_text_role::grid_title;
    draw.text = std::move(title);
    draw.x = left;
    draw.baseline = line_baseline(top, title_line, title_font);
    draw.alpha = 1.0;
    draw.max_width = 0.0;
    draw.centered = false;
    draw.glow = true;
    draw.z = kSelectedLabelLayer;
    draw.item_index = index;
    out.push_back(std::move(draw));
  }
  if (!item.sub.empty()) {
    const double sub_font = vh(kCardSubFontVh, height);
    const double sub_line = sub_font * kSubLineFactor;
    double line_top = top + title_line - vh(kSubMarginVh, height);
    for (const std::string_view part : split_lines(item.sub)) {
      if (!part.empty()) {
        view_text_draw draw;
        draw.role = view_text_role::grid_sub;
        draw.text = std::string(part);
        draw.x = left;
        draw.baseline = line_baseline(line_top, sub_line, sub_font);
        draw.alpha = 0.82;
        draw.max_width = vw(kBodyMaxVw, width);
        draw.centered = false;
        draw.glow = false;
        draw.z = kSelectedLabelLayer;
        draw.item_index = index;
        out.push_back(std::move(draw));
      }
      line_top += sub_line;
    }
  }
}

// Content-information rectangle (.item-detail.d-panel): geometry plus title
// and one body draw per source line.
void add_panel(xmb_view_scene& scene, const xmb_point& anchor,
               const xmb_item& item, int index, double width, double height) {
  const std::vector<std::string_view> lines = split_lines(item.sub);

  view_panel_geometry panel;
  panel.left = anchor.x;
  panel.top = anchor.y;
  panel.width = vw(kPanelWidthVw, width);
  panel.pad_top = vh(kPanelPadTopVh, height);
  panel.pad_bottom = vh(kPanelPadBottomVh, height);
  panel.pad_left = vw(kPanelPadLeftVw, width);
  panel.pad_right = vw(kPanelPadRightVw, width);
  const double title_line = vh(kPanelTitleLineVh, height);
  const double body_margin = vh(kPanelBodyMarginVh, height);
  const double body_line = vh(kPanelBodyLineVh, height);
  panel.title_top = panel.top + panel.pad_top + vh(kPanelTitleShiftVh, height);
  panel.body_top = panel.top + panel.pad_top + title_line + body_margin;
  panel.height = panel.pad_top + title_line + body_margin +
                 static_cast<double>(lines.size()) * body_line +
                 panel.pad_bottom;
  scene.panel_geometry = panel;
  scene.panel = true;

  const double x = panel.left + panel.pad_left;
  std::string title = single_line(item.title);
  if (!title.empty()) {
    view_text_draw draw;
    draw.role = view_text_role::panel_title;
    draw.text = std::move(title);
    draw.x = x;
    draw.baseline = line_baseline(panel.title_top, title_line,
                                  vh(kPanelTitleFontVh, height));
    draw.alpha = 1.0;
    draw.max_width = 0.0;
    draw.centered = false;
    draw.glow = false;
    draw.z = kPanelLayer;
    draw.item_index = index;
    scene.texts.push_back(std::move(draw));
  }

  const double content_width = panel.width - panel.pad_left - panel.pad_right;
  const double body_font = vh(kPanelBodyFontVh, height);
  double top = panel.body_top;
  for (const std::string_view part : lines) {
    if (!part.empty()) {
      view_text_draw draw;
      draw.role = view_text_role::panel_body;
      draw.text = std::string(part);
      draw.x = x;
      draw.baseline = line_baseline(top, body_line, body_font);
      draw.alpha = 1.0;
      draw.max_width = content_width > 0.0 ? content_width : 0.0;
      draw.centered = false;
      draw.glow = false;
      draw.z = kPanelLayer;
      draw.item_index = index;
      scene.texts.push_back(std::move(draw));
    }
    top += body_line;
  }
}

}  // namespace

// ------------------------------------------------------------ public helpers

std::string_view default_view_icon_resource() noexcept {
  return "romfs:/icons/ps3/default.png";
}

std::string_view folder_view_icon_resource() noexcept {
  return "romfs:/icons/icon_files_folder.png";
}

std::string_view default_avatar_resource() noexcept {
  return "romfs:/icons/categories/icon_category_users.png";
}

std::string_view back_arrow_resource() noexcept {
  return "romfs:/icons/buttons/icon_button_default_left.png";
}

std::string_view sys_icon_resource(std::string_view name) noexcept {
  const std::size_t slash = name.find_last_of("/\\");
  if (slash != std::string_view::npos) name.remove_prefix(slash + 1);
  if (name.size() > 4 && name.substr(name.size() - 4) == ".png") {
    name.remove_suffix(4);
  }
  for (const sys_icon_entry& entry : kSysIcons) {
    if (entry.name == name) return entry.resource;
  }
  return default_view_icon_resource();
}

view_icon resolve_view_icon(const icon_ref& icon) {
  view_icon out;
  switch (icon.type) {
    case icon_ref::kind::none:
      out.kind = view_icon_kind::none;
      break;
    case icon_ref::kind::sys:
      out.kind = view_icon_kind::glyph;
      out.resource = std::string(sys_icon_resource(icon.path));
      break;
    case icon_ref::kind::art:
      out.kind = view_icon_kind::art;
      if (!icon.no_icon) {
        out.resource = !icon.path.empty() ? icon.path : icon.full;
      }
      break;
    case icon_ref::kind::folder:
      out.kind = view_icon_kind::folder;
      out.folder = icon.folder;
      out.resource = std::string(folder_view_icon_resource());
      break;
    case icon_ref::kind::avatar:
      out.kind = view_icon_kind::avatar;
      out.resource = icon.path.empty() ? std::string(default_avatar_resource())
                                       : icon.path;
      break;
    case icon_ref::kind::custom:
      out.kind = view_icon_kind::custom;
      out.resource = icon.path.empty() ? std::string(default_view_icon_resource())
                                       : icon.path;
      break;
  }
  return out;
}

bool view_shows_panel(const xmb_item& item) noexcept {
  return !item.background.empty() && item.kind != xmb_item_kind::game &&
         !item.sub.empty();
}

xmb_view_scene build_view_scene(const xmb_navigator& navigator,
                                const view_options& options) {
  const double width = options.width > 0.0 ? options.width : 1920.0;
  const double height = options.height > 0.0 ? options.height : 1080.0;

  xmb_view_scene scene;
  scene.width = width;
  scene.height = height;
  scene.scale = height / 1080.0;
  scene.locked = navigator.locked();
  const xmb_column* column = navigator.current_column();
  scene.category_id = column ? column->id : std::string();

  layout_options layout;
  layout.width = width;
  layout.height = height;
  layout.pixel_ratio = options.pixel_ratio;
  layout.bright_background = options.bright_background;
  const xmb_frame_layout frame = build_frame_layout(navigator, layout);
  scene.drilled = frame.drilled;
  scene.grid = frame.grid;

  const std::size_t level_count = navigator.level_count();
  const std::size_t active_level = level_count > 0 ? level_count - 1 : 0;
  const std::vector<xmb_item>* active_items = navigator.current_items();
  const std::vector<xmb_column>& columns = navigator.columns();

  // 1. Category row: icons (dimmed neighbours skipped when fully faded), then
  //    the selected category's label(s).
  for (const category_placement& slot : frame.categories) {
    if (slot.index < 0 || static_cast<std::size_t>(slot.index) >= columns.size()) {
      continue;
    }
    const xmb_column& col = columns[static_cast<std::size_t>(slot.index)];
    const double alpha = slot.opacity * (slot.selected ? 0.9 : 0.85);
    if (alpha > 0.0) {
      const view_icon vm_icon = resolve_view_icon(col.icon);
      if (vm_icon.kind != view_icon_kind::none) {
        view_icon_draw draw;
        draw.element = view_element::category;
        draw.index = slot.index;
        draw.icon = vm_icon;
        draw.draw_texture = true;
        draw.frame_backdrop = false;
        draw.center_x = slot.x;
        draw.center_y = slot.y;
        draw.width = vh(slot.selected ? 16.51 : 11.25, height);
        draw.height = draw.width;
        draw.alpha = alpha;
        draw.corner_radius = 0.0;
        draw.z = slot.selected ? kSelectedIconLayer : kIconLayer;
        scene.icons.push_back(std::move(draw));
      }
    }
    if (slot.label_visible) add_category_labels(scene, col, slot, height);
  }

  // 2. Ancestor anchors (selected-size icon) with their back arrows.
  for (const anchor_placement& anchor : frame.anchors) {
    const xmb_item* item = navigator.selected_item_at_level(
        static_cast<std::size_t>(anchor.level_index));
    if (item) {
      const view_icon vm_icon = resolve_view_icon(item->icon);
      const icon_geometry geom =
          icon_geometry_for(*item, vm_icon, true, width, height);
      if (geom.draw) {
        view_icon_draw draw;
        draw.element = view_element::anchor;
        draw.index = anchor.item_index;
        draw.icon = vm_icon;
        draw.draw_texture = geom.draw_texture;
        draw.frame_backdrop = geom.frame_backdrop;
        draw.center_x = anchor.x;
        draw.center_y = anchor.y;
        draw.width = geom.width;
        draw.height = geom.height;
        draw.alpha = anchor.opacity;
        draw.corner_radius = geom.corner_radius;
        draw.z = anchor.z;
        scene.icons.push_back(std::move(draw));
      }
    }
    view_arrow_draw arrow;
    arrow.level_index = anchor.level_index;
    arrow.center_x = anchor.x + vw(6.35, width);
    arrow.center_y = anchor.y;
    arrow.height = vh(2.2, height);
    arrow.alpha = 0.85 * anchor.opacity;
    scene.arrows.push_back(arrow);
  }

  // 3. Parent ghosts: normal icon geometry scaled by 0.75, opacity 0.22.
  for (const ghost_placement& ghost : frame.ghosts) {
    const std::vector<xmb_item>* parent_items = navigator.items_at_level(
        static_cast<std::size_t>(ghost.level_index));
    if (!parent_items || ghost.item_index < 0 ||
        static_cast<std::size_t>(ghost.item_index) >= parent_items->size()) {
      continue;
    }
    const xmb_item& item =
        (*parent_items)[static_cast<std::size_t>(ghost.item_index)];
    const view_icon vm_icon = resolve_view_icon(item.icon);
    const icon_geometry geom =
        icon_geometry_for(item, vm_icon, false, width, height);
    if (!geom.draw) continue;
    view_icon_draw draw;
    draw.element = view_element::ghost;
    draw.index = ghost.item_index;
    draw.icon = vm_icon;
    draw.draw_texture = geom.draw_texture;
    draw.frame_backdrop = geom.frame_backdrop;
    draw.center_x = ghost.x;
    draw.center_y = ghost.y;
    draw.width = geom.width * ghost.scale;
    draw.height = geom.height * ghost.scale;
    draw.alpha = ghost.opacity;
    draw.corner_radius = geom.corner_radius * ghost.scale;
    draw.z = ghost.z;
    scene.icons.push_back(std::move(draw));
  }

  // 4. Active level icons: flat rows or picture-grid cells, selected last.
  bool grid_label_ready = false;
  double grid_label_x = 0.0;
  double grid_label_y = 0.0;
  if (active_items && !frame.grid) {
    for (int pass = 0; pass < 2; ++pass) {
      for (const item_placement& slot : frame.items) {
        if (slot.selected != (pass == 1)) continue;
        if (slot.index < 0 ||
            static_cast<std::size_t>(slot.index) >= active_items->size()) {
          continue;
        }
        const xmb_item& item =
            (*active_items)[static_cast<std::size_t>(slot.index)];
        const view_icon vm_icon = resolve_view_icon(item.icon);
        const icon_geometry geom =
            icon_geometry_for(item, vm_icon, slot.selected, width, height);
        if (!geom.draw) continue;
        view_icon_draw draw;
        draw.element = view_element::item;
        draw.index = slot.index;
        draw.icon = vm_icon;
        draw.draw_texture = geom.draw_texture;
        draw.frame_backdrop = geom.frame_backdrop;
        draw.center_x = slot.x;
        draw.center_y = slot.y;
        draw.width = geom.width;
        draw.height = geom.height;
        draw.alpha = slot.opacity;
        draw.corner_radius = geom.corner_radius;
        draw.z = slot.z;
        scene.icons.push_back(std::move(draw));
      }
    }
  } else if (active_items && frame.grid) {
    for (int pass = 0; pass < 2; ++pass) {
      for (const grid_cell_placement& cell : frame.grid_cells) {
        if (!cell.visible) continue;
        if (cell.selected != (pass == 1)) continue;
        if (cell.index < 0 ||
            static_cast<std::size_t>(cell.index) >= active_items->size()) {
          continue;
        }
        const xmb_item& item =
            (*active_items)[static_cast<std::size_t>(cell.index)];
        const view_icon vm_icon = resolve_view_icon(item.icon);
        art_size size;
        if (options.art_size_of) size = options.art_size_of(vm_icon);
        const grid_art_fit fit = fit_grid_art(size.width, size.height,
                                              cell.selected, width, height);
        const bool fitted = fit.art_w > 0.0 && fit.art_h > 0.0;
        if (icon_has_resource(vm_icon)) {
          view_icon_draw draw;
          draw.element = view_element::grid_cell;
          draw.index = cell.index;
          draw.icon = vm_icon;
          draw.draw_texture = true;
          draw.frame_backdrop = false;
          draw.center_x = cell.x;
          draw.center_y = cell.y;
          draw.width = fitted ? fit.art_w : cell.box_w;
          draw.height = fitted ? fit.art_h : cell.box_h;
          draw.alpha = 1.0;
          draw.corner_radius = 0.0;
          draw.z = cell.z;
          scene.icons.push_back(std::move(draw));
        }
        if (cell.selected) {
          if (fitted) {
            view_grid_frame_draw frame_draw;
            frame_draw.item_index = cell.index;
            frame_draw.center_x = cell.x;
            frame_draw.center_y = cell.y;
            frame_draw.width = fit.frame_w;
            frame_draw.height = fit.frame_h;
            frame_draw.corner_radius = vh(kGridFrameRadiusVh, height);
            scene.grid_frames.push_back(frame_draw);
            grid_label_x = cell.x - cell.box_w * 0.5 + fit.label_left;
            grid_label_y = cell.y - cell.box_h * 0.5 + fit.label_top;
          } else {
            grid_label_x = cell.x - cell.box_w * 0.5;
            grid_label_y = cell.y + cell.box_h * 0.5 + vh(0.4, height);
          }
          grid_label_ready = true;
        }
      }
    }
  }

  // 5. Texts: category labels are already in place; append the non-selected
  //    labels, then the selected label or the content-information panel.
  const xmb_item* selected_item =
      level_count > 0 ? navigator.selected_item() : nullptr;
  const bool panel_on = selected_item != nullptr && view_shows_panel(*selected_item);

  if (active_items && !panel_on) {
    if (!frame.grid) {
      for (const item_placement& slot : frame.items) {
        if (slot.selected) continue;
        if (slot.index < 0 ||
            static_cast<std::size_t>(slot.index) >= active_items->size()) {
          continue;
        }
        const xmb_item& item =
            (*active_items)[static_cast<std::size_t>(slot.index)];
        if (item.kind == xmb_item_kind::game && !item.section_item) continue;
        add_flat_labels(scene.texts, item, slot.x, slot.y, false, slot.opacity,
                        slot.index, kLabelLayer, width, height);
      }
    }
  }

  if (panel_on) {
    add_panel(scene, frame.detail_panel, *selected_item,
              navigator.selected_at_level(active_level), width, height);
  } else if (selected_item) {
    const int selected_index = navigator.selected_at_level(active_level);
    if (frame.grid) {
      if (grid_label_ready) {
        add_grid_labels(scene.texts, *selected_item, grid_label_x,
                        grid_label_y, selected_index, width, height);
      }
    } else {
      const item_placement* selected_slot = nullptr;
      for (const item_placement& slot : frame.items) {
        if (slot.selected) {
          selected_slot = &slot;
          break;
        }
      }
      if (selected_slot != nullptr) {
        add_flat_labels(scene.texts, *selected_item, selected_slot->x,
                        selected_slot->y, true, selected_slot->opacity,
                        selected_slot->index, kSelectedLabelLayer, width,
                        height);
      }
    }
  }

  return scene;
}

}  // namespace maxmb
