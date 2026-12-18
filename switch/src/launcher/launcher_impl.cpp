module;

#include "launcher/library.hpp"
#include "launcher/platform.hpp"
#include "launcher/settings.hpp"
#include "launcher/p3t.hpp"
#include "launcher/theme.hpp"
#include "launcher/video.hpp"
#include "log.hpp"
#include "maxmb/content.hpp"
#include "paths.hpp"

#include "image_texture.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

module xmb.launcher;

import xmb.render;

#include "launcher/textures.hpp"

namespace xmb {
namespace {

using xmb::render::background_params;
using xmb::render::blend_mode;
using xmb::render::color;
using xmb::render::rect;
using xmb::render::render_target;
using xmb::render::renderer;
using xmb::render::texture;
using xmb::render::vertex;
using xmb::render::wave_look;

constexpr const char* kVersion = XMB_VERSION;

// ---------------------------------------------------------------- metrics
// The console's 1920x1080 layout, measured on captures of the real XMB.
constexpr float kSpineX = 566.0f;
constexpr float kAnchorX = 316.0f;
constexpr float kRowY = 505.0f;
constexpr float kRowBelow = 175.0f;   // first row below the selection
constexpr float kRootAbove = 385.0f;  // first row above it (over the categories)
constexpr float kCatY = 290.0f;
constexpr float kTextX = 122.0f;      // label offset from the spine
constexpr float kValueX = 1310.0f;
constexpr float kPanelX = 1326.0f;
constexpr float kPanelRow = 52.0f;
constexpr int kPanelRows = 12;
constexpr int kGridColumns = 5;
constexpr float kMiddleY = 540.0f;     // middle of the screen: the cover and the film
constexpr float kCoverLeft = 1390.0f;  // large cover of the focused game
constexpr const char* kWallpaperDir = XMB_DATA_DIR "/wallpapers";

// Shapes for shaders/silk.vert, in the order of Settings::waves.
//   sheets, centre, spread, amplitude, width, twist, curl, frequency, folds,
//   flare, density, strength, hem, threads, kind, soft
constexpr int kNoWaves = 4;
constexpr std::array<wave_look, 12> kWaveLooks{{
    {1, 0.02f, 0.00f, 0.22f, 0.16f, 1.5f, 0.46f, 1.0f, 1.45f, 0.9f, 0.21f, 1.10f, 0.6f, 0.0f},
    {2, -0.04f, 0.16f, 0.34f, 0.34f, 1.3f, 0.34f, 1.1f, 1.0f, 0.2f, 0.075f, 0.95f, 1.4f, 0.0f},
    {1, -0.02f, 0.00f, 0.28f, 0.26f, 1.6f, 0.46f, 1.0f, 1.0f, 0.5f, 0.06f, 0.95f, 0.0f, 13.0f},
    {3, -0.30f, 0.22f, 0.16f, 0.52f, 0.0f, 1.0f, 0.8f, 0.0f, 0.0f, 0.34f, 0.85f, 0.0f, 0.0f, 1},
    {},
    {2, -0.10f, 0.13f, 0.20f, 0.30f, 1.0f, 0.36f, 0.8f, 1.2f, 0.4f, 0.085f, 0.92f, 1.0f, 0.0f},
    {1, -0.08f, 0.00f, 0.24f, 0.30f, 1.1f, 0.40f, 0.7f, 1.3f, 0.6f, 0.125f, 0.95f, 0.6f, 0.0f},
    {1, 0.00f, 0.00f, 0.24f, 0.18f, 1.9f, 0.44f, 1.1f, 1.3f, 0.8f, 0.17f, 1.00f, 0.8f, 0.0f},
    {2, 0.00f, 0.00f, 0.15f, 0.15f, 5.2f, 0.10f, 0.8f, 1.0f, 0.3f, 0.13f, 1.00f, 1.6f, 0.0f},
    {1, 0.00f, 0.00f, 0.30f, 0.24f, 1.4f, 0.48f, 0.9f, 1.5f, 0.8f, 0.145f, 1.00f, 0.6f, 0.0f},
    {3, -0.10f, 0.20f, 0.30f, 0.62f, 1.0f, 0.42f, 0.9f, 1.5f, 0.2f, 0.11f, 0.62f, 0.0f, 0.0f, 0, 1.0f},
    {2, -0.02f, 0.08f, 0.24f, 0.20f, 1.2f, 0.36f, 0.9f, 1.2f, 0.5f, 0.10f, 0.92f, 0.8f, 0.0f},
}};

enum Style { kTitle, kSub, kCategory, kPanel, kBig, kSmall, kStyleCount };
constexpr std::array<int, kStyleCount> kStyleSize{34, 25, 25, 29, 46, 21};

// ------------------------------------------------------------------ model
struct Icon {
  std::string path;
  bool badge = false;  // the PS3 wrench in the corner (settings rows)
  bool art = false;    // full-colour picture drawn as a tile
  float aspect = 1.0f;
  std::optional<std::array<Rgb, 2>> colors = std::nullopt;  // tile without a picture
  std::vector<std::string> samples = {};  // icons shown on the tile (icon sets)
  bool white = false;                     // the samples are plain glyphs to be shaded
};

struct Option {
  std::string label;
  std::function<void()> act = nullptr;
  std::function<std::vector<Option>()> more = nullptr;  // opens a nested list
  std::function<void()> preview = nullptr;              // runs while focused
  std::optional<Rgb> tint = std::nullopt;     // colour sample before the label
  bool checked = false;
};
using Options = std::vector<Option>;

struct Level;

struct Item {
  std::string key;
  std::string title;
  std::string sub;
  std::string value;
  Icon icon;
  std::function<void()> act;
  std::function<Options()> options;
  std::function<Level()> open;
  std::uint64_t title_id = 0;
  bool star = false;
  bool setting = false;  // description wraps instead of being cut
};

enum class Mode { list, grid, cover };

struct Level {
  std::string id;
  std::vector<Item> items;
  std::function<std::vector<Item>()> rebuild;
  std::string empty;
  std::string status;  // a line above a grid
  Mode mode = Mode::list;
  float cell_aspect = 1.0f;
  int selected = 0;
  float position = 0.0f;
  float row = 0.0f;  // grid scroll
};

struct Column {
  std::string id;
  std::string label;
  Icon icon;
  Level level;
};

struct Panel {
  std::string title;
  Options options;
  int selected = 0;
  std::function<void()> cancel;
};

struct Dialog {
  std::string title;
  std::string text;
  Icon icon;
  std::vector<std::pair<std::string, std::string>> rows;
  std::vector<std::pair<std::string, std::function<void()>>> buttons;
  int selected = 0;
};

struct Track {
  std::string path;
  std::string title;
};

struct Photo {
  std::string path;
  std::string day;  // "2026-12-18"
};

struct Section {
  std::string name;
  std::string icon;
  std::vector<maxmb::content_item> items;
};

// Results handed from the loader thread to the main thread.
struct ThemeScan {
  std::vector<Theme> themes;
  bool russian = true;
  bool packed = false;  // there are .p3t files to unpack
};

struct Inbox {
  std::optional<ThemeScan> scan;
  std::mutex mutex;
  std::optional<std::vector<UserInfo>> users;
  std::optional<std::vector<TitleInfo>> titles;
  std::optional<std::vector<HomebrewInfo>> homebrew;
  std::optional<std::vector<Photo>> photos;
  std::optional<std::vector<Track>> tracks;
  std::optional<std::vector<Section>> sections;
  std::optional<std::unordered_map<std::uint64_t, std::string>> icons;
};

// ---------------------------------------------------------------- helpers
float clamp01(float v) { return std::clamp(v, 0.0f, 1.0f); }
float mix(float a, float b, float t) { return a + (b - a) * t; }
float smooth(float t) {
  t = clamp01(t);
  return t * t * (3.0f - 2.0f * t);
}
void approach(float& value, float target, float dt, float speed) {
  value += (target - value) * (1.0f - std::exp(-dt * speed));
  if (std::abs(target - value) < 0.0015f) value = target;
}

std::string icon_path(const char* name) {
  return std::string("romfs:/icons/") + name + ".png";
}
Icon sys(const char* name) { return {icon_path(name)}; }
Icon badge(const char* name) { return {icon_path(name), true}; }

bool file_exists(const std::string& path) {
  struct stat info{};
  return stat(path.c_str(), &info) == 0 && !S_ISDIR(info.st_mode);
}

std::string lower_extension(const std::string& name) {
  const std::size_t dot = name.rfind('.');
  if (dot == std::string::npos) return {};
  std::string out = name.substr(dot);
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
  }
  return out;
}

struct DirEntry {
  std::string name;
  bool directory = false;
};

std::vector<DirEntry> list_directory(const std::string& path) {
  std::vector<DirEntry> out;
  DIR* dir = opendir(path.c_str());
  if (dir == nullptr) return out;
  while (const dirent* entry = readdir(dir)) {
    const std::string name = entry->d_name;
    if (name.empty() || name.front() == '.') continue;
    bool directory = entry->d_type == DT_DIR;
    if (entry->d_type == DT_UNKNOWN) {
      struct stat info{};
      directory = stat((path + "/" + name).c_str(), &info) == 0 && S_ISDIR(info.st_mode);
    }
    out.push_back({name, directory});
  }
  closedir(dir);
  std::sort(out.begin(), out.end(), [](const DirEntry& a, const DirEntry& b) {
    return compare_names(a.name, b.name) < 0;
  });
  return out;
}

// The console keeps screenshots as Nintendo/Album/YYYY/MM/DD/*.jpg.
std::vector<Photo> scan_album() {
  std::vector<Photo> out;
  const std::string root = "sdmc:/Nintendo/Album";
  for (const DirEntry& year : list_directory(root)) {
    if (!year.directory || year.name.size() != 4) continue;
    for (const DirEntry& month : list_directory(root + "/" + year.name)) {
      if (!month.directory) continue;
      const std::string month_path = root + "/" + year.name + "/" + month.name;
      for (const DirEntry& day : list_directory(month_path)) {
        if (!day.directory) continue;
        for (const DirEntry& file : list_directory(month_path + "/" + day.name)) {
          if (file.directory || lower_extension(file.name) != ".jpg") continue;
          out.push_back({month_path + "/" + day.name + "/" + file.name,
                         year.name + "-" + month.name + "-" + day.name});
        }
      }
    }
  }
  std::reverse(out.begin(), out.end());  // newest first
  return out;
}

void scan_tracks(const std::string& folder, int depth, std::vector<Track>& out) {
  for (const DirEntry& entry : list_directory(folder)) {
    const std::string path = folder + "/" + entry.name;
    if (entry.directory) {
      if (depth > 0) scan_tracks(path, depth - 1, out);
      continue;
    }
    const std::string ext = lower_extension(entry.name);
    if (ext == ".mp3" || ext == ".ogg" || ext == ".flac" || ext == ".wav") {
      out.push_back({path, entry.name.substr(0, entry.name.size() - ext.size())});
    }
  }
}

std::vector<Section> scan_sections() {
  std::vector<Section> out;
  for (const DirEntry& entry : list_directory(kContentDir)) {
    if (!entry.directory) continue;
    Section section;
    section.name = entry.name;
    const std::string folder = std::string(kContentDir) + "/" + entry.name;
    if (file_exists(folder + "/icon.png")) section.icon = folder + "/icon.png";
    // Read-only: the user's folders are never rearranged or written to.
    maxmb::scan_options options;
    options.wrap_loose = false;
    options.write_item_json = false;
    section.items = maxmb::scan_content_folder(folder, options);
    if (!section.items.empty()) out.push_back(std::move(section));
  }
  return out;
}

std::string find_media(std::uint64_t id, std::initializer_list<const char*> names) {
  char folder[96];
  std::snprintf(folder, sizeof(folder), "%s/%016llx/", kTitleDir,
                static_cast<unsigned long long>(id));
  for (const char* name : names) {
    std::string path = std::string(folder) + name;
    if (file_exists(path)) return path;
  }
  return {};
}

std::string title_folder_of(std::uint64_t id) {
  char folder[96];
  std::snprintf(folder, sizeof(folder), "%s/%016llx", kTitleDir, static_cast<unsigned long long>(id));
  return folder;
}

// What the picker chose comes first, then the user's own files.
std::string find_icon(std::uint64_t id) {
  return find_media(id, {"picked_icon.png", "picked_icon.jpg", "icon.png", "icon.jpg"});
}
std::string find_background(std::uint64_t id) {
  return find_media(id, {"picked_background.png", "picked_background.jpg", "background.png",
                         "background.jpg", "background.jpeg"});
}
std::string find_video(std::uint64_t id) {
  return find_media(id, {"picked_video.mp4", "video.mp4", "video.webm", "video.mkv"});
}

std::unordered_map<std::uint64_t, std::string> scan_icons() {
  std::unordered_map<std::uint64_t, std::string> out;
  for (const DirEntry& entry : list_directory(kTitleDir)) {
    if (!entry.directory || entry.name.size() != 16) continue;
    const std::uint64_t id = std::strtoull(entry.name.c_str(), nullptr, 16);
    std::string icon = find_icon(id);
    if (!icon.empty()) out[id] = std::move(icon);
  }
  return out;
}

bool copy_file(const std::string& from, const std::string& to) {
  std::FILE* in = std::fopen(from.c_str(), "rb");
  std::FILE* out = in != nullptr ? std::fopen(to.c_str(), "wb") : nullptr;
  bool ok = out != nullptr;
  std::vector<char> buffer(64 * 1024);
  for (std::size_t count = 0; ok && (count = std::fread(buffer.data(), 1, buffer.size(), in)) > 0;) {
    ok = std::fwrite(buffer.data(), 1, count, out) == count;
  }
  if (in != nullptr) std::fclose(in);
  if (out != nullptr) {
    ok = std::fclose(out) == 0 && ok;
    if (!ok) std::remove(to.c_str());
  }
  return ok;
}

const char* kind_name(ArtKind kind) {
  return kind == ArtKind::icon ? "icon" : kind == ArtKind::video ? "video" : "background";
}

std::string art_stem(std::uint64_t id) {
  char stem[96];
  std::snprintf(stem, sizeof(stem), "%s/%016llx", kArtCacheDir, static_cast<unsigned long long>(id));
  return stem;
}

std::string cached_art(std::uint64_t id) {
  const std::string stem = art_stem(id);
  for (const char* ext : {".png", ".jpg", ".jpeg"}) {
    if (file_exists(stem + ext)) return stem + ext;
  }
  return {};
}

}  // namespace

// =================================================================== Impl
struct Launcher::Impl {
  explicit Impl(Platform& p) : platform(p) {}

  Platform& platform;
  renderer* gfx = nullptr;
  Settings settings;
  Library library;
  TextureStore textures;

  int width = 1280;
  int height = 720;
  float s = 1.0f;  // pixels per 1080p unit

  // ------------------------------------------------------------- content
  std::vector<UserInfo> users;
  std::vector<TitleInfo> titles;
  std::vector<HomebrewInfo> homebrew;
  std::vector<Photo> photos;
  std::vector<Track> tracks;
  std::vector<Section> sections;
  std::unordered_map<std::uint64_t, std::string> own_icons;
  bool titles_ready = false;
  bool homebrew_ready = false;
  Inbox inbox;
  std::thread loader;
  bool loader_running = false;
  std::mutex loader_mutex;

  // --------------------------------------------------------------- state
  std::vector<Column> columns;
  int category = 0;
  float category_position = 0.0f;
  std::vector<Level> stack;
  std::optional<Level> leaving;  // the level just left, while it slides out
  float depth = 0.0f;
  bool placed = false;  // the first game has been focused once

  std::vector<Panel> panels;
  std::optional<Panel> closing_panel;
  float panel_t = 0.0f;
  float panel_slide = 0.0f;
  float panel_scroll = 0.0f;
  float panel_glow = 1.0f;

  std::optional<Dialog> dialog;
  bool dialog_open = false;
  float dialog_t = 0.0f;

  std::vector<Photo> viewer;
  int viewer_index = 0;
  bool viewer_open = false;
  float viewer_t = 0.0f;

  std::string playing;  // current track path
  std::string notice;
  float notice_time = 0.0f;

  double time = 0.0;
  float boot = 0.0f;  // seconds since start while the boot screen is up
  bool booting = false;
  float ui_t = 0.0f;
  float focus_time = 0.0f;  // seconds since the selection last moved
  std::uint64_t focus_id = 0;
  bool focus_done = false;  // artwork and music of the focused game are chosen
  float blur_t = 0.0f;
  float cover_t = 0.0f;
  bool exit = false;

  std::function<void()> pending_launch;  // runs once the screen is black
  float launch_t = 0.0f;
  bool launched = false;
  float launched_time = 0.0f;

  // -------------------------------------------------------------- theme
  Theme theme;
  std::unordered_map<std::string, std::string> themed_icons;
  std::string icon_root;       // folder that replaces the bundled icons, "" = none
  bool icon_colors = false;    // its icons are drawn as they are
  bool icon_ps3 = false;       // with a wide empty rim and their own wrench
  std::vector<Theme> known_themes;
  bool themes_known = false;
  std::thread scanner;         // reads the theme folders
  bool scanning = false;
  MovingPicture moving;        // moving background of the theme
  std::thread moving_loader;
  std::atomic<bool> moving_stop{false};
  std::atomic<bool> moving_done{false};
  bool moving_ok = false;      // written by the loader before moving_done
  texture moving_now;
  texture moving_next;
  int moving_at = -1;          // picture in moving_now
  int moving_after = -1;
  bool unpack_checked = false;
  Rgb top{};         // as drawn now
  Rgb bottom{};
  Rgb wave{};
  Rgb day_top{};     // the chosen colour without the time of day
  Rgb day_bottom{};
  bool theme_ready = false;
  std::thread unpacker;        // .p3t files
  bool unpacking = false;
  std::atomic<bool> unpacked{false};
  P3tImport unpack_result;
  double wave_clock = 20.0;
  std::string art_path;       // wanted picture
  std::string art_shown;      // picture being drawn
  float art_t = 0.0f;
  float own_t = 0.0f;         // how much the game's own picture fills the screen
  std::string wallpaper_now;
  double wallpaper_check = 0.0;
  std::string big_path;       // large cover on the right
  float big_t = 0.0f;

  VideoPlayer video;
  VideoPlayer::Frame video_frame;
  std::string video_path;     // wanted film, "" = none
  bool video_ready = false;   // a picture of it has been uploaded
  float video_t = 0.0f;
  bool cinema = false;        // the film fills the screen
  float cinema_t = 0.0f;
  rect film_box{};            // where the film was drawn last, 1920x1080 units
  float spot_t = 0.0f;        // the background and the other rows step back from the focused game

  // Choosing artwork for one game
  struct Picker {
    std::uint64_t id = 0;
    ArtKind kind = ArtKind::icon;
    std::string query;
    std::vector<ArtItem> found;
    bool searching = false;
  };
  std::optional<Picker> picker;
  struct Fetch {
    std::uint64_t id = 0;
    ArtKind kind = ArtKind::icon;
  };
  std::optional<Fetch> fetch;

  std::tm clock{};
  DeviceStatus device;
  float status_timer = 0.0f;

  // ---------------------------------------------------------- GL objects
  render_target scene;
  render_target scene_msaa;
  render_target blur_a;
  render_target blur_b;
  float scene_scale = 0.0f;
  bool scene_aa = false;
  float auto_scale = 1.0f;
  int slow_seconds = 0;
  int calm_seconds = 0;
  bool raised = false;      // the size went up again once
  bool keep_scale = false;  // and had to come down: no more attempts

  std::array<std::array<int, kStyleCount>, 2> style_ids{};
  std::array<int, 2> style_heights{0, 0};
  int style_set = 0;
  std::unordered_map<std::string, int> text_ids;
  std::unordered_map<std::string, std::string> fitted;
  std::unordered_map<std::string, std::vector<std::string>> wrapped;

  // Touch
  bool touching = false;
  bool touch_moved = false;
  float touch_x = 0.0f, touch_y = 0.0f;
  float touch_start_x = 0.0f, touch_start_y = 0.0f;
  double touch_time = 0.0;

  // ============================================================ language
  bool russian = true;
  // Both strings sit next to each other so a missing translation is visible.
  const char* L(const char* ru, const char* en) const { return russian ? ru : en; }
  std::string S(const char* ru, const char* en) const { return L(ru, en); }

  void apply_language() {
    russian = settings.language == 0 ? platform.russian() : settings.language == 1;
  }

  // ============================================================== levels
  Level& level_at(std::size_t index) {
    return index == 0 ? columns[static_cast<std::size_t>(category)].level
                      : stack[index - 1];
  }
  Level& active() { return level_at(stack.size()); }
  Item* focused() {
    if (columns.empty()) return nullptr;
    Level& level = active();
    if (level.items.empty()) return nullptr;
    return &level.items[static_cast<std::size_t>(level.selected)];
  }

  static void keep_selection(Level& level, std::vector<Item> items) {
    std::string key;
    if (!level.items.empty()) {
      key = level.items[static_cast<std::size_t>(level.selected)].key;
    }
    level.items = std::move(items);
    int found = -1;
    for (std::size_t i = 0; i < level.items.size(); ++i) {
      if (level.items[i].key == key) {
        found = static_cast<int>(i);
        break;
      }
    }
    const int last = static_cast<int>(level.items.size()) - 1;
    const int before = level.selected;
    level.selected = std::clamp(found >= 0 ? found : level.selected, 0, std::max(0, last));
    if (before != level.selected) level.position += static_cast<float>(level.selected - before);
  }

  // Rebuilds every visible list from the current data and settings while the
  // cursor stays on the same row.
  void refresh() {
    std::string category_id;
    if (!columns.empty()) category_id = columns[static_cast<std::size_t>(category)].id;
    std::vector<Column> fresh = build_columns();
    for (Column& column : fresh) {
      for (Column& old : columns) {
        if (old.id != column.id) continue;
        std::vector<Item> items = std::move(column.level.items);
        Level kept = std::move(old.level);
        kept.empty = column.level.empty;
        keep_selection(kept, std::move(items));
        column.level = std::move(kept);
        break;
      }
    }
    columns = std::move(fresh);
    int found = -1;
    for (std::size_t i = 0; i < columns.size(); ++i) {
      if (columns[i].id == category_id) found = static_cast<int>(i);
    }
    if (found < 0) {
      category = std::clamp(category, 0, static_cast<int>(columns.size()) - 1);
      category_position = static_cast<float>(category);
    } else if (found != category) {
      category_position += static_cast<float>(found - category);
      category = found;
    }
    for (std::size_t i = 0; i < stack.size(); ++i) {
      if (!stack[i].rebuild) continue;
      keep_selection(stack[i], stack[i].rebuild());
      if (stack[i].items.empty() && stack[i].empty.empty()) {
        stack.resize(i);  // e.g. the last game left this folder
        break;
      }
    }
    if (!placed && titles_ready) {
      placed = true;
      for (std::size_t i = 0; i < columns.size(); ++i) {
        if (columns[i].id == "game") focus_first_game(columns[i].level);
      }
    }
  }

  static void focus_first_game(Level& level) {
    for (std::size_t i = 0; i < level.items.size(); ++i) {
      if (level.items[i].title_id == 0) continue;
      level.selected = static_cast<int>(i);
      level.position = static_cast<float>(i);
      return;
    }
  }

  void open_level(Level level) {
    level.position = static_cast<float>(level.selected);
    level.row = static_cast<float>(level.selected / kGridColumns);
    leaving.reset();
    stack.push_back(std::move(level));
    moved();
  }

  void moved() { focus_time = 0.0f; }

  // ============================================================= content
  void start_loader() {
    if (loader.joinable()) loader.join();
    {
      const std::lock_guard lock(loader_mutex);
      loader_running = true;
    }
    loader = std::thread([this, user = settings.active_user] {
      platform.prepare_worker();
      auto users_found = platform.load_users();
      post(inbox.users, std::move(users_found));
      post(inbox.icons, scan_icons());
      post(inbox.titles, platform.load_titles(user));
      post(inbox.homebrew, platform.load_homebrew());
      post(inbox.sections, scan_sections());
      post(inbox.photos, scan_album());
      std::vector<Track> found;
      scan_tracks(kMusicDir, 2, found);
      scan_tracks("sdmc:/music", 3, found);
      post(inbox.tracks, std::move(found));
      const std::lock_guard lock(loader_mutex);
      loader_running = false;
    });
  }

  template <typename T>
  void post(std::optional<T>& slot, T value) {
    const std::lock_guard lock(inbox.mutex);
    slot = std::move(value);
  }

  bool loading() {
    const std::lock_guard lock(loader_mutex);
    return loader_running;
  }

  void collect() {
    bool changed = false;
    std::optional<ThemeScan> scan;
    {
      const std::unique_lock lock(inbox.mutex, std::try_to_lock);
      if (!lock.owns_lock()) return;
      const auto take = [&](auto& slot, auto& target) {
        if (!slot) return false;
        target = std::move(*slot);
        slot.reset();
        changed = true;
        return true;
      };
      take(inbox.users, users);
      take(inbox.icons, own_icons);
      if (take(inbox.titles, titles)) titles_ready = true;
      if (take(inbox.homebrew, homebrew)) homebrew_ready = true;
      take(inbox.photos, photos);
      take(inbox.tracks, tracks);
      take(inbox.sections, sections);
      std::swap(scan, inbox.scan);
    }
    if (scan) {
      scanning = false;
      if (scan->russian == russian) {
        changed = changed || !themes_known || scan->themes.size() != known_themes.size();
        known_themes = std::move(scan->themes);
        themes_known = true;
      }
      if (scan->packed) {
        unpack_themes();
        for (Level& level : stack) {
          if (level.id == "themes" && unpacking) level.status = S("Распаковка тем PS3…", "Unpacking PS3 themes…");
        }
      }
    }
    if (changed) refresh();
  }

  const TitleInfo* find_title(std::uint64_t id) const {
    for (const TitleInfo& title : titles) {
      if (title.id == id) return &title;
    }
    return nullptr;
  }

  // ========================================================== formatting
  std::string play_time(std::uint64_t seconds) const {
    char text[64];
    const unsigned long long hours = seconds / 3600;
    const unsigned long long minutes = seconds / 60 % 60;
    if (seconds < 60) return {};
    if (hours == 0) {
      std::snprintf(text, sizeof(text), L("%llu мин", "%llu min"), minutes);
    } else {
      std::snprintf(text, sizeof(text), L("%llu ч %llu мин", "%llu h %llu min"), hours, minutes);
    }
    return text;
  }

  std::string date_text(std::uint64_t posix) const {
    if (posix == 0) return S("Ещё не запускалась", "Never played");
    const std::time_t value = static_cast<std::time_t>(posix);
    std::tm when{};
    localtime_r(&value, &when);
    if (when.tm_year == clock.tm_year && when.tm_yday == clock.tm_yday) {
      return S("Сегодня", "Today");
    }
    std::tm today = clock;
    today.tm_isdst = -1;
    today.tm_hour = 12;
    today.tm_mday -= 1;
    std::mktime(&today);
    if (when.tm_year == today.tm_year && when.tm_yday == today.tm_yday) {
      return S("Вчера", "Yesterday");
    }
    char text[32];
    const bool month_first = settings.date_format == 1;
    std::snprintf(text, sizeof(text), month_first ? "%02d/%02d/%d" : "%02d.%02d.%d",
                  month_first ? when.tm_mon + 1 : when.tm_mday,
                  month_first ? when.tm_mday : when.tm_mon + 1, when.tm_year + 1900);
    return text;
  }

  std::string bytes_text(std::uint64_t bytes) const {
    char text[48];
    const double gb = static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0);
    if (gb >= 1.0) {
      std::snprintf(text, sizeof(text), L("%.1f ГБ", "%.1f GB"), gb);
    } else {
      std::snprintf(text, sizeof(text), L("%.0f МБ", "%.0f MB"), gb * 1024.0);
    }
    return text;
  }

  std::string count_text(std::size_t n) const {
    char text[48];
    if (!russian) {
      std::snprintf(text, sizeof(text), n == 1 ? "%zu title" : "%zu titles", n);
      return text;
    }
    const std::size_t tens = n % 100;
    const std::size_t ones = n % 10;
    const char* word = tens >= 11 && tens <= 14 ? "игр"
                       : ones == 1              ? "игра"
                       : ones >= 2 && ones <= 4 ? "игры"
                                                : "игр";
    std::snprintf(text, sizeof(text), "%zu %s", n, word);
    return text;
  }

  // ============================================================= actions
  void show_notice(std::string text) {
    notice = std::move(text);
    notice_time = 2.6f;
  }

  void message(std::string title, std::string text) {
    Dialog box;
    box.title = std::move(title);
    box.text = std::move(text);
    box.buttons.push_back({S("ОК", "OK"), {}});
    open_dialog(std::move(box));
  }

  void confirm(std::string text, std::string yes, std::function<void()> act) {
    Dialog box;
    box.text = std::move(text);
    box.buttons.push_back({std::move(yes), std::move(act)});
    box.buttons.push_back({S("Отмена", "Cancel"), {}});
    box.selected = 1;
    open_dialog(std::move(box));
  }

  void open_dialog(Dialog box) {
    close_panels();
    dialog = std::move(box);
    dialog_open = true;
  }

  void run_action(SystemAction action, const std::string& argument = {}) {
    const std::string error = platform.run(action, argument);
    if (!error.empty()) {
      std::string hint = S("Код ошибки: ", "Error code: ") + error;
      if (!platform.application_mode()) {
        hint += S("\nСейчас SwitchXMB запущен в режиме апплета. Запустите его, "
                  "удерживая R при старте любой игры: так доступны все функции.",
                  "\nSwitchXMB is running in applet mode. Hold R while starting any "
                  "game to run it with full access.");
      }
      message(S("Не удалось выполнить действие", "The action failed"), hint);
    }
  }

  void begin_launch(std::function<void()> act) {
    platform.play(Sound::launch);
    close_panels();
    pending_launch = std::move(act);
  }

  void launch_title(std::uint64_t id) {
    begin_launch([this, id] {
      const std::string error = platform.launch_title(id);
      if (error.empty()) {
        // The system now closes this app and starts the game. Stay on the
        // black screen until it does; leave on our own if it never asks.
        launched = true;
        launched_time = 0.0f;
        return;
      }
      std::string text = S("Код ошибки: ", "Error code: ") + error + "\n";
      text += platform.application_mode()
                  ? S("Проверьте, что картридж вставлен, а игра не повреждена.",
                      "Check that the game card is inserted and the game is not corrupted.")
                  : S("Запустите SwitchXMB через удержание R при старте любой игры: "
                      "в режиме апплета запуск игр может быть запрещён.",
                      "Start SwitchXMB by holding R while launching any game: applet "
                      "mode may not be allowed to start games.");
      message(S("Не удалось запустить игру", "The game could not be started"), text);
    });
  }

  void launch_homebrew(const std::string& path) {
    begin_launch([this, path] {
      const std::string error = platform.launch_homebrew(path);
      if (error.empty()) {
        exit = true;
      } else {
        message(S("Не удалось запустить приложение", "The app could not be started"), error);
      }
    });
  }

  void show_title_info(std::uint64_t id) {
    const TitleInfo* title = find_title(id);
    if (title == nullptr) return;
    Dialog box;
    box.icon = {title->icon, false, true};
    char id_text[24];
    std::snprintf(id_text, sizeof(id_text), "%016llX", static_cast<unsigned long long>(id));
    const auto row = [&](const char* ru, const char* en, std::string value) {
      if (!value.empty()) box.rows.push_back({L(ru, en), std::move(value)});
    };
    row("Название", "Title", title->name);
    row("Издатель", "Publisher", title->author);
    row("Версия", "Version", title->version);
    const std::uint64_t size = platform.title_size(id);
    row("Размер", "Size", size > 0 ? bytes_text(size) : std::string{});
    row("Время в игре", "Play time", play_time(title->play_seconds));
    if (title->launches > 0) row("Запусков", "Launches", std::to_string(title->launches));
    row("Последний запуск", "Last played", date_text(title->last_played));
    row("Папка", "Folder", library.folder_of(id));
    row("ID", "Title ID", id_text);
    open_dialog(std::move(box));
  }

  void library_changed() {
    if (!library.save()) {
      show_notice(S("Не удалось записать на SD-карту", "Could not write to the SD card"));
    }
    refresh();
  }

  void settings_changed() {
    if (!save_settings(settings)) {
      show_notice(S("Не удалось записать на SD-карту", "Could not write to the SD card"));
    }
    apply_settings();
    platform.art_key(settings.steamgriddb_key);
    refresh();
  }

  void apply_settings() {
    const bool before = russian;
    apply_language();
    if (before != russian && !columns.empty()) refresh();
    if (theme.path != settings.theme) load_current_theme();
    if (before != russian) themes_known = false;
    load_icons();
    platform.set_volumes(settings.ui_volume, settings.music_volume);
    focus_done = false;  // artwork or game music may have been switched
    if (settings.game_art == 0) art_path.clear();
    if (settings.game_video == 0) video_path.clear();
    if (settings.game_music == 0 && playing.empty()) platform.music_stop();
  }

  void load_current_theme() {
    theme = load_theme(settings.theme, russian);
    if (theme.path.empty()) {  // deleted from the card: back to the standard look
      settings.theme.clear();
      if (settings.color == kColorOfTheme) settings.color = kColorByMonth;
    }
    load_icons();
    load_moving_background();
    platform.load_sounds(theme.sounds ? theme.path + "/sounds" : std::string{});
  }

  // The icons come from the theme unless another set was chosen.
  void load_icons() {
    const std::string& wanted = settings.icons.empty() ? theme.icon_set : settings.icons;
    Theme from;
    if (wanted.empty()) {
      from = theme;
    } else if (wanted != kStandardIcons) {
      from = load_theme(wanted, russian);
      if (!from.icons) from = theme;  // the folder is gone
    }
    const std::string root = from.icons ? from.path + "/icons/" : std::string{};
    icon_colors = from.color_icons;
    icon_ps3 = from.ps3;
    if (root == icon_root) return;
    icon_root = root;
    themed_icons.clear();
  }

  void stop_moving() {
    moving_stop = true;
    if (moving_loader.joinable()) moving_loader.join();
    moving_stop = false;
    moving_done = false;
    moving_ok = false;
    moving = {};
    moving_at = -1;
    moving_after = -1;
  }
  void load_moving_background() {
    stop_moving();
    if (theme.moving.empty() || gfx == nullptr) return;
    moving_loader = std::thread([this, path = theme.moving] {
      platform.prepare_worker();
      moving_ok = load_moving(path, moving, moving_stop);
      if (!moving_ok && !moving_stop) log_line("[theme] cannot read %s", path.c_str());
      moving_done = true;
    });
  }
  // Uploads the picture of this moment, and the next one while they blend.
  // Returns how far the next one shows, < 0 = nothing to show.
  float update_moving() {
    if (!moving_done || !moving_ok || (moving.format != 0 && !gfx->reads_dxt())) return -1.0f;
    const double at = time * 1000.0 / moving.frame_ms;
    const double whole = std::floor(at);
    const int now = static_cast<int>(std::fmod(whole, moving.frames));
    const float left = static_cast<float>((1.0 - (at - whole)) * moving.frame_ms);
    const std::size_t size = moving.frame_size();
    const auto put = [&](texture& into, int index) {
      return gfx->update_texture(into, moving.width, moving.height, moving.format,
                                 moving.data.data() + size * static_cast<std::size_t>(index), size);
    };
    if (moving_at != now) {
      if (moving_after == now) {
        std::swap(moving_now, moving_next);
        std::swap(moving_at, moving_after);
      } else if (!put(moving_now, now)) {
        moving_ok = false;
        return -1.0f;
      }
      moving_at = now;
    }
    if (moving.fade_ms == 0 || left >= static_cast<float>(moving.fade_ms)) return 0.0f;
    const int after = (now + 1) % moving.frames;
    if (moving_after != after) {
      if (!put(moving_next, after)) return 0.0f;
      moving_after = after;
    }
    return 1.0f - left / static_cast<float>(moving.fade_ms);
  }

  const std::vector<Theme>& all_themes() {  // read from the card once
    if (!themes_known) known_themes = list_themes(russian);
    themes_known = true;
    return known_themes;
  }

  std::string ask_folder_name(const std::string& initial) {
    std::string text = initial;
    if (!platform.keyboard(S("Название папки", "Folder name"), text)) return {};
    return Library::clean_folder_name(text);
  }

  // ============================================================== panels
  void open_panel(Panel panel) {
    if (panel.options.empty()) return;
    closing_panel.reset();
    if (!panels.empty()) panel_slide = 1.0f;
    panel_scroll = static_cast<float>(
        std::max(0, panel.selected - kPanelRows + 1));
    panels.push_back(std::move(panel));
    platform.play(Sound::option);
  }

  void close_panels() {
    if (panels.empty()) return;
    closing_panel = std::move(panels.back());
    panels.clear();
  }

  void back_panel() {
    if (panels.empty()) return;
    const std::function<void()> cancel = panels.back().cancel;
    closing_panel = std::move(panels.back());
    panels.pop_back();
    if (!panels.empty()) {
      closing_panel.reset();
      panel_slide = -1.0f;
    }
    if (cancel) cancel();
  }

  // A list of values for one setting. Moving the cursor previews the value,
  // A keeps it, B restores the previous one.
  void choose(const std::string& title, int Settings::*field,
              std::vector<std::pair<int, std::string>> values, bool swatches) {
    Panel panel;
    panel.title = title;
    const int before = settings.*field;
    for (std::size_t i = 0; i < values.size(); ++i) {
      const auto& [value, label] = values[i];
      Option option;
      option.label = label;
      option.checked = value == before;
      if (option.checked) panel.selected = static_cast<int>(i);
      if (swatches && value >= 0) {
        option.tint = value == kColorOfTheme ? theme.bottom : swatch(value).bottom;
      }
      option.preview = [this, field, value = value] {
        settings.*field = value;
        apply_settings();
      };
      option.act = [this, field, value = value] {
        settings.*field = value;
        settings_changed();
      };
      panel.options.push_back(std::move(option));
    }
    panel.cancel = [this, field, before] {
      settings.*field = before;
      apply_settings();
    };
    open_panel(std::move(panel));
  }

  Item choice(const char* key, std::string title, std::string description, Icon icon,
              int Settings::*field, std::vector<std::pair<int, std::string>> values,
              bool swatches = false) {
    Item item;
    item.key = key;
    item.title = std::move(title);
    item.sub = std::move(description);
    item.icon = std::move(icon);
    item.setting = true;
    for (const auto& [value, label] : values) {
      if (value == settings.*field) item.value = label;
    }
    item.act = [this, title = item.title, field, values = std::move(values), swatches] {
      choose(title, field, values, swatches);
    };
    return item;
  }

  Item toggle(const char* key, std::string title, std::string description, Icon icon,
              int Settings::*field) {
    return choice(key, std::move(title), std::move(description), std::move(icon), field,
                  {{1, S("Вкл.", "On")}, {0, S("Выкл.", "Off")}});
  }

  // One of the console's own settings. Rows the console does not offer are
  // left out. `live` applies the value while the cursor moves.
  void add_system(std::vector<Item>& out, const char* key, std::string title,
                  std::string description, SystemOption option,
                  std::vector<std::pair<int, std::string>> values, bool live = false) {
    const int now = platform.system_get(option);
    if (now < 0) return;
    Item item = action(key, title, std::move(description), sys("ps3/menu_drivers"), {});
    const bool percent = option == SystemOption::volume || option == SystemOption::vibration;
    if (percent) item.value = std::to_string(now) + "%";
    for (const auto& [value, label] : values) {
      if (value == now) item.value = label;
    }
    item.act = [this, title = std::move(title), option, values = std::move(values), live] {
      const int before = platform.system_get(option);
      const auto set = [this, option](int value) {
        const std::string error = platform.system_set(option, value);
        if (!error.empty()) {
          message(S("Консоль не приняла настройку", "The console refused the setting"),
                  S("Код ошибки: ", "Error code: ") + error);
        }
        refresh();
      };
      Panel panel;
      panel.title = title;
      int nearest = 1000;
      for (const auto& [value, label] : values) {
        Option row;
        row.label = label;
        row.checked = value == before;
        if (std::abs(value - before) < nearest) {
          nearest = std::abs(value - before);
          panel.selected = static_cast<int>(panel.options.size());
        }
        if (live) row.preview = [this, option, value = value] { platform.system_set(option, value); };
        if (option == SystemOption::bluetooth && value == 0) {
          row.act = [this, set] {
            confirm(S("Беспроводные контроллеры перестанут работать, пока Bluetooth выключен. "
                      "Включить его можно сенсорным экраном или присоединёнными Joy-Con.",
                      "Wireless controllers stop working while Bluetooth is off. Use the touch "
                      "screen or attached Joy-Con to turn it back on."),
                    S("Выключить", "Turn off"), [set] { set(0); });
          };
        } else {
          row.act = [set, value = value] { set(value); };
        }
        panel.options.push_back(std::move(row));
      }
      if (live) {
        panel.cancel = [this, option, before] { platform.system_set(option, before); };
      }
      open_panel(std::move(panel));
    };
    out.push_back(std::move(item));
  }

  std::vector<std::pair<int, std::string>> on_off() const {
    return {{1, S("Вкл.", "On")}, {0, S("Выкл.", "Off")}};
  }
  static std::vector<std::pair<int, std::string>> percents() {
    std::vector<std::pair<int, std::string>> out;
    for (int value = 0; value <= 100; value += 10) out.push_back({value, std::to_string(value) + "%"});
    return out;
  }

  Item action(const char* key, std::string title, std::string description, Icon icon,
              std::function<void()> act) {
    Item item;
    item.key = key;
    item.title = std::move(title);
    item.sub = std::move(description);
    item.icon = std::move(icon);
    item.act = std::move(act);
    item.setting = true;
    return item;
  }

  Item folder(const char* key, std::string title, std::string description, Icon icon,
              std::vector<Item> (Impl::*build)()) {
    Item item;
    item.key = key;
    item.title = std::move(title);
    item.sub = std::move(description);
    item.icon = std::move(icon);
    item.setting = true;
    item.open = [this, build, id = item.key] {
      Level level;
      level.id = id;
      level.items = (this->*build)();
      level.rebuild = [this, build] { return (this->*build)(); };
      return level;
    };
    return item;
  }

  // ============================================================= columns
  std::vector<Column> build_columns() {
    std::vector<Column> out;
    const auto add = [&](const char* id, std::string label, Icon icon,
                         std::vector<Item> items, std::string empty = {}) {
      Column column;
      column.id = id;
      column.label = std::move(label);
      column.icon = std::move(icon);
      column.level.id = id;
      column.level.items = std::move(items);
      column.level.empty = std::move(empty);
      out.push_back(std::move(column));
    };
    add("users", S("Пользователи", "Users"), sys("categories/icon_category_users"), user_items());
    add("settings", S("Настройки", "Settings"), sys("categories/icon_category_settings"),
        settings_items());
    if (settings.show_photo != 0) {
      add("photo", S("Фото", "Photo"), sys("categories/icon_category_photo"), photo_items());
    }
    if (settings.show_music != 0) {
      add("music", S("Музыка", "Music"), sys("categories/icon_category_music"), music_items(),
          S("Положите музыку в папку /music или /switch/SwitchXMB/music на SD-карте",
            "Put music into /music or /switch/SwitchXMB/music on the SD card"));
    }
    add("game", S("Игра", "Game"), sys("categories/icon_category_game"), game_items(),
        titles_ready ? S("Установленных игр нет", "No games installed")
                     : S("Загрузка…", "Loading…"));
    for (const Section& section : sections) {
      Icon icon = section.icon.empty() ? sys("icon_files_folder") : Icon{section.icon};
      add(("section:" + section.name).c_str(), section.name, icon, section_items(section));
    }
    add("apps", S("Приложения", "Apps"), sys("xmb/apps"), app_items());
    add("network", S("Сеть", "Network"), sys("categories/icon_category_network"), network_items());
    return out;
  }

  std::vector<Item> user_items() {
    std::vector<Item> out;
    out.push_back(folder("power", S("Завершение работы", "Power"),
                         S("Выключение, перезапуск и выход из SwitchXMB.",
                           "Shut down, restart or leave SwitchXMB."),
                         sys("items/icon_action_poweroff"), &Impl::power_items));
    out.push_back(action("new-user", S("Создать пользователя", "Create new user"),
                         S("Открывает системное создание профиля.",
                           "Opens the console's profile setup."),
                         sys("ps3/add"), [this] {
      run_action(SystemAction::create_user);
      start_loader();
    }));
    for (const UserInfo& user : users) {
      Item item;
      item.key = "user:" + user.id;
      item.title = user.name;
      item.icon = user.avatar.empty() ? sys("ps3/menu_user") : Icon{user.avatar, false, true};
      const bool current = user.id == settings.active_user;
      item.sub = current ? S("Активный профиль: по нему считается время в играх",
                             "Active profile: play time is counted for it")
                         : S("Выбрать этот профиль", "Use this profile");
      item.value = current ? S("Активен", "Active") : std::string{};
      item.setting = true;
      item.act = [this, id = user.id, current] {
        if (current) return;
        settings.active_user = id;
        settings_changed();
        start_loader();
      };
      item.options = [this, id = user.id] {
        Options options;
        options.push_back({S("Изменить значок", "Change icon"), [this, id] {
          run_action(SystemAction::edit_user_icon, id);
          start_loader();
        }});
        options.push_back({S("Изменить имя", "Change nickname"), [this, id] {
          run_action(SystemAction::edit_user_name, id);
          start_loader();
        }});
        return options;
      };
      out.push_back(std::move(item));
    }
    return out;
  }

  std::vector<Item> power_items() {
    std::vector<Item> out;
    out.push_back(action("exit", S("Выйти из SwitchXMB", "Leave SwitchXMB"),
                         S("Возвращает в меню homebrew.", "Returns to the homebrew menu."),
                         sys("xmb/exit"), [this] { exit = true; }));
    if (!platform.application_mode()) {
      out.push_back(action("sleep", S("Спящий режим", "Sleep"), {}, sys("xmb/moon"),
                           [this] { run_action(SystemAction::sleep); }));
    }
    out.push_back(action("reboot", S("Перезапустить консоль", "Restart the console"), {},
                         sys("xmb/restart"), [this] {
      confirm(S("Перезапустить консоль?", "Restart the console?"),
              S("Перезапустить", "Restart"), [this] { run_action(SystemAction::reboot); });
    }));
    out.push_back(action("shutdown", S("Выключить консоль", "Turn off the console"), {},
                         sys("items/icon_action_poweroff"), [this] {
      confirm(S("Выключить консоль?", "Turn off the console?"), S("Выключить", "Turn off"),
              [this] { run_action(SystemAction::shutdown); });
    }));
    return out;
  }

  // ------------------------------------------------------------ settings
  std::vector<Item> settings_items() {
    std::vector<Item> out;
    out.push_back(folder("theme", S("Настройки темы", "Theme Settings"),
                         S("Темы, цвет, волны, картинка и вид панелей.",
                           "Themes, colour, waves, picture and panels."),
                         badge("xmb/palette"), &Impl::theme_items));
    out.push_back(folder("library", S("Настройки игр", "Game Settings"),
                         S("Порядок, вид списка, обложки и скрытые игры.",
                           "Order, view, artwork and hidden games."),
                         badge("categories/icon_category_game"), &Impl::library_items));
    out.push_back(folder("display", S("Настройки дисплея", "Display Settings"),
                         S("Яркость экрана, строка состояния и качество фона.",
                           "Screen brightness, status bar and background quality."),
                         badge("ps3/menu_brightness"), &Impl::display_items));
    out.push_back(folder("sound", S("Настройки звука", "Sound Settings"),
                         S("Громкость интерфейса и музыка игр.",
                           "Interface volume and game music."),
                         badge("xmb/sound"), &Impl::sound_items));
    out.push_back(folder("clock", S("Настройки даты и времени", "Date and Time Settings"),
                         S("Формат часов и даты в строке состояния.",
                           "Clock and date format of the status bar."),
                         badge("xmb/clock"), &Impl::clock_items));
    out.push_back(folder("columns", S("Настройки меню", "Menu Settings"),
                         S("Язык, шрифт, заставка и дополнительные разделы.",
                           "Language, font, startup screen and extra categories."),
                         badge("categories/icon_category_settings"), &Impl::menu_items));
    out.push_back(folder("power-saving", S("Настройки энергосбережения", "Power Save Settings"),
                         S("Когда консоль засыпает сама.", "When the console goes to sleep."),
                         badge("xmb/moon"), &Impl::sleep_items));
    out.push_back(folder("console", S("Настройки консоли", "Console Settings"),
                         S("Имя консоли, обновления, хранение снимков и другое.",
                           "Console name, updates, screenshots and more."),
                         badge("items/icon_switch_settings"), &Impl::console_items));
    out.push_back(action("controllers", S("Настройки контроллеров", "Controller Settings"),
                         S("Открывает системное окно подключения контроллеров.",
                           "Opens the console's controller window."),
                         badge("xmb/controller"),
                         [this] { run_action(SystemAction::controllers); }));
    out.push_back(action("switch", S("Меню HOME", "HOME Menu"),
                         S("Остальное — обновление прошивки, родительский контроль, перенос "
                           "данных, экран телевизора — есть только в системных настройках.",
                           "The rest (system update, parental controls, data transfer, TV output) "
                           "exists only in the system settings."),
                         sys("items/icon_switch_settings"),
                         [this] { run_action(SystemAction::home_menu); }));
    out.push_back(action("system", S("Сведения о системе", "System Information"),
                         S("Версии, память и состояние SwitchXMB.",
                           "Versions, storage and SwitchXMB status."),
                         badge("xmb/info"), [this] { show_system_info(); }));
    out.push_back(action("reset", S("Сбросить настройки", "Restore Default Settings"),
                         S("Папки, закреплённые и скрытые игры останутся.",
                           "Folders, pinned and hidden games are kept."),
                         badge("xmb/restart"), [this] {
      confirm(S("Вернуть настройки SwitchXMB по умолчанию?",
                "Restore the default SwitchXMB settings?"),
              S("Сбросить", "Restore"), [this] {
        Settings fresh;
        fresh.steamgriddb_key = settings.steamgriddb_key;
        fresh.active_user = settings.active_user;
        settings = fresh;
        settings_changed();
      });
    }));
    return out;
  }

  static constexpr const char* kStandardIcons = "standard";

  // The settings a theme brings; whatever it leaves out stays as it is.
  static Settings with_theme(Settings out, const Theme& t) {
    out.theme = t.path;
    if (t.has_colors) out.color = kColorOfTheme;
    if (t.waves >= 0) out.waves = t.waves;
    if (t.speed >= 0) out.wave_speed = t.speed;
    if (t.brightness >= 0) out.wave_brightness = t.brightness;
    if (t.sparks >= 0) out.particles = t.sparks;
    if (t.panels >= 0) out.panels = t.panels;
    if (t.status >= 0) out.status_style = t.status;
    out.picture = t.picture.empty() ? 0 : 1;
    out.wallpaper = t.picture;
    return out;
  }
  static Settings without_theme(Settings out) {
    const Settings fresh;
    out.theme.clear();
    out.icons.clear();
    out.wallpaper.clear();
    for (const auto field : {&Settings::color, &Settings::waves, &Settings::wave_speed,
                             &Settings::wave_brightness, &Settings::particles, &Settings::panels,
                             &Settings::status_style, &Settings::picture}) {
      out.*field = fresh.*field;
    }
    return out;
  }

  std::vector<Item> theme_list() {
    std::vector<Item> out;
    const auto add = [&](const std::string& key, std::string title, std::string from, Icon icon,
                         const std::string& folder) {
      icon.art = true;
      icon.aspect = 16.0f / 9.0f;
      Item item = action(key.c_str(), std::move(title), std::move(from), std::move(icon),
                         [this, folder] {
        settings = folder.empty() ? without_theme(settings)
                                  : with_theme(without_theme(settings), load_theme(folder, russian));
        settings_changed();
        show_notice(S("Тема включена", "Theme applied"));
      });
      item.star = settings.theme == folder;
      out.push_back(std::move(item));
    };
    Icon standard;
    standard.path = "romfs:/themes/standard.png";
    add("standard", S("Стандартная", "Standard"),
        S("Волна PS3, цвет меняется каждый месяц", "PS3 wave, a new colour every month"), standard, {});
    for (const Theme& entry : all_themes()) {
      Icon icon;
      icon.path = entry.preview;
      if (entry.preview.empty()) icon.colors = {entry.top, entry.bottom};
      const bool bundled = entry.path.starts_with("romfs:");
      std::string from = entry.ps3 ? S("Тема PS3", "PS3 theme")
                         : bundled ? std::string("SwitchXMB")
                                   : S("Своя тема", "Own theme");
      if (!entry.author.empty() && !bundled) from += " · " + entry.author;
      add(entry.path, entry.name, std::move(from), std::move(icon), entry.path);
    }
    return out;
  }

  Level theme_level() {
    Level level;
    level.id = "themes";
    level.mode = Mode::grid;
    level.cell_aspect = 16.0f / 9.0f;
    level.items = theme_list();
    level.rebuild = [this] { return theme_list(); };
    for (std::size_t n = 0; n < level.items.size(); ++n) {
      if (level.items[n].star) level.selected = static_cast<int>(n);
    }
    level.status = theme_hint();
    scan_themes();  // files may have been copied meanwhile
    if (unpacking) level.status = S("Распаковка тем PS3…", "Unpacking PS3 themes…");
    return level;
  }
  // Icon sets: three icons of each on the colours of its theme.
  std::vector<Item> icon_sets() {
    std::vector<Item> out;
    const auto add = [&](const std::string& set, std::string title, std::string from, const Theme* look,
                         const std::string& root) {
      Icon icon;
      icon.art = true;
      icon.aspect = 16.0f / 9.0f;
      icon.colors = look != nullptr && look->has_colors
                        ? std::array<Rgb, 2>{look->top, look->bottom}
                        : std::array<Rgb, 2>{day_top, day_bottom};
      if (look != nullptr && look->ps3) icon.path = look->picture;
      icon.white = look == nullptr || !look->color_icons;
      for (const char* name : {"game", "settings", "music", "photo", "users", "network"}) {
        const std::string path = root + "categories/icon_category_" + name + ".png";
        if (icon.samples.size() < 3 && file_exists(path)) icon.samples.push_back(path);
      }
      Item item = action(set.empty() ? "of-theme" : set.c_str(), std::move(title), std::move(from),
                         std::move(icon), [this, set] {
        settings.icons = set;
        settings_changed();
        show_notice(S("Значки включены", "Icons applied"));
      });
      item.star = settings.icons == set;
      out.push_back(std::move(item));
    };
    constexpr const char* kOwn = "romfs:/icons/";
    const Theme* chosen = nullptr;  // what the theme itself shows
    if (!theme.icon_set.empty()) {
      for (const Theme& entry : all_themes()) {
        if (entry.path == theme.icon_set && entry.icons) chosen = &entry;
      }
    } else if (theme.icons) {
      chosen = &theme;
    }
    add({}, S("Из темы", "From the theme"),
        S("Меняются вместе с темой", "Change together with the theme"), chosen,
        chosen != nullptr ? chosen->path + "/icons/" : kOwn);
    add(kStandardIcons, S("Стандартные", "Standard"), S("Белые, как на PS3", "White, as on PS3"), nullptr, kOwn);
    for (const Theme& entry : all_themes()) {
      if (!entry.icons) continue;
      add(entry.path, entry.name,
          entry.ps3 ? S("Значки темы PS3", "Icons of a PS3 theme") : S("Значки темы", "Icons of a theme"),
          &entry, entry.path + "/icons/");
    }
    return out;
  }
  Level icon_level() {
    Level level;
    level.id = "icons";
    level.mode = Mode::grid;
    level.cell_aspect = 16.0f / 9.0f;
    level.items = icon_sets();
    level.rebuild = [this] { return icon_sets(); };
    level.status = S("Значки можно взять из любой темы", "Icons can be taken from any theme");
    for (std::size_t n = 0; n < level.items.size(); ++n) {
      if (level.items[n].star) level.selected = static_cast<int>(n);
    }
    return level;
  }
  std::string icons_name() {
    if (settings.icons.empty()) return S("Из темы", "From the theme");
    if (settings.icons == kStandardIcons) return S("Стандартные", "Standard");
    for (const Theme& entry : all_themes()) {
      if (entry.path == settings.icons && entry.icons) return entry.name;
    }
    return S("Из темы", "From the theme");
  }

  std::string theme_hint() const {
    return S("Темы PS3: положите файлы .p3t в /switch/SwitchXMB/themes",
             "PS3 themes: put .p3t files in /switch/SwitchXMB/themes");
  }

  // Reading dozens of small files takes the card a while: never in a frame.
  void scan_themes() {
    if (scanning || unpacking) return;
    if (scanner.joinable()) scanner.join();
    scanning = true;
    scanner = std::thread([this, language = russian] {
      platform.prepare_worker();
      post(inbox.scan, ThemeScan{list_themes(language), language, new_p3t_files()});
    });
  }

  // .p3t files are unpacked on a worker thread, after the start and when the
  // theme list opens.
  void unpack_themes() {
    if (unpacking) return;
    if (unpacker.joinable()) unpacker.join();
    unpacking = true;
    unpacked = false;
    unpacker = std::thread([this] {
      platform.prepare_worker();
      unpack_result = import_new_p3t();
      unpacked = true;
    });
  }
  void update_unpacking() {
    if (!unpacking || !unpacked) return;
    unpacker.join();
    unpacking = false;
    themes_known = false;
    for (const std::string& folder : unpack_result.renewed) {
      if (folder != settings.theme) continue;
      load_current_theme();
      if (settings.wallpaper.empty() && !theme.picture.empty()) {  // it has a background now
        settings = with_theme(settings, theme);
        settings_changed();
      }
    }
    for (Level& level : stack) {
      if (level.id == "themes") level.status = theme_hint();
    }
    refresh();
    if (!unpack_result.problem.empty()) {
      show_notice(S("Не открылась тема ", "Cannot open theme ") + unpack_result.problem);
    } else if (unpack_result.added > 0) {
      show_notice(S("Добавлено тем PS3: ", "PS3 themes added: ") + std::to_string(unpack_result.added));
    } else if (!unpack_result.renewed.empty()) {
      show_notice(S("Темы PS3 обновлены", "PS3 themes updated"));
    }
  }

  void save_current_theme() {
    std::string name;
    if (!platform.keyboard(S("Название темы", "Theme name"), name)) return;
    name = Library::clean_folder_name(name);
    if (name.empty()) return;
    for (const Theme& entry : all_themes()) {
      if (entry.path == std::string(kThemeDir) + "/" + name) {
        show_notice(S("Тема с таким названием уже есть", "A theme with this name already exists"));
        return;
      }
    }
    Theme made;
    made.name = name;
    made.top = day_top;
    made.bottom = day_bottom;
    made.has_wave = settings.color == kColorOfTheme && theme.has_wave;
    made.wave = theme.wave;
    made.ink = theme.ink;
    made.waves = settings.waves;
    made.speed = settings.wave_speed;
    made.brightness = settings.wave_brightness;
    made.sparks = settings.particles;
    made.panels = settings.panels;
    made.status = settings.status_style;
    made.icon_set = icon_root.empty() ? std::string(kStandardIcons)
                                      : icon_root.substr(0, icon_root.size() - std::strlen("/icons/"));
    const std::string folder = save_theme(made);
    const std::string picture = wallpaper();
    if (folder.empty() ||
        (!picture.empty() && !copy_file(picture, folder + "/background" + lower_extension(picture)))) {
      show_notice(S("Не удалось записать на SD-карту", "Could not write to the SD card"));
      return;
    }
    themes_known = false;
    settings.icons.clear();  // the theme remembers them
    settings = with_theme(settings, load_theme(folder, russian));
    settings_changed();
    show_notice(S("Тема сохранена", "Theme saved"));
  }

  std::vector<Item> theme_items() {
    std::vector<Item> out;
    const Icon dot = sys("ps3/menu_drivers");
    Item themes = action("themes", S("Тема", "Theme"),
                         S("Готовые темы, темы PS3 (.p3t) и свои.",
                           "Bundled themes, PS3 themes (.p3t) and your own."),
                         dot, {});
    themes.open = [this] { return theme_level(); };
    themes.value = theme.name.empty() ? S("Стандартная", "Standard") : theme.name;
    out.push_back(std::move(themes));
    Item icons = action("icons", S("Значки", "Icons"),
                        S("Набор значков из любой темы, в том числе PS3.",
                          "The icon set of any theme, PS3 themes included."),
                        dot, {});
    icons.open = [this] { return icon_level(); };
    icons.value = icons_name();
    out.push_back(std::move(icons));
    std::vector<std::pair<int, std::string>> colors{{kColorByMonth, S("Исходный", "Original")}};
    if (theme.has_colors) colors.push_back({kColorOfTheme, S("Из темы", "From the theme")});
    for (int i = 0; i < swatch_count(); ++i) colors.push_back({i, S(swatch(i).ru, swatch(i).en)});
    out.push_back(choice("color", S("Цвет", "Color"),
                         S("Цвет фона. Исходный меняется каждый месяц, как на PS3.",
                           "Background colour. Original changes every month, like on PS3."),
                         dot, &Settings::color, std::move(colors), true));
    out.push_back(choice("waves", S("Волны", "Waves"), {}, dot, &Settings::waves,
                         {{0, S("Лента", "Ribbon")},
                          {1, S("Шёлк", "Silk")},
                          {2, S("Нити", "Threads")},
                          {3, S("Сияние", "Aurora")},
                          {5, S("Прилив", "Tide")},
                          {6, S("Дюны", "Dunes")},
                          {7, S("Импульс", "Pulse")},
                          {8, S("Спираль", "Helix")},
                          {9, S("Изгиб", "Bend")},
                          {10, S("Дымка", "Haze")},
                          {11, S("Бриз", "Breeze")},
                          {kNoWaves, S("Без волн", "None")}}));
    // Only the rows that change the chosen background are offered.
    if (settings.waves != kNoWaves) {
      out.push_back(choice("speed", S("Скорость волн", "Wave speed"), {}, dot,
                           &Settings::wave_speed,
                           {{0, S("Стоят на месте", "Still")},
                            {50, S("Медленно", "Slow")},
                            {100, S("Обычно", "Normal")},
                            {160, S("Быстро", "Fast")}}));
      out.push_back(choice("bright", S("Яркость волн", "Wave brightness"), {}, dot,
                           &Settings::wave_brightness,
                           {{60, "60%"}, {80, "80%"}, {100, "100%"}, {120, "120%"}}));
      out.push_back(toggle("particles", S("Искры", "Sparkles"),
                           S("Мерцающие частицы вдоль волн.", "Glittering dust along the waves."),
                           dot, &Settings::particles));
      out.push_back(toggle("waves-over", S("Волны поверх картинок", "Waves over pictures"),
                           S("Волны остаются видны на фоне игр и вашей картинке.",
                             "Waves stay visible over game backgrounds and your picture."),
                           dot, &Settings::waves_over));
    }
    Item picture = folder("picture", S("Картинка на фоне", "Background picture"),
                          S("Снимок из альбома или файл из /switch/SwitchXMB/wallpapers.",
                            "A screenshot or a file from /switch/SwitchXMB/wallpapers."),
                          dot, &Impl::picture_items);
    picture.open = [this, open = picture.open] {
      Level level = open();
      level.mode = Mode::grid;
      level.cell_aspect = 16.0f / 9.0f;
      return level;
    };
    picture.value = wallpaper().empty() ? S("Нет", "None") : S("Есть", "Set");
    out.push_back(std::move(picture));
    out.push_back(choice("daynight", S("Время суток", "Time of day"),
                         S("Вечером и ночью фон темнеет.",
                           "The background gets darker in the evening and at night."),
                         dot, &Settings::day_night,
                         {{0, S("По часам", "By the clock")},
                          {1, S("День", "Day")},
                          {2, S("Утро", "Morning")},
                          {3, S("Сумерки", "Dusk")},
                          {4, S("Вечер", "Evening")},
                          {5, S("Ночь", "Night")}}));
    out.push_back(choice("panels", S("Панели", "Panels"),
                         S("Размытие делает фон под меню и окнами матовым, как стекло.",
                           "Frosted glass blurs the background under menus and windows."),
                         dot, &Settings::panels,
                         {{0, S("С размытием", "Frosted")}, {1, S("Прозрачные", "Clear")}}));
    out.push_back(action("save-theme", S("Сохранить как тему…", "Save as a theme…"),
                         S("Записывает нынешний вид в новую папку темы.",
                           "Writes the current look to a new theme folder."),
                         dot, [this] { save_current_theme(); }));
    return out;
  }

  void use_wallpaper(const std::string& path) {
    settings.wallpaper = path;
    settings.picture = 1;
    settings_changed();
    show_notice(S("Картинка стоит на фоне меню", "The picture is now the menu background"));
  }

  std::vector<Item> picture_items() {
    std::vector<Item> out;
    out.push_back(action("none", S("Без картинки", "No picture"), {}, sys("xmb/restart"), [this] {
      settings.picture = 0;
      settings.wallpaper.clear();
      settings_changed();
      show_notice(S("Картинка убрана", "The picture is removed"));
    }));
    const auto add = [&](const std::string& path, std::string title, std::string from) {
      Item item = action(path.c_str(), std::move(title), std::move(from),
                         Icon{path, false, true, 16.0f / 9.0f},
                         [this, path] { use_wallpaper(path); });
      item.star = settings.picture != 0 && settings.wallpaper == path;
      out.push_back(std::move(item));
    };
    for (const char* name : {"background.png", "background.jpg", "background.jpeg"}) {
      const std::string path = std::string(kDataDir) + "/" + name;
      if (file_exists(path)) add(path, name, "/switch/SwitchXMB");
    }
    for (const DirEntry& entry : list_directory(kWallpaperDir)) {
      const std::string ext = lower_extension(entry.name);
      if (entry.directory || (ext != ".png" && ext != ".jpg" && ext != ".jpeg")) continue;
      add(std::string(kWallpaperDir) + "/" + entry.name, entry.name, "/switch/SwitchXMB/wallpapers");
    }
    for (std::size_t i = 0; i < std::min<std::size_t>(photos.size(), 60); ++i) {
      add(photos[i].path, photo_title(photos[i].path), S("Альбом", "Album"));
    }
    return out;
  }

  // ------------------------------------------------------ console settings
  std::vector<Item> sleep_items() {
    std::vector<Item> out;
    const std::string minutes = S(" мин", " min");
    const std::string hours = S(" ч", " h");
    add_system(out, "sleep-handheld", S("Сон в портативном режиме", "Sleep in handheld mode"),
               S("Если никто не нажимает кнопки.", "When nobody presses a button."),
               SystemOption::sleep_handheld,
               {{0, "1" + minutes}, {1, "3" + minutes}, {2, "5" + minutes}, {3, "10" + minutes},
                {4, "30" + minutes}, {5, S("Никогда", "Never")}});
    add_system(out, "sleep-docked", S("Сон на телевизоре", "Sleep on TV"),
               S("Если консоль стоит в док-станции.", "While the console is docked."),
               SystemOption::sleep_docked,
               {{0, "1" + hours}, {1, "2" + hours}, {2, "3" + hours}, {3, "6" + hours},
                {4, "12" + hours}, {5, S("Никогда", "Never")}});
    add_system(out, "lock", S("Экран блокировки", "Lock screen"),
               S("После сна консоль ждёт трёх нажатий.", "Asks for three presses after sleep."),
               SystemOption::lock_screen, on_off());
    if (out.empty()) out.push_back(unavailable());
    return out;
  }

  Item unavailable() {
    return action("unavailable", S("Недоступно", "Unavailable"),
                  S("Консоль не даёт этой программе читать свои настройки.",
                    "The console does not let this program read its settings."),
                  sys("xmb/info"), {});
  }

  std::vector<Item> console_items() {
    std::vector<Item> out;
    const std::string restart = S("Может понадобиться перезапуск консоли.",
                                  "The console may need a restart.");
    Item name = action("nickname", S("Имя консоли", "Console name"),
                       S("Его видят телефоны и другие консоли рядом.",
                         "Phones and other consoles nearby see it."),
                       sys("ps3/menu_drivers"), [this] {
      std::string text = platform.system_info().nickname;
      if (!platform.keyboard(S("Имя консоли", "Console name"), text) || text.empty()) return;
      const std::string error = platform.set_nickname(text);
      if (!error.empty()) {
        message(S("Консоль не приняла имя", "The console refused the name"),
                S("Код ошибки: ", "Error code: ") + error);
      }
      refresh();
    });
    name.value = platform.system_info().nickname;
    if (!name.value.empty()) out.push_back(std::move(name));
    add_system(out, "system-theme", S("Тема системных окон", "System windows theme"),
               S("Клавиатура, альбом и меню HOME. ", "Keyboard, album and HOME Menu. ") + restart,
               SystemOption::system_theme, {{0, S("Светлая", "Light")}, {1, S("Тёмная", "Dark")}});
    add_system(out, "album-storage", S("Куда сохранять снимки", "Save screenshots to"), {},
               SystemOption::album_storage,
               {{1, S("SD-карта", "SD card")}, {0, S("Память консоли", "Console memory")}});
    add_system(out, "vibration", S("Сила вибрации", "Vibration strength"), {},
               SystemOption::vibration, percents());
    add_system(out, "auto-download", S("Автообновление игр", "Update games automatically"),
               S("Консоль скачивает обновления игр сама.", "The console downloads game updates."),
               SystemOption::auto_download, on_off());
    add_system(out, "auto-firmware", S("Автозагрузка прошивки", "Download system updates"),
               S("Если на консоли кастомная прошивка, проверьте её совместимость до обновления.",
                 "With custom firmware, check that it supports a new version before updating."),
               SystemOption::auto_firmware, on_off());
    add_system(out, "error-reports", S("Отправка отчётов", "Send error reports"),
               S("Сведения об ошибках уходят в Nintendo.", "Error information goes to Nintendo."),
               SystemOption::error_reports, on_off());
    add_system(out, "usb3", S("USB 3.0 в док-станции", "USB 3.0 in the dock"),
               S("Быстрее, но может мешать беспроводным контроллерам. ",
                 "Faster, but can disturb wireless controllers. ") + restart,
               SystemOption::usb3, on_off());
    out.push_back(action("mii", S("Редактор Mii", "Mii editor"), {}, sys("ps3/menu_user"),
                         [this] { run_action(SystemAction::mii); }));
    return out;
  }

  std::vector<std::pair<int, std::string>> sort_values() const {
    return {{0, S("По последнему запуску", "Last played")},
            {1, S("По названию", "Title")},
            {2, S("По времени в игре", "Play time")},
            {3, S("По издателю", "Publisher")}};
  }
  std::vector<std::pair<int, std::string>> view_values() const {
    return {{0, S("Список", "List")},
            {1, S("Сетка", "Grid")},
            {2, S("Карусель обложек", "Cover flow")}};
  }

  std::vector<Item> library_items() {
    std::vector<Item> out;
    const Icon dot = sys("ps3/menu_drivers");
    out.push_back(choice("sort", S("Порядок игр", "Sort games"),
                         S("Закреплённые игры всегда стоят первыми.",
                           "Pinned games always come first."),
                         dot, &Settings::sort, sort_values()));
    out.push_back(choice("view", S("Вид папок", "Folder view"),
                         S("Как показывать «Все игры» и ваши папки.",
                           "How All Games and your folders are shown."),
                         dot, &Settings::game_view, view_values()));
    Item hidden = folder("hidden", S("Скрытые игры", "Hidden games"),
                         S("Нажмите A на игре, чтобы вернуть её в список.",
                           "Press A on a game to put it back on the list."),
                         dot, &Impl::hidden_items);
    std::size_t count = 0;
    for (const TitleInfo& title : titles) count += library.hidden(title.id) ? 1 : 0;
    hidden.value = std::to_string(count);
    if (count == 0) {
      hidden.open = nullptr;
      hidden.act = [this] { show_notice(S("Скрытых игр нет", "There are no hidden games")); };
    }
    out.push_back(std::move(hidden));
    out.push_back(toggle("art", S("Фон выбранной игры", "Game background"),
                         S("Показывает картинку из /switch/SwitchXMB/titles/<ID>/background.png "
                           "или из SteamGridDB.",
                           "Shows /switch/SwitchXMB/titles/<ID>/background.png or SteamGridDB art."),
                         dot, &Settings::game_art));
    out.push_back(choice("video", S("Видео выбранной игры", "Game video"),
                         S("Ролик выбирается в параметрах игры: X → Оформление → Видео.",
                           "Choose a film in the game options: X → Artwork → Video."),
                         dot, &Settings::game_video,
                         {{0, S("Выкл.", "Off")},
                          {1, S("Справа", "On the right")},
                          {2, S("Фоном", "Behind the menu")}}));
    if (settings.game_video != 0) {
      out.push_back(choice("video-sound", S("Звук видео", "Video sound"),
                           S("Пока идёт ролик со звуком, музыка игры молчит.",
                             "Game music is silent while a film with sound plays."),
                           dot, &Settings::video_sound,
                           {{0, S("Выкл.", "Off")},
                            {1, S("Тихо", "Low")},
                            {2, S("Обычно", "Normal")},
                            {3, S("Громко", "High")}}));
    }
    out.push_back(toggle("focus-blur", S("Фокус на игре", "Focus on the game"),
                         S("Когда курсор стоит на игре, фон размывается, а остальные строки гаснут.",
                           "While the cursor rests on a game, the background blurs and other rows fade."),
                         dot, &Settings::focus_blur));
    out.push_back(toggle("big-cover", S("Большая обложка", "Large cover"),
                         S("Обложка выбранной игры справа от списка.",
                           "Cover of the focused game to the right of the list."),
                         dot, &Settings::big_cover));
    out.push_back(choice("auto-art", S("Автозагрузка фонов", "Download backgrounds"),
                         S("Ищет фон по названию игры. Название отправляется на выбранные сайты: "
                           "steamgriddb.com (нужен ключ), Steam и Nintendo.",
                           "Looks for a background by game name. The name is sent to the chosen "
                           "sites: steamgriddb.com (needs a key), Steam and Nintendo."),
                         dot, &Settings::auto_art,
                         {{0, S("Выкл.", "Off")},
                          {1, S("SteamGridDB", "SteamGridDB")},
                          {2, S("Все источники", "All sources")}}));
    Item key = action("sgdb-key", S("Ключ SteamGridDB", "SteamGridDB key"),
                      S("Бесплатный ключ: steamgriddb.com → Preferences → API.",
                        "Free key: steamgriddb.com → Preferences → API."),
                      dot, [this] {
      std::string text = settings.steamgriddb_key;
      if (!platform.keyboard(S("Ключ API SteamGridDB", "SteamGridDB API key"), text)) return;
      std::erase_if(text, [](char c) { return static_cast<unsigned char>(c) <= ' '; });
      settings.steamgriddb_key = text;
      settings_changed();
      show_notice(S("Ключ сохранён", "Key saved"));
    });
    key.value = settings.steamgriddb_key.empty() ? S("Не указан", "Not set") : S("Указан", "Set");
    out.push_back(std::move(key));
    return out;
  }

  std::vector<Item> hidden_items() {
    std::vector<TitleInfo> list;
    for (const TitleInfo& title : titles) {
      if (library.hidden(title.id)) list.push_back(title);
    }
    library.sort(list, 1);
    std::vector<Item> out;
    for (const TitleInfo& title : list) {
      Item item = title_item(title);
      item.act = [this, id = title.id] {
        library.set_hidden(id, false);
        library_changed();
      };
      out.push_back(std::move(item));
    }
    return out;
  }

  std::vector<Item> display_items() {
    std::vector<Item> out;
    const Icon dot = sys("ps3/menu_drivers");
    const int brightness = platform.brightness();
    if (brightness >= 0) {
      Item item = action("brightness", S("Яркость экрана", "Screen brightness"),
                         S("Яркость экрана консоли в портативном режиме.",
                           "Brightness of the console's own screen."),
                         dot, [this] { choose_brightness(); });
      item.value = std::to_string(brightness) + "%";
      out.push_back(std::move(item));
    }
    add_system(out, "auto-brightness", S("Автояркость", "Auto-brightness"),
               S("Экран подстраивается под освещение.", "The screen adapts to the room."),
               SystemOption::auto_brightness, on_off());
    out.push_back(choice("status", S("Строка состояния", "Status bar"), {}, dot,
                         &Settings::status_style,
                         {{0, S("Рамка, как на PS3", "PS3 frame")},
                          {1, S("Без рамки", "Plain")},
                          {2, S("Полоса", "Strip")}}));
    out.push_back(toggle("percent", S("Заряд в процентах", "Battery percentage"), {}, dot,
                         &Settings::battery_percent));
    out.push_back(toggle("hints", S("Подсказки кнопок", "Button hints"), {}, dot,
                         &Settings::hints));
    out.push_back(choice("scale", S("Качество фона", "Background quality"),
                         S("«Авто» снижает разрешение волн, если кадры не успевают. "
                           "Текст и значки всегда чёткие.",
                           "Auto lowers the wave resolution when frames are late. Text and "
                           "icons always stay sharp."),
                         dot, &Settings::render_scale,
                         {{0, S("Авто", "Auto")}, {100, "100%"}, {75, "75%"}, {50, "50%"}}));
    out.push_back(toggle("aa", S("Сглаживание волн", "Wave anti-aliasing"), {}, dot,
                         &Settings::antialias));
    return out;
  }

  void choose_brightness() {
    const int before = platform.brightness();
    Panel panel;
    panel.title = S("Яркость экрана", "Screen brightness");
    int nearest = 1000;
    for (int value = 10; value <= 100; value += 10) {
      Option option;
      option.label = std::to_string(value) + "%";
      option.preview = [this, value] { platform.set_brightness(value); };
      option.act = [this, value] {
        platform.set_brightness(value);
        refresh();
      };
      if (std::abs(value - before) < nearest) {
        nearest = std::abs(value - before);
        panel.selected = static_cast<int>(panel.options.size());
      }
      panel.options.push_back(std::move(option));
    }
    panel.cancel = [this, before] { platform.set_brightness(before); };
    open_panel(std::move(panel));
  }

  std::vector<Item> sound_items() {
    const Icon dot = sys("ps3/menu_drivers");
    const std::vector<std::pair<int, std::string>> volumes{{0, S("Выключено", "Off")},
                                                           {1, S("Тихо", "Low")},
                                                           {2, S("Обычно", "Normal")},
                                                           {3, S("Громко", "High")}};
    std::vector<Item> out;
    add_system(out, "volume", S("Громкость консоли", "Console volume"),
               S("Для динамиков, наушников или телевизора — что подключено сейчас.",
                 "For the speakers, headphones or TV in use now."),
               SystemOption::volume, percents(), true);
    out.push_back(choice("ui-volume", S("Звуки интерфейса", "Interface sounds"), {}, dot,
                         &Settings::ui_volume, volumes));
    out.push_back(choice("music-volume", S("Громкость музыки", "Music volume"), {}, dot,
                         &Settings::music_volume, volumes));
    out.push_back(toggle("game-music", S("Музыка выбранной игры", "Game music"),
                         S("Играет /switch/SwitchXMB/titles/<ID>/music.ogg (или .mp3, .flac), "
                           "пока игра выбрана.",
                           "Plays /switch/SwitchXMB/titles/<ID>/music.ogg (or .mp3, .flac) "
                           "while the game is focused."),
                         dot, &Settings::game_music));
    return out;
  }

  std::vector<Item> clock_items() {
    const Icon dot = sys("ps3/menu_drivers");
    std::vector<Item> out;
    out.push_back(choice("clock24", S("Формат времени", "Time format"), {}, dot,
                         &Settings::clock_24h,
                         {{1, S("24 часа", "24-hour")}, {0, S("12 часов", "12-hour")}}));
    out.push_back(choice("date", S("Формат даты", "Date format"), {}, dot,
                         &Settings::date_format,
                         {{0, S("День/месяц", "Day/month")},
                          {1, S("Месяц/день", "Month/day")},
                          {2, S("Не показывать", "Hidden")}}));
    add_system(out, "auto-clock", S("Время из интернета", "Set clock from the internet"), {},
               SystemOption::auto_clock, on_off());
    return out;
  }

  std::vector<Item> menu_items() {
    const Icon dot = sys("ps3/menu_drivers");
    std::vector<Item> out;
    out.push_back(choice("language", S("Язык", "Language"), {}, dot, &Settings::language,
                         {{0, S("Как в системе", "System")}, {1, "Русский"}, {2, "English"}}));
    out.push_back(choice("font", S("Шрифт", "Font"),
                         S("Изменится после перезапуска SwitchXMB.",
                           "Takes effect after restarting SwitchXMB."),
                         dot, &Settings::system_font,
                         {{1, S("Системный", "Console")}, {0, "Play"}}));
    out.push_back(choice("startup", S("Заставка", "Startup screen"), {}, dot,
                         &Settings::startup,
                         {{0, S("Выключена", "Off")},
                          {1, S("Короткая", "Short")},
                          {2, S("Полная, как на PS3", "Full, like on PS3")}}));
    out.push_back(toggle("photo", S("Раздел «Фото»", "Photo category"),
                         S("Снимки экрана из альбома на SD-карте.",
                           "Screenshots from the album on the SD card."),
                         dot, &Settings::show_photo));
    out.push_back(toggle("music", S("Раздел «Музыка»", "Music category"),
                         S("Файлы из /music и /switch/SwitchXMB/music.",
                           "Files from /music and /switch/SwitchXMB/music."),
                         dot, &Settings::show_music));
    return out;
  }

  void show_system_info() {
    const SystemInfo info = platform.system_info();
    Dialog box;
    box.icon = sys("xmb/info");
    const auto row = [&](const char* ru, const char* en, std::string value) {
      box.rows.push_back({L(ru, en), value.empty() ? std::string("—") : std::move(value)});
    };
    const auto storage = [&](std::uint64_t free, std::uint64_t total) -> std::string {
      if (total == 0) return {};
      return bytes_text(free) + S(" свободно из ", " free of ") + bytes_text(total);
    };
    row("SwitchXMB", "SwitchXMB", kVersion);
    row("Консоль", "Console", info.nickname);
    row("Прошивка", "Firmware", info.firmware);
    row("SD-карта", "SD card", storage(info.sd_free, info.sd_total));
    row("Память консоли", "Console memory", storage(info.nand_free, info.nand_total));
    row("IP-адрес", "IP address", info.ip);
    row("Режим запуска", "Run mode",
        platform.application_mode() ? S("Приложение (полный доступ)", "Application (full access)")
                                    : S("Апплет (часть функций ограничена)", "Applet (limited)"));
    open_dialog(std::move(box));
  }

  // --------------------------------------------------------------- games
  Item title_item(const TitleInfo& title) {
    Item item;
    char key[32];
    std::snprintf(key, sizeof(key), "%016llx", static_cast<unsigned long long>(title.id));
    item.key = key;
    item.title = title.name;
    item.sub = title.author;
    const std::string played = play_time(title.play_seconds);
    if (!played.empty()) {
      if (!item.sub.empty()) item.sub += "  ·  ";
      item.sub += played;
    }
    const auto own = own_icons.find(title.id);
    item.icon = {own != own_icons.end() ? own->second : title.icon, false, true};
    item.title_id = title.id;
    item.star = library.favorite(title.id);
    item.act = [this, id = title.id] { launch_title(id); };
    item.options = [this, id = title.id] { return title_options(id); };
    return item;
  }

  Options title_options(std::uint64_t id) {
    Options out;
    out.push_back({S("Запустить", "Start"), [this, id] { launch_title(id); }});
    out.push_back({library.favorite(id) ? S("Открепить", "Unpin") : S("Закрепить", "Pin"),
                   [this, id] {
      library.set_favorite(id, !library.favorite(id));
      library_changed();
    }});
    Option move;
    move.label = S("Переместить в папку", "Move to folder");
    move.more = [this, id] { return folder_options(id); };
    out.push_back(std::move(move));
    Option sort;
    sort.label = S("Упорядочить", "Sort by");
    sort.more = [this] { return sort_options(); };
    out.push_back(std::move(sort));
    Option look;
    look.label = S("Оформление", "Artwork");
    look.more = [this, id] {
      Options kinds;
      kinds.push_back({S("Обложка", "Cover"), [this, id] { open_picker(id, ArtKind::icon); }});
      kinds.push_back({S("Фон", "Background"), [this, id] { open_picker(id, ArtKind::background); }});
      kinds.push_back({S("Видео", "Video"), [this, id] { open_picker(id, ArtKind::video); }});
      return kinds;
    };
    out.push_back(std::move(look));
    if (!find_video(id).empty()) {
      out.push_back({S("Смотреть видео", "Watch the video"), [this, id] { open_cinema(id); }});
    }
    out.push_back({library.hidden(id) ? S("Вернуть в список", "Show") : S("Скрыть", "Hide"),
                   [this, id] {
      const bool hide = !library.hidden(id);
      library.set_hidden(id, hide);
      library_changed();
      if (hide) {
        show_notice(S("Скрыто. Вернуть: Настройки → Настройки игр",
                      "Hidden. Restore it in Settings → Game Settings"));
      }
    }});
    out.push_back({S("Информация", "Information"), [this, id] { show_title_info(id); }});
    out.push_back({S("Удалить с консоли", "Delete from console"), [this, id] { delete_title(id); }});
    return out;
  }

  void delete_title(std::uint64_t id) {
    const TitleInfo* title = find_title(id);
    if (title == nullptr) return;
    confirm(S("Удалить «", "Delete \"") + title->name +
                S("» с консоли вместе с обновлениями и дополнениями? Сохранения останутся. "
                  "Чтобы вернуть игру, её придётся установить заново.",
                  "\" from the console with its updates and add-ons? Save data stays. To play "
                  "again you will have to install the game again."),
            S("Удалить", "Delete"), [this, id] {
      const std::string error = platform.delete_title(id);
      if (!error.empty()) {
        message(S("Не удалось удалить игру", "The game could not be deleted"),
                S("Код ошибки: ", "Error code: ") + error);
        return;
      }
      std::erase_if(titles, [id](const TitleInfo& entry) { return entry.id == id; });
      refresh();
      show_notice(S("Игра удалена", "The game is deleted"));
    });
  }

  // ------------------------------------------------------------- artwork
  static constexpr std::array<const char*, 4> kPickedTypes{".png", ".jpg", ".mp4", ".jpeg"};

  void open_picker(std::uint64_t id, ArtKind kind) {
    const TitleInfo* title = find_title(id);
    if (title == nullptr) return;
    picker = Picker{id, kind, title->name, {}, true};
    Level level;
    level.id = std::string("art-") + kind_name(kind);
    level.mode = Mode::grid;
    level.cell_aspect = kind == ArtKind::icon ? 1.0f : 16.0f / 9.0f;
    level.items = picker_items();
    level.rebuild = [this] { return picker_items(); };
    open_level(std::move(level));
    platform.art_search(kind, picker->query);
  }

  std::vector<Item> picker_items() {
    std::vector<Item> out;
    if (!picker) return out;
    const std::uint64_t id = picker->id;
    const ArtKind kind = picker->kind;
    const float aspect = kind == ArtKind::icon ? 1.0f : 16.0f / 9.0f;
    const auto options = [this] {
      Options rows;
      rows.push_back({S("Искать по другому названию…", "Search for another name…"), [this] {
        if (!picker) return;
        std::string text = picker->query;
        if (!platform.keyboard(S("Название игры", "Game name"), text) || text.empty()) return;
        picker->query = text;
        picker->found.clear();
        picker->searching = true;
        platform.art_search(picker->kind, text);
        refresh();
      }});
      return rows;
    };
    out.push_back(action("standard", kind == ArtKind::video ? S("Без видео", "No video")
                                                            : S("Стандартное", "Standard"),
                         S("Убирает выбранное раньше. Ваши собственные файлы остаются.",
                           "Removes an earlier choice. Your own files stay."),
                         sys("xmb/restart"), [this, id, kind] {
      remove_picked(id, kind);
      artwork_changed(id, S("Возвращён обычный вид", "Back to the standard look"));
    }));
    const auto local = [&](const std::string& path, std::string label, std::string from) {
      if (path.empty()) return;
      out.push_back(action(path.c_str(), std::move(label), std::move(from),
                           Icon{path, false, true, aspect}, [this, id, kind, path] {
        const std::string folder = title_folder_of(id);
        mkdir(folder.c_str(), 0777);
        remove_picked(id, kind);
        const bool ok = copy_file(path, folder + "/picked_" + kind_name(kind) + lower_extension(path));
        artwork_changed(id, ok ? S("Готово", "Done")
                               : S("Не удалось записать на SD-карту", "Could not write to the SD card"));
      }));
    };
    if (kind == ArtKind::icon) {
      const TitleInfo* title = find_title(id);
      if (title != nullptr) local(title->icon, S("Значок игры", "Game icon"), S("Консоль", "Console"));
    }
    for (const ArtItem& found : picker->found) {
      Item item = action(found.url.c_str(), found.label, found.source,
                         Icon{found.thumb, false, true, aspect}, [this, id, found] {
        if (fetch) {
          show_notice(S("Дождитесь конца загрузки", "Wait for the download to finish"));
          return;
        }
        const std::string folder = title_folder_of(id);
        mkdir(folder.c_str(), 0777);
        fetch = Fetch{id, found.kind};
        platform.art_fetch(found, folder + "/new_" + kind_name(found.kind));
      });
      out.push_back(std::move(item));
    }
    if (kind == ArtKind::background) {
      for (std::size_t i = 0; i < std::min<std::size_t>(photos.size(), 15); ++i) {
        local(photos[i].path, photo_title(photos[i].path), S("Альбом", "Album"));
      }
    }
    for (Item& item : out) item.options = options;
    return out;
  }

  void remove_picked(std::uint64_t id, ArtKind kind) {
    if (kind == ArtKind::video) stop_video();
    for (const char* type : kPickedTypes) {
      const std::string path = title_folder_of(id) + "/picked_" + kind_name(kind) + type;
      if (!file_exists(path)) continue;
      std::remove(path.c_str());
      textures.forget(path);
    }
    if (kind == ArtKind::video) std::remove((title_folder_of(id) + "/picked_video.m4a").c_str());
  }

  // Shows the new choice and returns to the game.
  void artwork_changed(std::uint64_t id, std::string text) {
    std::string icon = find_icon(id);
    if (icon.empty()) {
      own_icons.erase(id);
    } else {
      own_icons[id] = std::move(icon);
    }
    if (art_shown.starts_with(title_folder_of(id))) art_shown.clear();
    if (picker && !stack.empty() && stack.back().id.starts_with("art-")) go_back();
    focus_done = false;
    refresh();
    show_notice(std::move(text));
  }

  void update_artwork() {
    Level* level = !stack.empty() && stack.back().id.starts_with("art-") ? &stack.back() : nullptr;
    if (picker && level == nullptr) {
      platform.art_cancel();
      picker.reset();
    }
    if (picker) {
      const std::size_t before = picker->found.size();
      const bool searching = platform.art_results(picker->found);
      if (before != picker->found.size() || searching != picker->searching) {
        picker->searching = searching;
        refresh();
        level = &stack.back();
      }
    }
    const ArtDownload download = fetch ? platform.art_download() : ArtDownload{};
    if (level != nullptr) {
      if (fetch) {
        level->status = S("Скачивание", "Downloading") +
                        (download.percent > 0 ? " " + std::to_string(download.percent) + "%" : "…");
      } else if (picker->searching) {
        level->status = S("Поиск в интернете…", "Searching the internet…");
      } else if (picker->found.empty()) {
        level->status = S("В интернете ничего не нашлось. X: искать по другому названию",
                          "Nothing found online. X: search for another name");
      } else {
        level->status.clear();
      }
    }
    if (!fetch || download.state == ArtDownload::State::running) return;
    const Fetch done = *std::exchange(fetch, std::nullopt);
    const std::string stem = title_folder_of(done.id) + "/new_" + kind_name(done.kind);
    for (const char* type : kPickedTypes) {
      if (!file_exists(stem + type)) continue;
      if (download.state != ArtDownload::State::done) {
        std::remove((stem + type).c_str());
        continue;
      }
      remove_picked(done.id, done.kind);
      const std::string to = title_folder_of(done.id) + "/picked_" + kind_name(done.kind) + type;
      if (std::rename((stem + type).c_str(), to.c_str()) != 0) continue;
      if (done.kind == ArtKind::video && file_exists(stem + ".m4a")) {  // the sound of the film
        std::rename((stem + ".m4a").c_str(), (title_folder_of(done.id) + "/picked_video.m4a").c_str());
      }
      artwork_changed(done.id, S("Готово", "Done"));
      return;
    }
    show_notice(S("Не удалось скачать", "The download failed"));
  }

  void stop_video() {
    video.stop();
    video_path.clear();
    video_ready = false;
    video_t = 0.0f;
  }

  Options sort_options() {
    Options out;
    for (const auto& [value, label] : sort_values()) {
      Option option;
      option.label = label;
      option.checked = settings.sort == value;
      option.act = [this, value = value] {
        settings.sort = value;
        settings_changed();
        if (!columns.empty() && stack.empty()) focus_first_game(active());
      };
      out.push_back(std::move(option));
    }
    return out;
  }

  Options folder_options(std::uint64_t id) {
    Options out;
    const std::string current = library.folder_of(id);
    if (!current.empty()) {
      out.push_back({S("Убрать из папки", "Take out of folder"), [this, id] {
        library.set_folder(id, {});
        library_changed();
      }});
    }
    for (const std::string& name : library.folders()) {
      Option option;
      option.label = name;
      option.checked = name == current;
      option.act = [this, id, name] {
        library.set_folder(id, name);
        library_changed();
      };
      out.push_back(std::move(option));
    }
    out.push_back({S("Новая папка…", "New folder…"), [this, id] {
      const std::string name = ask_folder_name({});
      if (name.empty()) return;
      library.set_folder(id, name);
      library_changed();
    }});
    return out;
  }

  Mode folder_mode() const {
    return settings.game_view == 2   ? Mode::cover
           : settings.game_view == 1 ? Mode::grid
                                     : Mode::list;
  }

  // `folder` empty: every visible game.
  std::vector<Item> titles_in(const std::string& name) {
    std::vector<TitleInfo> list;
    for (const TitleInfo& title : titles) {
      if (library.hidden(title.id)) continue;
      if (!name.empty() && library.folder_of(title.id) != name) continue;
      list.push_back(title);
    }
    library.sort(list, settings.sort);
    std::vector<Item> out;
    for (const TitleInfo& title : list) out.push_back(title_item(title));
    return out;
  }

  Item title_folder(const std::string& key, const std::string& title, Icon icon,
                    const std::string& name, std::size_t count) {
    Item item;
    item.key = key;
    item.title = title;
    item.sub = count_text(count);
    item.icon = std::move(icon);
    item.open = [this, key, name] {
      Level level;
      level.id = key;
      level.mode = folder_mode();
      level.items = titles_in(name);
      level.rebuild = [this, name] { return titles_in(name); };
      return level;
    };
    return item;
  }

  std::vector<Item> game_items() {
    std::vector<Item> out;
    std::vector<TitleInfo> loose;
    std::map<std::string, std::size_t> counts;
    std::size_t total = 0;
    for (const TitleInfo& title : titles) {
      if (library.hidden(title.id)) continue;
      ++total;
      const std::string name = library.folder_of(title.id);
      if (name.empty()) {
        loose.push_back(title);
      } else {
        ++counts[name];
      }
    }
    if (total > 0) {
      out.push_back(title_folder("all", S("Все игры", "All Games"), sys("xmb/allgames"), {}, total));
      out.back().options = [this] {
        Options options;
        Option view;
        view.label = S("Вид", "View");
        view.more = [this] {
          Options views;
          for (const auto& [value, label] : view_values()) {
            Option option;
            option.label = label;
            option.checked = settings.game_view == value;
            option.act = [this, value = value] {
              settings.game_view = value;
              settings_changed();
            };
            views.push_back(std::move(option));
          }
          return views;
        };
        options.push_back(std::move(view));
        Option sort;
        sort.label = S("Упорядочить", "Sort by");
        sort.more = [this] { return sort_options(); };
        options.push_back(std::move(sort));
        return options;
      };
    }
    for (const std::string& name : library.folders()) {
      const auto found = counts.find(name);
      if (found == counts.end()) continue;  // empty folders stay out of the way
      Item item = title_folder("folder:" + name, name, sys("icon_files_folder"), name,
                               found->second);
      item.options = [this, name] {
        Options options;
        options.push_back({S("Переименовать", "Rename"), [this, name] {
          const std::string to = ask_folder_name(name);
          if (to.empty() || to == name) return;
          if (!library.rename_folder(name, to)) {
            show_notice(S("Такая папка уже есть", "This folder already exists"));
            return;
          }
          library_changed();
        }});
        options.push_back({S("Расформировать папку", "Remove folder"), [this, name] {
          confirm(S("Игры вернутся в общий список. Убрать папку «", "The games return to the "
                    "main list. Remove the folder \"") + name + S("»?", "\"?"),
                  S("Убрать", "Remove"), [this, name] {
            library.remove_folder(name);
            library_changed();
          });
        }});
        return options;
      };
      out.push_back(std::move(item));
    }
    library.sort(loose, settings.sort);
    for (const TitleInfo& title : loose) out.push_back(title_item(title));
    return out;
  }

  // ---------------------------------------------------------------- apps
  std::vector<Item> app_items() {
    std::vector<Item> out;
    out.push_back(action("album", S("Альбом", "Album"),
                         S("Системный альбом: снимки экрана и видео.",
                           "The console's album: screenshots and videos."),
                         sys("ps3/images"), [this] { run_action(SystemAction::album); }));
    for (const HomebrewInfo& app : homebrew) {
      Item item;
      item.key = "app:" + app.path;
      item.title = app.name;
      item.sub = app.author;
      if (!app.version.empty()) item.sub += (item.sub.empty() ? "" : "  ·  ") + app.version;
      item.icon = app.icon.empty() ? sys("xmb/apps") : Icon{app.icon, false, true};
      item.act = [this, path = app.path] { launch_homebrew(path); };
      item.options = [this, app] {
        Options options;
        options.push_back({S("Запустить", "Start"), [this, path = app.path] {
          launch_homebrew(path);
        }});
        options.push_back({S("Информация", "Information"), [this, app] {
          Dialog box;
          box.icon = app.icon.empty() ? sys("xmb/apps") : Icon{app.icon, false, true};
          box.rows = {{S("Название", "Title"), app.name},
                      {S("Автор", "Author"), app.author},
                      {S("Версия", "Version"), app.version},
                      {S("Файл", "File"), app.path}};
          std::erase_if(box.rows, [](const auto& row) { return row.second.empty(); });
          open_dialog(std::move(box));
        }});
        return options;
      };
      out.push_back(std::move(item));
    }
    return out;
  }

  std::vector<Item> network_items() {
    std::vector<Item> out;
    out.push_back(action("status", S("Состояние подключения", "Connection status"), {},
                         badge("xmb/globe"), [this] {
      const SystemInfo info = platform.system_info();
      const DeviceStatus now = platform.status();
      Dialog box;
      box.icon = sys("xmb/globe");
      box.rows = {{S("Подключение", "Connection"),
                   now.network == 1   ? "Wi-Fi"
                   : now.network == 2 ? S("Кабель", "Cable")
                                      : S("Нет", "None")},
                  {S("IP-адрес", "IP address"), info.ip.empty() ? "—" : info.ip}};
      open_dialog(std::move(box));
    }));
    out.push_back(action("setup", S("Настроить подключение", "Set up the connection"),
                         S("Если сети нет, откроется системное окно выбора Wi-Fi.",
                           "Without a connection the console's Wi-Fi window opens."),
                         badge("categories/icon_category_network"), [this] {
      run_action(SystemAction::internet);
    }));
    add_system(out, "wireless", S("Беспроводная связь", "Wireless communication"),
               S("«Выкл.» — режим полёта: Wi-Fi не работает.", "Off is airplane mode: no Wi-Fi."),
               SystemOption::wireless, on_off());
    add_system(out, "bluetooth", "Bluetooth",
               S("Нужен беспроводным контроллерам и наушникам.",
                 "Wireless controllers and headphones need it."),
               SystemOption::bluetooth, on_off());
    add_system(out, "nfc", "NFC", S("Нужен для amiibo.", "Needed for amiibo."), SystemOption::nfc,
               on_off());
    const auto site = [&](const char* key, std::string title, std::string sub, Icon icon,
                          std::string url) {
      out.push_back(action(key, std::move(title), std::move(sub), std::move(icon),
                           [this, url] { run_action(SystemAction::browser, url); }));
    };
    site("browser", S("Интернет-браузер", "Internet browser"),
         S("Системный браузер консоли.", "The console's own browser."),
         sys("theme/icon_browser"), "https://www.google.com/");
    site("youtube", "YouTube", S("Открывается в браузере консоли.", "Opens in the console's browser."),
         sys("ps3/movies"), "https://m.youtube.com/");
    return out;
  }

  // --------------------------------------------------------------- media
  static std::string photo_title(const std::string& path) {
    std::string name = path.substr(path.rfind('/') + 1);
    // Album names start with YYYYMMDDhhmmss.
    if (name.size() >= 14 && std::all_of(name.begin(), name.begin() + 14,
                                         [](char c) { return c >= '0' && c <= '9'; })) {
      name = name.substr(6, 2) + "." + name.substr(4, 2) + "." + name.substr(0, 4) + "  " +
             name.substr(8, 2) + ":" + name.substr(10, 2);
    }
    return name;
  }

  Item photo_item(const std::vector<Photo>& list, int index) {
    Item item;
    const Photo& photo = list[static_cast<std::size_t>(index)];
    item.key = photo.path;
    item.title = photo_title(photo.path);
    item.icon = {photo.path, false, true, 16.0f / 9.0f};
    item.act = [this, list, index] {
      viewer = list;
      viewer_index = index;
      viewer_open = true;
    };
    item.options = [this, path = photo.path] {
      Options rows;
      rows.push_back({S("Поставить на фон меню", "Use as menu background"),
                      [this, path] { use_wallpaper(path); }});
      return rows;
    };
    return item;
  }

  std::vector<Item> photo_items() {
    std::vector<Item> out;
    out.push_back(action("album", S("Альбом", "Album"),
                         S("Системный альбом: снимки экрана и видео.",
                           "The console's album: screenshots and videos."),
                         sys("ps3/images"), [this] { run_action(SystemAction::album); }));
    std::map<std::string, std::vector<Photo>, std::greater<>> days;
    for (const Photo& photo : photos) days[photo.day].push_back(photo);
    for (const auto& [day, list] : days) {
      Item item;
      item.key = "day:" + day;
      item.title = day.substr(8) + "." + day.substr(5, 2) + "." + day.substr(0, 4);
      item.sub = S("Снимков: ", "Pictures: ") + std::to_string(list.size());
      item.icon = {list.front().path, false, true, 16.0f / 9.0f};
      item.open = [this, list = list, day = day] {
        Level level;
        level.id = "day:" + day;
        level.mode = Mode::grid;
        level.cell_aspect = 16.0f / 9.0f;
        for (std::size_t i = 0; i < list.size(); ++i) {
          level.items.push_back(photo_item(list, static_cast<int>(i)));
        }
        return level;
      };
      out.push_back(std::move(item));
    }
    return out;
  }

  std::vector<Item> music_items() {
    std::vector<Item> out;
    for (const Track& track : tracks) {
      Item item;
      item.key = track.path;
      item.title = track.title;
      item.icon = sys("ps3/music");
      const bool current = playing == track.path;
      item.value = current ? S("Играет", "Playing") : std::string{};
      item.sub = current ? S("A: остановить", "A: stop") : S("A: слушать", "A: play");
      item.act = [this, path = track.path] {
        playing = playing == path ? std::string{} : path;
        if (playing.empty()) {
          platform.music_stop();
        } else {
          platform.music_play(playing, false);
        }
        refresh();
      };
      out.push_back(std::move(item));
    }
    return out;
  }

  Item content_row(const maxmb::content_item& entry) {
    Item item;
    item.key = entry.folder + "/" + entry.file_name + entry.title;
    item.title = entry.title;
    const std::string ext = lower_extension(entry.file);
    if (!entry.assets.icon.empty()) {
      item.icon = {entry.assets.icon, false, true};
    } else if (entry.kind == maxmb::item_kind::photo) {
      item.icon = {entry.file, false, true, 16.0f / 9.0f};
    } else {
      item.icon = sys(entry.kind == maxmb::item_kind::music   ? "ps3/music"
                      : entry.kind == maxmb::item_kind::video ? "ps3/movies"
                                                              : "categories/icon_category_game");
    }
    if (entry.kind == maxmb::item_kind::photo) {
      item.act = [this, file = entry.file] {
        viewer = {{file, {}}};
        viewer_index = 0;
        viewer_open = true;
      };
    } else if (entry.kind == maxmb::item_kind::music) {
      item.act = [this, file = entry.file] {
        playing = playing == file ? std::string{} : file;
        playing.empty() ? platform.music_stop() : platform.music_play(playing, false);
      };
    } else if (ext == ".nro") {
      item.act = [this, file = entry.file] { launch_homebrew(file); };
    } else {
      item.act = [this] {
        show_notice(S("Этот тип файла SwitchXMB не открывает",
                      "SwitchXMB cannot open this type of file"));
      };
    }
    return item;
  }

  // Custom sections: /switch/SwitchXMB/content/<Section>/ with item.json
  // folders, the MaXMB layout. Groups become folders.
  std::vector<Item> section_items(const Section& section) {
    std::vector<Item> out;
    std::vector<std::string> groups;
    for (const maxmb::content_item& entry : section.items) {
      if (entry.group.empty()) continue;
      if (std::find(groups.begin(), groups.end(), entry.group) == groups.end()) {
        groups.push_back(entry.group);
      }
    }
    for (const std::string& group : groups) {
      Item item;
      item.key = "group:" + group;
      item.title = group;
      item.icon = sys("icon_files_folder");
      std::vector<maxmb::content_item> entries;
      for (const maxmb::content_item& entry : section.items) {
        if (entry.group == group) entries.push_back(entry);
      }
      item.sub = S("Элементов: ", "Items: ") + std::to_string(entries.size());
      item.open = [this, entries, group] {
        Level level;
        level.id = "group:" + group;
        for (const maxmb::content_item& entry : entries) level.items.push_back(content_row(entry));
        return level;
      };
      out.push_back(std::move(item));
    }
    for (const maxmb::content_item& entry : section.items) {
      if (entry.group.empty()) out.push_back(content_row(entry));
    }
    return out;
  }

  // =============================================================== input
  bool interactive() const { return !booting && ui_t > 0.5f && !pending_launch && !launched; }

  void press(Button button, int repeat) {
    if (booting) {
      if (repeat == 0 && (button == Button::a || button == Button::b || button == Button::plus)) {
        booting = false;
      }
      return;
    }
    if (!interactive()) return;
    if (cinema) {
      if (repeat == 0 && (button == Button::a || button == Button::b || button == Button::y)) close_cinema();
      return;
    }
    if (viewer_open) return press_viewer(button);
    if (dialog_open) return press_dialog(button);
    if (!panels.empty()) return press_panel(button, repeat);
    press_menu(button, repeat);
  }

  // ---- the film over the whole screen
  bool film_ready() const {
    return video_ready && video_t > 0.3f && !video_path.empty() && video.path() == video_path;
  }
  void open_cinema(std::uint64_t id) {
    if (id != focus_id) return;
    if (video_path.empty()) video_path = find_video(id);
    if (video_path.empty()) return;
    if (!film_ready() || settings.game_video == 2) film_box = rect{480.0f, 270.0f, 960.0f, 540.0f};
    cinema = true;
    platform.play(Sound::ok);
  }
  void close_cinema() {
    cinema = false;
    platform.play(Sound::cancel);
    if (settings.game_video == 0) video_path.clear();
  }

  void press_viewer(Button button) {
    const int last = static_cast<int>(viewer.size()) - 1;
    const int before = viewer_index;
    if (button == Button::left || button == Button::l) --viewer_index;
    if (button == Button::right || button == Button::r) ++viewer_index;
    viewer_index = std::clamp(viewer_index, 0, last);
    if (viewer_index != before) platform.play(Sound::cursor);
    if (button == Button::b || button == Button::a) {
      viewer_open = false;
      platform.play(Sound::cancel);
    }
  }

  void press_dialog(Button button) {
    const int count = static_cast<int>(dialog->buttons.size());
    if (button == Button::left || button == Button::right) {
      const int next = std::clamp(dialog->selected + (button == Button::right ? 1 : -1), 0,
                                  std::max(0, count - 1));
      if (next != dialog->selected) platform.play(Sound::cursor);
      dialog->selected = next;
      return;
    }
    if (button == Button::b || (button == Button::a && count == 0)) {
      dialog_open = false;
      platform.play(Sound::cancel);
      return;
    }
    if (button == Button::a) {
      const std::function<void()> act =
          dialog->buttons[static_cast<std::size_t>(dialog->selected)].second;
      dialog_open = false;
      platform.play(act ? Sound::ok : Sound::cancel);
      if (act) act();
    }
  }

  void press_panel(Button button, int repeat) {
    Panel& panel = panels.back();
    const int last = static_cast<int>(panel.options.size()) - 1;
    switch (button) {
      case Button::up:
      case Button::down: {
        int next = panel.selected + (button == Button::down ? 1 : -1);
        if (repeat == 0) {  // the console wraps on a fresh press only
          if (next < 0) next = last;
          if (next > last) next = 0;
        }
        next = std::clamp(next, 0, last);
        if (next == panel.selected) return;
        panel.selected = next;
        panel_glow = 0.0f;
        platform.play(Sound::cursor);
        const std::function<void()> preview =
            panel.options[static_cast<std::size_t>(next)].preview;
        if (preview) preview();
        return;
      }
      case Button::a:
      case Button::right: {
        const Option option = panel.options[static_cast<std::size_t>(panel.selected)];
        if (option.more) {
          Panel nested;
          nested.title = option.label;
          nested.options = option.more();
          for (std::size_t i = 0; i < nested.options.size(); ++i) {
            if (nested.options[i].checked) nested.selected = static_cast<int>(i);
          }
          open_panel(std::move(nested));
          return;
        }
        if (button == Button::right) return;
        platform.play(Sound::ok);
        close_panels();
        if (option.act) option.act();
        return;
      }
      case Button::b:
      case Button::left:
        platform.play(Sound::cancel);
        back_panel();
        return;
      case Button::x:
      case Button::plus: {
        platform.play(Sound::cancel);
        const std::function<void()> cancel = panel.cancel;
        close_panels();
        if (cancel) cancel();
        return;
      }
      default:
        return;
    }
  }

  void select(int index) {
    Level& level = active();
    if (level.items.empty()) return;
    index = std::clamp(index, 0, static_cast<int>(level.items.size()) - 1);
    if (index == level.selected) return;
    level.selected = index;
    moved();
    platform.play(Sound::cursor);
  }

  void go_category(int index) {
    if (!stack.empty() || columns.empty()) return;
    index = std::clamp(index, 0, static_cast<int>(columns.size()) - 1);
    if (index == category) return;
    category = index;
    moved();
    platform.play(Sound::category);
  }

  void go_back() {
    if (stack.empty()) return;
    leaving = std::move(stack.back());
    stack.pop_back();
    moved();
    platform.play(Sound::cancel);
    if (picker && leaving->id.starts_with("art-")) return_to_artwork();
  }

  // The picker was opened from a menu, so leaving it lands in that menu.
  void return_to_artwork() {
    const Item* item = focused();
    if (item == nullptr || item->title_id != picker->id || !item->options) return;
    Panel game;
    game.title = item->title;
    game.options = item->options();
    for (std::size_t n = 0; n < game.options.size(); ++n) {
      const Option& option = game.options[n];
      if (!option.more || option.label != S("Оформление", "Artwork")) continue;
      game.selected = static_cast<int>(n);
      Panel look;
      look.title = option.label;
      look.options = option.more();
      look.selected = static_cast<int>(picker->kind);
      closing_panel.reset();
      panel_slide = 0.0f;
      panel_scroll = 0.0f;
      panels.clear();
      panels.push_back(std::move(game));
      panels.push_back(std::move(look));
      return;
    }
  }

  void activate() {
    Item* item = focused();
    if (item == nullptr) return;
    if (item->open) {
      Level next = item->open();
      if (next.items.empty() && next.empty.empty()) return;
      platform.play(Sound::ok);
      open_level(std::move(next));
      return;
    }
    const std::function<void()> act = item->act;
    if (!act) return;
    if (item->title_id == 0 || !stack.empty()) platform.play(Sound::ok);
    act();
  }

  void open_options() {
    const Item* item = focused();
    if (item == nullptr || !item->options) return;
    Panel panel;
    panel.title = item->title;
    panel.options = item->options();
    open_panel(std::move(panel));
  }

  void press_menu(Button button, int repeat) {
    if (columns.empty()) return;
    Level& level = active();
    const bool grid = level.mode == Mode::grid;
    const bool cover = level.mode == Mode::cover;
    const int count = static_cast<int>(level.items.size());
    // A held direction speeds up in long lists.
    const int step = repeat > 40 && count > 60 ? 4 : repeat > 20 && count > 30 ? 2 : 1;
    switch (button) {
      case Button::up:
        if (cover) return;
        if (grid && level.selected < kGridColumns) return;
        return select(level.selected - (grid ? kGridColumns : step));
      case Button::down:
        if (cover) return;
        if (grid) {
          const int row = level.selected / kGridColumns;
          if (row >= (count - 1) / kGridColumns) return;
          return select(level.selected + kGridColumns);
        }
        return select(level.selected + step);
      case Button::left:
        if (cover) return select(level.selected - step);
        if (grid && level.selected % kGridColumns != 0) return select(level.selected - 1);
        if (!stack.empty()) {
          if (repeat == 0) go_back();
          return;
        }
        return go_category(category - 1);
      case Button::right:
        if (cover) return select(level.selected + step);
        if (grid) {
          if (level.selected % kGridColumns != kGridColumns - 1) select(level.selected + 1);
          return;
        }
        return go_category(category + 1);
      case Button::l:
        if (stack.empty()) return go_category(category - 1);
        return select(level.selected - (grid ? kGridColumns * 2 : 8));
      case Button::r:
        if (stack.empty()) return go_category(category + 1);
        return select(level.selected + (grid ? kGridColumns * 2 : 8));
      case Button::zl:
        return select(level.selected - 8);
      case Button::zr:
        return select(level.selected + 8);
      case Button::a:
        if (repeat == 0) activate();
        return;
      case Button::b:
        if (repeat == 0) go_back();
        return;
      case Button::x:
      case Button::plus:
        if (repeat == 0) open_options();
        return;
      case Button::y: {
        const Item* item = focused();
        if (repeat != 0 || item == nullptr || item->title_id == 0) return;
        if (film_ready()) return open_cinema(item->title_id);
        Panel panel;
        panel.title = S("Упорядочить", "Sort by");
        panel.options = sort_options();
        for (std::size_t i = 0; i < panel.options.size(); ++i) {
          if (panel.options[i].checked) panel.selected = static_cast<int>(i);
        }
        return open_panel(std::move(panel));
      }
      case Button::minus: {
        const Item* item = focused();
        if (repeat == 0 && item != nullptr && item->title_id != 0) {
          platform.play(Sound::option);
          show_title_info(item->title_id);
        }
        return;
      }
    }
  }

  // --------------------------------------------------------------- touch
  void touch(Touch phase, float nx, float ny) {
    const float x = nx * 1920.0f;
    const float y = ny * 1080.0f;
    if (phase == Touch::down) {
      touching = true;
      touch_moved = false;
      touch_x = touch_start_x = x;
      touch_y = touch_start_y = y;
      touch_time = time;
      return;
    }
    if (!touching) return;
    if (phase == Touch::move) {
      if (std::abs(x - touch_start_x) > 40.0f || std::abs(y - touch_start_y) > 40.0f) {
        touch_moved = true;
      }
      const float row = panels.empty() ? 90.0f : kPanelRow;
      while (touch_y - y > row) {
        touch_y -= row;
        press(Button::down, 1);
      }
      while (y - touch_y > row) {
        touch_y += row;
        press(Button::up, 1);
      }
      const float column = stack.empty() ? 200.0f : 240.0f;
      while (touch_x - x > column) {
        touch_x -= column;
        press(Button::right, 1);
      }
      while (x - touch_x > column) {
        touch_x += column;
        press(Button::left, stack.empty() || active().mode != Mode::list ? 1 : 0);
      }
      return;
    }
    touching = false;
    if (touch_moved) return;
    tap(x, y, time - touch_time > 0.55);
  }

  void tap(float x, float y, bool held) {
    if (booting || viewer_open || cinema) return press(Button::a, 0);
    if (!interactive()) return;
    if (dialog_open) {
      const int count = static_cast<int>(dialog->buttons.size());
      if (y > 900.0f && count > 0) {
        const float left = 960.0f - static_cast<float>(count) * 170.0f;
        const int hit = static_cast<int>((x - left) / 340.0f);
        if (x >= left && hit < count) {
          dialog->selected = hit;
          return press(Button::a, 0);
        }
      }
      if (count == 0) press(Button::b, 0);
      return;
    }
    if (!panels.empty()) {
      if (x < kPanelX - 20.0f) return press(Button::b, 0);
      Panel& panel = panels.back();
      const int hit = static_cast<int>(
          std::floor((y - panel_top(panel) + kPanelRow * 0.5f) / kPanelRow + panel_scroll));
      if (hit < 0 || hit >= static_cast<int>(panel.options.size())) return;
      panel.selected = hit;
      return press(Button::a, 0);
    }
    if (stack.empty() && y > 215.0f && y < 365.0f) {
      const int hit = category + static_cast<int>(std::lround((x - kSpineX) / 203.0f));
      if (hit >= 0 && hit < static_cast<int>(columns.size())) go_category(hit);
      return;
    }
    if (!stack.empty() && x < 440.0f && active().mode != Mode::cover) {
      return go_back();
    }
    if (settings.game_video != 2 && film_ready() && x > film_box.x && x < film_box.x + film_box.width &&
        y > film_box.y && y < film_box.y + film_box.height && active().mode == Mode::list) {
      return open_cinema(focus_id);
    }
    Level& level = active();
    int best = -1;
    float distance = 1e9f;
    for (int i = 0; i < static_cast<int>(level.items.size()); ++i) {
      float cx = x;
      float cy = y;
      float reach_x = 1e9f;
      float reach_y = 60.0f;
      if (level.mode == Mode::grid) {
        grid_cell(level, i, cx, cy);
        reach_x = 125.0f;
        reach_y = 120.0f;
      } else if (level.mode == Mode::cover) {
        const float d = static_cast<float>(i) - level.position;
        cx = 960.0f + (std::abs(d) < 0.5f ? 0.0f : (d > 0 ? 270.0f : -270.0f) + d * 110.0f);
        cy = 480.0f;
        reach_x = std::abs(d) < 0.5f ? 210.0f : 60.0f;
        reach_y = 240.0f;
      } else {
        cy = row_y(static_cast<float>(i) - level.position, stack.empty(), pitch(level));
      }
      const float dx = std::abs(cx - x);
      const float dy = std::abs(cy - y);
      if (dx > reach_x || dy > reach_y) continue;
      const float d = level.mode == Mode::cover ? dx : dx + dy;
      if (d < distance) {
        distance = d;
        best = i;
      }
    }
    if (best < 0) return;
    if (best != level.selected) return select(best);
    held ? press(Button::x, 0) : press(Button::a, 0);
  }

  // ============================================================== update
  void update(double dt64) {
    const float dt = static_cast<float>(std::clamp(dt64, 0.0, 0.1));
    time += dt;
    collect();
    textures.pump(dt);

    status_timer -= dt;
    if (status_timer <= 0.0f) {
      status_timer = 1.0f;
      clock = platform.local_time();
      device = platform.status();
    }
    update_theme(dt);
    wave_clock += static_cast<double>(dt) * settings.wave_speed / 100.0;

    if (booting) {
      boot += dt;
      if (boot >= (settings.startup == 2 ? 10.0f : 3.4f)) booting = false;
    } else {
      approach(ui_t, 1.0f, dt, 5.0f);
    }

    approach(category_position, static_cast<float>(category), dt, 14.0f);
    approach(depth, static_cast<float>(stack.size()), dt, 13.0f);
    if (leaving && std::abs(depth - static_cast<float>(stack.size())) < 0.02f) leaving.reset();
    for (Column& column : columns) {
      approach(column.level.position, static_cast<float>(column.level.selected), dt, 15.0f);
    }
    for (Level& level : stack) {
      approach(level.position, static_cast<float>(level.selected), dt, 15.0f);
      approach(level.row, static_cast<float>(level.selected / kGridColumns), dt, 13.0f);
    }
    const bool panel_open = !panels.empty();
    approach(panel_t, panel_open ? 1.0f : 0.0f, dt, 15.0f);
    if (!panel_open && panel_t < 0.01f) closing_panel.reset();
    approach(panel_slide, 0.0f, dt, 14.0f);
    approach(panel_glow, 1.0f, dt, 14.0f);
    if (panel_open) {
      const Panel& panel = panels.back();
      float target = panel_scroll;
      const int sel = panel.selected;
      const int rows = static_cast<int>(panel.options.size());
      target = std::clamp(target, static_cast<float>(sel - kPanelRows + 1),
                          static_cast<float>(sel));
      target = std::clamp(target, 0.0f, static_cast<float>(std::max(0, rows - kPanelRows)));
      approach(panel_scroll, target, dt, 16.0f);
    }
    approach(dialog_t, dialog_open ? 1.0f : 0.0f, dt, 13.0f);
    if (!dialog_open && dialog_t < 0.01f) dialog.reset();
    approach(viewer_t, viewer_open ? 1.0f : 0.0f, dt, 12.0f);
    if (!viewer_open && viewer_t < 0.01f) viewer.clear();
    // While the look of the background is being chosen it stays sharp.
    const bool choosing = !stack.empty() && (stack.front().id == "theme" ||
                                             stack.back().id == "art-background");
    // A frosted menu shows the blur itself; the rest of the picture stays sharp.
    const bool blurred = dialog_open || (!choosing && !stack.empty());
    approach(blur_t, blurred ? 1.0f : 0.0f, dt, 8.0f);
    const bool cover = !stack.empty() && stack.back().mode == Mode::cover;
    approach(cover_t, cover ? 1.0f : 0.0f, dt, 11.0f);
    notice_time = std::max(0.0f, notice_time - dt);

    if (pending_launch) {
      approach(launch_t, 1.0f, dt, 9.0f);
      if (launch_t > 0.985f) {
        stop_video();
        const std::function<void()> act = std::move(pending_launch);
        pending_launch = nullptr;
        act();
      }
    } else if (launched) {
      launched_time += dt;
      if (launched_time > 5.0f) exit = true;
    } else if (!exit) {
      approach(launch_t, 0.0f, dt, 8.0f);
    }

    if (!unpack_checked && !booting && !loading()) {
      unpack_checked = true;
      scan_themes();
    }
    update_unpacking();
    update_artwork();
    update_focus(dt);
    const Item* item = focused();
    const bool spot = settings.focus_blur != 0 && interactive() && item != nullptr && item->title_id != 0 &&
                      active().mode == Mode::list && panels.empty() && !dialog_open && focus_time > 0.5f;
    approach(spot_t, spot ? 1.0f : 0.0f, dt, spot ? 4.5f : 12.0f);
    if (cinema && (video.failed() || !interactive())) {
      if (video.failed()) show_notice(S("Видео не открылось", "Cannot play the video"));
      close_cinema();
    }
    approach(cinema_t, cinema ? 1.0f : 0.0f, dt, 9.0f);
    update_cover(dt);
  }

  void update_theme(float dt) {
    static constexpr std::array<float, 6> kHours{-1.0f, 13.0f, 6.375f, 18.5f, 19.5f, 22.0f};
    const float fixed = kHours[static_cast<std::size_t>(settings.day_night)];
    const float hour = fixed >= 0.0f ? fixed
                                     : static_cast<float>(clock.tm_hour) +
                                           static_cast<float>(clock.tm_min) / 60.0f;
    const float night = night_amount(hour);
    const bool own = settings.color == kColorOfTheme && theme.has_colors;
    const Swatch& chosen = swatch(settings.color >= 0 && !own ? settings.color : clock.tm_mon);
    day_top = own ? theme.top : chosen.top;
    day_bottom = own ? theme.bottom : chosen.bottom;
    const Rgb light = own && theme.has_wave ? theme.wave : wave_light(day_bottom);
    for (std::size_t i = 0; i < 3; ++i) {
      const float to_top = day_top[i] * mix(1.0f, 0.50f, night);
      const float to_bottom = day_bottom[i] * mix(1.0f, 0.62f, night);
      if (!theme_ready) {
        top[i] = to_top;
        bottom[i] = to_bottom;
        wave[i] = light[i];
      }
      approach(top[i], to_top, dt, 4.0f);
      approach(bottom[i], to_bottom, dt, 4.0f);
      approach(wave[i], light[i], dt, 4.0f);
    }
    theme_ready = true;
  }

  // Game artwork and music follow the cursor, but only after it rests.
  void update_focus(float dt) {
    focus_time += dt;
    const Item* item = focused();
    const bool calm = interactive() && panels.empty();
    const std::uint64_t id = item != nullptr ? item->title_id : 0;
    if (id != focus_id) {
      focus_id = id;
      focus_done = false;
      art_path.clear();
      video_path.clear();
    }
    if (picker && picker->kind == ArtKind::background && item != nullptr && focus_time > 0.35f) {
      art_path = item->icon.art ? item->icon.path : std::string{};
    }
    if (interactive() && id != 0 && focus_time > 0.55f && !focus_done) {
      focus_done = true;
      if (settings.game_art != 0) {
        art_path = find_background(id);
        if (art_path.empty()) art_path = cached_art(id);
        const bool can_ask = settings.auto_art == 2 ||
                             (settings.auto_art == 1 && !settings.steamgriddb_key.empty());
        if (art_path.empty() && can_ask) {
          platform.art_request(id, item->title, art_stem(id), settings.auto_art == 2);
        }
      }
      if (settings.game_video != 0) video_path = find_video(id);
      if (playing.empty() && !film_speaks() && settings.game_music != 0) {
        const std::string music =
            find_media(id, {"music.ogg", "music.mp3", "music.flac", "music.wav"});
        music.empty() ? platform.music_stop() : platform.music_play(music, true);
      }
    }
    if (calm && id == 0 && focus_time > 0.55f && !focus_done) {
      focus_done = true;
      if (playing.empty()) platform.music_stop();
    }
    const std::uint64_t arrived = platform.art_poll();
    if (arrived != 0 && arrived == focus_id && settings.game_art != 0) art_path = cached_art(arrived);

    update_video(dt, calm);

    // Cross-fade through the wave: the old picture leaves before the new one.
    const bool ready = !art_path.empty() && textures.get(art_path, 1920) != nullptr;
    if (art_shown == art_path) {
      approach(art_t, ready ? 1.0f : 0.0f, dt, 5.0f);
    } else {
      approach(art_t, 0.0f, dt, 9.0f);
      if (art_t < 0.02f) {
        art_t = 0.0f;
        art_shown = art_path;
      }
    }

    if (!playing.empty() && !platform.music_playing()) next_track();
  }

  bool film_speaks() const {
    return settings.video_sound != 0 && !video_path.empty() && playing.empty();
  }

  // False while the film of the previous game still fades out.
  bool film_fits() const { return !video_path.empty() && video.path() == video_path; }
  // The film of the focused game: on the right of a list, in its tile in a grid.
  float film_of(const Item& item, bool list) {
    const bool shown = settings.game_video == 1 && list == (active().mode == Mode::list) &&
                       item.title_id != 0 && item.title_id == focus_id;
    return shown && video_frame.width > 0 ? smooth(video_t) : 0.0f;
  }
  void draw_film(float cx, float cy, float w, float h, float radius, float alpha) {
    if (alpha <= 0.004f) return;
    if (!cinema && cinema_t < 0.01f) film_box = rect{cx - w * 0.5f, cy - h * 0.5f, w, h};
    gfx->draw_video(box(cx - w * 0.5f, cy - h * 0.5f, w, h), color{1.0f, 1.0f, 1.0f, alpha}, radius * s);
  }

  // The film starts after the still picture has settled.
  void update_video(float dt, bool calm) {
    const bool wanted = !video_path.empty() && calm && (cinema || focus_time > 1.2f);
    if (wanted && video.path().empty()) {
      video_ready = false;
      video.play(video_path, [this] { platform.prepare_worker(); });
    }
    const bool same = video.path() == video_path;
    approach(video_t, video_ready && same ? 1.0f : 0.0f, dt, same ? 3.5f : 9.0f);
    const bool speaks = same && film_speaks() && interactive();
    if (speaks && video.has_sound() && platform.music_playing()) platform.music_stop();
    static constexpr std::array<float, 4> kLoud{0.0f, 0.30f, 0.60f, 1.0f};
    video.set_volume(speaks ? kLoud[static_cast<std::size_t>(settings.video_sound)] * video_t : 0.0f);
    if (!same && video_t < 0.02f && !video.path().empty()) {
      video.stop();
      video_ready = false;
      video_t = 0.0f;
    }
  }

  void update_cover(float dt) {
    const Item* item = focused();
    const bool wanted = settings.big_cover != 0 && item != nullptr && item->title_id != 0 &&
                        active().mode == Mode::list && panels.empty();
    const std::string path = wanted ? item->icon.path : std::string{};
    if (path != big_path) {
      approach(big_t, 0.0f, dt, 16.0f);
      if (big_t < 0.03f) big_path = path;
      return;
    }
    const bool ready = !path.empty() && focus_time > 0.22f && textures.get(path, 512) != nullptr;
    approach(big_t, ready ? 1.0f : 0.0f, dt, 8.0f);
  }

  void next_track() {
    const auto found = std::find_if(tracks.begin(), tracks.end(),
                                    [&](const Track& t) { return t.path == playing; });
    if (found == tracks.end() || found + 1 == tracks.end()) {
      playing.clear();
    } else {
      playing = (found + 1)->path;
      platform.music_play(playing, false);
    }
    refresh();
  }

  // ================================================================ text
  int style_id(Style style) const {
    return style_ids[static_cast<std::size_t>(style_set)][static_cast<std::size_t>(style)];
  }

  // Glyphs are rasterized at the exact pixel size of the current screen, so
  // handheld text is as sharp as docked text.
  void select_styles() {
    for (int set = 0; set < 2; ++set) {
      if (style_heights[static_cast<std::size_t>(set)] == height) {
        style_set = set;
        return;
      }
    }
    const int set = style_heights[0] == 0 ? 0 : 1;
    if (style_heights[static_cast<std::size_t>(set)] != 0) return;  // a third size reuses set 1
    for (int i = 0; i < kStyleCount; ++i) {
      style_ids[static_cast<std::size_t>(set)][static_cast<std::size_t>(i)] =
          gfx->add_text_style(
              static_cast<int>(std::lround(
                  static_cast<float>(kStyleSize[static_cast<std::size_t>(i)]) * s)),
              true);
    }
    style_heights[static_cast<std::size_t>(set)] = height;
    style_set = set;
  }

  int text_id(Style style, const std::string& text) {
    if (text.empty()) return -1;
    std::string key(1, static_cast<char>('0' + style_set * kStyleCount + style));
    key += text;
    const auto found = text_ids.find(key);
    if (found != text_ids.end()) return found->second;
    const int id = gfx->prepare_text(style_id(style), text);
    text_ids.emplace(std::move(key), id);
    return id;
  }

  // Width in 1080p units.
  float text_width(Style style, const std::string& text) {
    const int id = text_id(style, text);
    return id < 0 ? 0.0f : gfx->text_width(id) / s;
  }

  static std::size_t utf8_floor(const std::string& text, std::size_t at) {
    while (at > 0 && at < text.size() && (static_cast<unsigned char>(text[at]) & 0xC0u) == 0x80u) --at;
    return at;
  }

  // Cuts a label with an ellipsis so it never runs into its neighbour.
  const std::string& fit(Style style, const std::string& text, float max_width) {
    const float full = text_width(style, text);
    if (full <= max_width || text.empty()) return text;
    std::string key(1, static_cast<char>('0' + style_set * kStyleCount + style));
    key += std::to_string(static_cast<int>(max_width)) + "|" + text;
    const auto found = fitted.find(key);
    if (found != fitted.end()) return found->second;
    std::size_t length = utf8_floor(
        text, static_cast<std::size_t>(static_cast<float>(text.size()) * max_width / full));
    std::string cut;
    while (length > 0) {
      cut = text.substr(0, length);
      while (!cut.empty() && cut.back() == ' ') cut.pop_back();
      cut += "…";
      if (text_width(style, cut) <= max_width) break;
      length = utf8_floor(text, length - std::min<std::size_t>(length, 2));
    }
    return fitted.emplace(std::move(key), std::move(cut)).first->second;
  }

  const std::vector<std::string>& wrap(Style style, const std::string& text, float max_width) {
    std::string key(1, static_cast<char>('0' + style_set * kStyleCount + style));
    key += std::to_string(static_cast<int>(max_width)) + "|" + text;
    const auto found = wrapped.find(key);
    if (found != wrapped.end()) return found->second;
    std::vector<std::string> lines;
    const float space = text_width(style, "а а") - text_width(style, "аа");
    std::string line;
    float line_width = 0.0f;
    std::string word;
    const auto flush_word = [&] {
      if (word.empty()) return;
      const float w = text_width(style, word);
      if (!line.empty() && line_width + space + w > max_width) {
        lines.push_back(std::move(line));
        line.clear();
        line_width = 0.0f;
      }
      if (!line.empty()) {
        line += ' ';
        line_width += space;
      }
      line += word;
      line_width += w;
      word.clear();
    };
    for (const char c : text) {
      if (c == ' ' || c == '\n') {
        flush_word();
        if (c == '\n') {
          lines.push_back(std::move(line));
          line.clear();
          line_width = 0.0f;
        }
      } else {
        word += c;
      }
    }
    flush_word();
    if (!line.empty()) lines.push_back(std::move(line));
    return wrapped.emplace(std::move(key), std::move(lines)).first->second;
  }

  enum class Align { left, center, right };

  color ink(float alpha) const { return {theme.ink[0], theme.ink[1], theme.ink[2], alpha}; }

  void draw_text(Style style, const std::string& text, float x, float baseline, float alpha,
                 Align align = Align::left, float glow = 0.0f) {
    if (alpha <= 0.004f || text.empty()) return;
    const int id = text_id(style, text);
    if (id < 0) return;
    float px = x * s;
    const float w = gfx->text_width(id);
    if (align == Align::center) px -= w * 0.5f;
    if (align == Align::right) px -= w;
    gfx->draw_text(id, std::round(px), std::round(baseline * s),
                   ink(std::min(1.0f, alpha)), 1.0f, 1.6f * s,
                   glow * 1.5f * s);
  }

  // A focused label that does not fit scrolls slowly instead of being cut.
  void draw_label(Style style, const std::string& text, float x, float baseline,
                  float max_width, float alpha, float focus) {
    if (focus < 0.98f || text_width(style, text) <= max_width) {
      draw_text(style, fit(style, text, max_width), x, baseline, alpha, Align::left, focus);
      return;
    }
    const float overflow = text_width(style, text) - max_width + 20.0f;
    const float travel = overflow / 70.0f;
    const float cycle = std::fmod(std::max(0.0f, focus_time - 1.2f), travel * 2.0f + 3.0f);
    const float offset = cycle < travel             ? cycle * 70.0f
                         : cycle < travel + 1.5f    ? overflow
                         : cycle < travel * 2 + 1.5f ? overflow - (cycle - travel - 1.5f) * 70.0f
                                                    : 0.0f;
    gfx->push_clip(rect{(x - 12.0f) * s, 0.0f, (max_width + 12.0f) * s,
                        static_cast<float>(height)});
    draw_text(style, text, x - offset, baseline, alpha, Align::left, focus);
    gfx->pop_clip();
  }

  // =============================================================== shapes
  rect box(float x, float y, float w, float h) const { return {x * s, y * s, w * s, h * s}; }

  void fill(float x, float y, float w, float h, color tint) {
    if (tint.a > 0.002f && w > 0.0f && h > 0.0f) gfx->draw_rect(box(x, y, w, h), tint);
  }

  static vertex corner(float x, float y, color c) {
    return vertex{x, y, 0.0f, 0.0f, c.r, c.g, c.b, c.a};
  }

  void horizontal_gradient(float x0, float x1, float y0, float y1, color left, color right) {
    const std::array<vertex, 6> quad{
        corner(x0 * s, y0 * s, left),  corner(x0 * s, y1 * s, left),
        corner(x1 * s, y0 * s, right), corner(x1 * s, y0 * s, right),
        corner(x0 * s, y1 * s, left),  corner(x1 * s, y1 * s, right)};
    gfx->draw_mesh(quad);
  }

  // A theme may replace any bundled icon with a file of the same name.
  const std::string& themed(const std::string& path) {
    constexpr std::string_view kBundled = "romfs:/icons/";
    if (icon_root.empty() || !path.starts_with(kBundled)) return path;
    const auto found = themed_icons.find(path);
    if (found != themed_icons.end()) return found->second;
    std::string own = icon_root + path.substr(kBundled.size());
    if (!file_exists(own)) own = path;
    return themed_icons.emplace(path, std::move(own)).first->second;
  }

  void draw_glyph(const std::string& path, float cx, float cy, float size, float alpha) {
    if (alpha <= 0.004f) return;
    const std::string& file = themed(path);
    const TextureStore::Entry* entry = textures.get(file, 512);
    if (entry == nullptr) return;
    if (icon_colors && file != path) {
      const float w = icon_ps3 ? size * 1.12f : size;  // PS3 icons have a wide empty rim
      gfx->draw_image(entry->texture, box(cx - w * 0.5f, cy - w * 0.5f, w, w),
                      color{1.0f, 1.0f, 1.0f, alpha * entry->fade});
      return;
    }
    draw_shaded(entry->texture, cx, cy, size, alpha * entry->fade);
  }

  // PS3 glyphs are not flat: white at the top, the colour of the background at
  // the bottom, with a soft shadow that keeps them readable over the wave.
  void draw_shaded(const texture& image, float cx, float cy, float size, float alpha) {
    const float longest = static_cast<float>(std::max(image.width(), image.height()));
    const float w = size * static_cast<float>(image.width()) / longest;
    const float h = size * static_cast<float>(image.height()) / longest;
    const float x0 = (cx - w * 0.5f) * s;
    const float y0 = (cy - h * 0.5f) * s;
    const float x1 = x0 + w * s;
    const float y1 = y0 + h * s;
    const float drop = std::clamp(size * 0.022f, 1.2f, 3.0f) * s;
    const auto low = [&](std::size_t i) { return mix(theme.ink[i], std::min(1.0f, bottom[i]), 0.26f); };
    std::array<vertex, 18> mesh{};
    std::size_t at = 0;
    const auto quad = [&](float dx, float dy, float r, float g, float b, float a, bool shade) {
      const auto put = [&](float x, float y, float u, float v) {
        const bool end = shade && v > 0.5f;
        mesh[at++] = vertex{x + dx, y + dy, u, v, end ? low(0) : r, end ? low(1) : g,
                            end ? low(2) : b, a};
      };
      put(x0, y0, 0.0f, 0.0f); put(x0, y1, 0.0f, 1.0f); put(x1, y0, 1.0f, 0.0f);
      put(x1, y0, 1.0f, 0.0f); put(x0, y1, 0.0f, 1.0f); put(x1, y1, 1.0f, 1.0f);
    };
    quad(drop, drop, 0.0f, 0.0f, 0.0f, alpha * 0.22f, false);
    quad(0.0f, drop * 1.6f, 0.0f, 0.0f, 0.0f, alpha * 0.14f, false);
    quad(0.0f, 0.0f, theme.ink[0], theme.ink[1], theme.ink[2], alpha, true);
    xmb::render::triangle_draw draw;
    draw.vertices = mesh;
    draw.image = &image;
    draw.depth = false;
    gfx->draw_textured_triangles({&draw, 1});
  }

  // `light` darkens pictures: covers never become see-through.
  void draw_icon(const Icon& icon, float cx, float cy, float size, float alpha, float light = 1.0f) {
    if (alpha <= 0.004f) return;
    if (icon.art) {
      const float w = icon.aspect > 1.0f ? size * 1.25f : size;
      const float h = w / icon.aspect;
      const auto samples = [&] {
        for (std::size_t n = 0; n < icon.samples.size(); ++n) {
          const TextureStore::Entry* one = textures.get(icon.samples[n], 512);
          if (one == nullptr) continue;
          const float each = h * 0.54f;
          const float at = cx + (static_cast<float>(n) - 1.0f) * h * 0.57f;
          if (icon.white) {
            draw_shaded(one->texture, at, cy, each, alpha * one->fade);
          } else {
            gfx->draw_image(one->texture, box(at - each * 0.5f, cy - each * 0.5f, each, each),
                            color{1.0f, 1.0f, 1.0f, alpha * one->fade});
          }
        }
      };
      const bool tiled = icon.path.empty() || (!icon.samples.empty() && textures.get(icon.path, 512) == nullptr);
      if (icon.colors && tiled) {
        const float x0 = (cx - w * 0.5f) * s, x1 = (cx + w * 0.5f) * s;
        const float y0 = (cy - h * 0.5f) * s, y1 = (cy + h * 0.5f) * s;
        const auto tone = [&](std::size_t n) {
          const Rgb& c = (*icon.colors)[n];
          return color{c[0] * light, c[1] * light, c[2] * light, alpha};
        };
        const std::array<vertex, 6> quad{corner(x0, y0, tone(0)), corner(x0, y1, tone(1)),
                                         corner(x1, y0, tone(0)), corner(x1, y0, tone(0)),
                                         corner(x0, y1, tone(1)), corner(x1, y1, tone(1))};
        gfx->draw_mesh(quad);
        samples();
        return;
      }
      const TextureStore::Entry* entry = textures.get(icon.path, 512);
      const float shown = entry != nullptr ? entry->fade : 0.0f;
      if (shown < 1.0f) {
        xmb::render::rounded_rect_style style;
        style.corner_radius = 7.0f * s;
        gfx->draw_rounded_rect(box(cx - w * 0.5f, cy - h * 0.5f, w, h),
                               color{1.0f, 1.0f, 1.0f, 0.15f * alpha * (1.0f - shown)}, style);
        if (icon.path.empty() || textures.failed(icon.path)) {
          draw_glyph(icon_path("categories/icon_category_game"), cx, cy, h * 0.6f, alpha * 0.6f);
        }
      }
      if (entry != nullptr) {
        gfx->draw_rounded_image(entry->texture, box(cx - w * 0.5f, cy - h * 0.5f, w, h),
                                color{light, light, light, alpha * shown}, 7.0f * s);
      }
      samples();
      return;
    }
    // White glyphs step back by fading; coloured icons would get lost that way.
    alpha *= icon_colors ? mix(light, 1.0f, 0.65f) : light;
    if (icon.badge && icon_ps3 && icon_colors && themed(icon.path) != icon.path) {
      draw_glyph(icon.path, cx, cy, size, alpha);  // PS3 theme icons already carry the wrench
      return;
    }
    if (icon.badge) {
      draw_glyph(icon.path, cx + size * 0.10f, cy + size * 0.10f, size * 0.86f, alpha);
      draw_glyph(icon_path("ps3/menu_drivers"), cx - size * 0.29f, cy - size * 0.27f,
                 size * 0.50f, alpha);
      return;
    }
    draw_glyph(icon.path, cx, cy, size, alpha);
  }

  // A face button as the Switch prints it: a letter in a ring.
  float draw_button(const char* letter, float cx, float cy, float alpha) {
    xmb::render::rounded_rect_style style;
    style.corner_radius = 16.0f * s;
    style.border_width = 2.0f * s;
    style.border_color = color{1.0f, 1.0f, 1.0f, 0.9f * alpha};
    gfx->draw_rounded_rect(box(cx - 16.0f, cy - 16.0f, 32.0f, 32.0f),
                           color{0.0f, 0.0f, 0.0f, 0.25f * alpha}, style);
    draw_text(kSmall, letter, cx, cy + 7.5f, alpha, Align::center);
    return cx + 28.0f;
  }

  // ============================================================== scene
  bool sync_targets() {
    const float scale =
        settings.render_scale == 0 ? auto_scale : static_cast<float>(settings.render_scale) / 100.0f;
    const int w = std::max(16, static_cast<int>(std::lround(static_cast<float>(width) * scale)));
    const int h = std::max(16, static_cast<int>(std::lround(static_cast<float>(height) * scale)));
    const bool aa = settings.antialias != 0 && gfx->max_samples() >= 4;
    if (scene.valid() && scene.width() == w && scene.height() == h && scene_aa == aa) return true;
    release_targets();
    if (!gfx->create_render_target(w, h, scene)) return false;
    if (aa && !gfx->create_multisample_target(w, h, 4, scene_msaa)) {
      gfx->destroy_render_target(scene_msaa);
      log_line("[xmb] anti-aliasing target unavailable, drawing without it");
    }
    const int bw = std::max(8, width / 4);
    const int bh = std::max(8, height / 4);
    (void)gfx->create_render_target(bw, bh, blur_a);
    (void)gfx->create_render_target(bw, bh, blur_b);
    scene_aa = aa;
    scene_scale = scale;
    return true;
  }

  void release_targets() {
    gfx->destroy_render_target(scene);
    gfx->destroy_render_target(scene_msaa);
    gfx->destroy_render_target(blur_a);
    gfx->destroy_render_target(blur_b);
  }

  // The picture of the menu background, "" = none.
  std::string wallpaper() const {
    if (settings.picture == 0) return {};
    if (!settings.wallpaper.empty()) {
      return file_exists(settings.wallpaper) ? settings.wallpaper : std::string{};
    }
    for (const char* name : {"/background.png", "/background.jpg", "/background.jpeg"}) {
      const std::string path = std::string(kDataDir) + name;
      if (file_exists(path)) return path;
    }
    return {};
  }

  // ---------------------------------------------------------------- glass
  bool glass() const { return settings.panels == 0 && blur_a.valid() && blur_b.valid(); }

  // Blurs what is behind the box; `tint` is how much of the theme colour covers it.
  void pane(float x, float y, float w, float h, float alpha, float tint) {
    if (alpha <= 0.004f) return;
    const auto tone = [&](std::size_t n) { return mix(top[n], bottom[n], 0.35f) * 0.55f; };
    gfx->draw_glass(box(x, y, w, h), color{tone(0), tone(1), tone(2), alpha}, tint);
  }

  // A hairline that fades out at both ends.
  void hairline(float x0, float x1, float y, float alpha) {
    const float mid = (x0 + x1) * 0.5f;
    const color on{1.0f, 1.0f, 1.0f, alpha};
    const color off{1.0f, 1.0f, 1.0f, 0.0f};
    horizontal_gradient(x0, mid, y, y + 2.0f, off, on);
    horizontal_gradient(mid, x1, y, y + 2.0f, on, off);
  }

  void draw_scene() {
    background_params params;
    params.time_seconds = static_cast<float>(wave_clock);
    params.top = {top[0], top[1], top[2], 1.0f};
    params.bottom = {bottom[0], bottom[1], bottom[2], 1.0f};
    params.wave = {wave[0], wave[1], wave[2], 1.0f};
    params.brightness = static_cast<float>(settings.wave_brightness) / 100.0f *
                        smooth(static_cast<float>(time) / 1.2f);
    params.look = kWaveLooks[static_cast<std::size_t>(settings.waves)];
    params.sparks = settings.particles != 0 ? 1.0f : 0.0f;
    if (time >= wallpaper_check) {  // a look at the card now and then, not every frame
      wallpaper_check = time + 1.0;
      wallpaper_now = wallpaper();
    }
    const bool own = !wallpaper_now.empty() && wallpaper_now == theme.picture;
    const bool hidden = art_t * ui_t > 0.995f || cinema_t > 0.995f;
    const float blend = own && !hidden ? update_moving() : -1.0f;
    const bool msaa = scene_msaa.valid();
    render_target& target = msaa ? scene_msaa : scene;
    gfx->set_target(&target);
    gfx->begin_frame(target.width(), target.height(), true, color{0.0f, 0.0f, 0.0f, 1.0f});
    const auto fill_screen = [&](float iw, float ih) {
      const float tw = static_cast<float>(target.width());
      const float th = static_cast<float>(target.height());
      const float k = std::max(tw / iw, th / ih);
      return rect{(tw - iw * k) * 0.5f, (th - ih * k) * 0.5f, iw * k, ih * k};
    };
    const rect whole{0.0f, 0.0f, static_cast<float>(target.width()),
                     static_cast<float>(target.height())};
    // Keeps white labels readable over bright pictures.
    const auto veil = [&](float alpha, float dark = 0.36f) {
      gfx->draw_rect(whole, color{0.0f, 0.0f, 0.0f, dark * alpha});
    };
    const auto cover = [&](const std::string& path, float alpha, float dark = 0.36f) {
      if (path.empty() || alpha <= 0.004f) return;
      const TextureStore::Entry* entry = textures.get(path, 1920);
      if (entry == nullptr) return;
      gfx->draw_image(entry->texture,
                      fill_screen(static_cast<float>(entry->texture.width()),
                                  static_cast<float>(entry->texture.height())),
                      color{1.0f, 1.0f, 1.0f, alpha});
      veil(alpha, dark);
    };
    if (video.take(video_frame) && video.path() == video_path) {
      const xmb::render::video_frame planes{
          video_frame.width, video_frame.height,
          {video_frame.planes[0].data(), video_frame.planes[1].data(), video_frame.planes[2].data()}};
      video_ready = gfx->upload_video(planes);
    }
    const bool film = settings.game_video == 2 && video_t > 0.004f && video_frame.width > 0;
    if (wallpaper_now.empty() && art_shown.empty() && !film) {
      gfx->draw_background(params);
    } else {
      const wave_look look = params.look;
      const float art = art_t * ui_t;
      const float shown = std::max({textures.get(wallpaper_now, 1920) != nullptr ? 1.0f : 0.0f, art,
                                    film ? video_t * ui_t : 0.0f});
      params.look = {};
      gfx->draw_background(params);
      if (blend >= 0.0f) {
        const rect at = fill_screen(static_cast<float>(moving.width), static_cast<float>(moving.height));
        gfx->draw_image(moving_now, at, color{1.0f, 1.0f, 1.0f, 1.0f});
        if (blend > 0.004f) gfx->draw_image(moving_next, at, color{1.0f, 1.0f, 1.0f, blend});
        veil(1.0f, 0.18f);
      } else {
        cover(wallpaper_now, 1.0f, theme.ps3 && own ? 0.10f : 0.36f);
      }
      cover(art_shown, art);
      if (film) {
        gfx->draw_video(fill_screen(static_cast<float>(video_frame.width),
                                    static_cast<float>(video_frame.height)),
                        color{1.0f, 1.0f, 1.0f, video_t * ui_t});
        veil(video_t * ui_t);
      }
      params.look = look;
      params.backdrop = false;
      params.brightness *= settings.waves_over != 0 ? mix(1.0f, 0.55f, shown) : 1.0f - shown;
      gfx->draw_background(params);
    }
    gfx->end_frame();
    if (msaa) gfx->resolve_target(scene_msaa, scene);

    own_t = std::max(art_t, film ? video_t : 0.0f);
    if ((blur_t > 0.004f || spot_t > 0.004f || glass()) && blur_a.valid() && blur_b.valid()) {
      gfx->set_target(&blur_a);
      gfx->begin_frame(blur_a.width(), blur_a.height(), false);
      gfx->draw_target(scene, rect{0.0f, 0.0f, static_cast<float>(blur_a.width()),
                                   static_cast<float>(blur_a.height())});
      gfx->end_frame();
      const int radius = std::max(2, static_cast<int>(std::lround(9.0f * s)));
      gfx->draw_blur(blur_a, blur_b, 0, radius);
      gfx->draw_blur(blur_b, blur_a, 1, radius);
    }
  }

  // =============================================================== cross
  static float row_y(float d, bool root, float pitch) {
    const float above = root ? kRootAbove : kRowBelow;
    if (d >= 1.0f) return kRowY + kRowBelow + (d - 1.0f) * pitch;
    if (d >= 0.0f) return kRowY + kRowBelow * d;
    if (d >= -1.0f) return kRowY + above * d;
    return kRowY - above + (d + 1.0f) * pitch;
  }

  static float pitch(const Level& level) {
    for (const Item& item : level.items) {
      if (item.icon.art) return 98.0f;
    }
    return 82.0f;
  }

  // Rows dissolve at the screen edges instead of being cut.
  static float edge(float y) {
    return smooth((y + 20.0f) / 70.0f) * smooth((1085.0f - y) / 130.0f);
  }

  static void grid_cell(const Level& level, int index, float& x, float& y) {
    x = 700.0f + 243.0f * static_cast<float>(index % kGridColumns);
    const float row_height = level.cell_aspect > 1.2f ? 170.0f : 240.0f;
    y = 505.0f + (static_cast<float>(index / kGridColumns) - level.row) * row_height;
  }

  void draw_list(Level& level, float relative, bool root, float shift, float alpha) {
    const bool front = &level == &active();
    if (alpha <= 0.004f) return;
    const float back = clamp01(-relative);   // 1 = fully an ancestor
    const float spine = kSpineX + shift +
                        (relative < 0.0f ? (kSpineX - kAnchorX) * relative : 170.0f * relative);
    const float live = clamp01(1.0f - std::abs(relative));
    const float text_live = smooth(live * 1.6f - 0.6f);
    const float dim = 1.0f - 0.5f * panel_t;  // everything steps back for the panel
    if (level.items.empty()) {
      draw_text(kPanel, fit(kPanel, level.empty, 1200.0f), spine - 60.0f, kRowY + 10.0f,
                0.75f * alpha * live);
      return;
    }
    const float step = pitch(level);
    const bool small = !root;
    const int first = std::max(0, static_cast<int>(std::floor(level.position)) - 8);
    const int last = std::min(static_cast<int>(level.items.size()) - 1,
                              static_cast<int>(std::ceil(level.position)) + 8);
    for (int pass = 0; pass < 2; ++pass) {
      for (int i = first; i <= last; ++i) {
        if ((i == level.selected) != (pass == 1)) continue;
        Item& item = level.items[static_cast<std::size_t>(i)];
        const float d = static_cast<float>(i) - level.position;
        const float focus = smooth(1.0f - std::abs(d));
        const float y = row_y(d, root, step);
        float shown = edge(y) * alpha;
        if (front) shown *= 1.0f - 0.86f * smooth(spot_t) * (1.0f - focus);
        // Root rows pass behind the category icons on their way up.
        if (root && d < 0.0f && d > -1.0f) shown *= 1.0f - 0.9f * smooth(1.0f - std::abs(d + 0.5f) * 2.4f);
        const float ghost = mix(0.22f, 0.85f, focus);
        const float far = clamp01(relative + 2.0f);  // grandparents disappear
        const float icon_alpha = shown * far * mix(1.0f, ghost, back) * clamp01(1.0f - std::max(0.0f, relative));
        const float icon_light = mix(mix(0.66f, 1.0f, focus), 1.0f, back);
        float size = 0.0f;
        if (item.icon.art) {
          size = mix(82.0f, mix(176.0f, 216.0f, panel_t), focus);
        } else if (small && !item.icon.badge) {
          size = mix(44.0f, 72.0f, focus);
        } else {
          size = mix(84.0f, 132.0f, focus);
        }
        size *= mix(1.0f, mix(0.72f, item.icon.art ? 0.62f : 1.0f, focus), back);
        const float x = spine + 140.0f * back * (1.0f - focus);
        draw_icon(item.icon, x, y, size, icon_alpha, icon_light * mix(1.0f - 0.3f * panel_t, 1.0f, focus));

        const float label = shown * text_live * mix(0.74f, 1.0f, focus) * dim;
        if (label <= 0.004f) continue;
        const float text_x = spine + (small && !item.icon.art ? 66.0f : kTextX);
        const bool has_value = !item.value.empty();
        const bool beside_status = y > 50.0f && y < 170.0f;  // rows above the categories
        const float right = panel_t > 0.5f ? kPanelX - 30.0f
                            : has_value    ? kValueX - 30.0f
                            : beside_status ? 1316.0f
                            : item.title_id != 0 && (settings.big_cover != 0 || settings.game_video == 1)
                                ? kCoverLeft - 40.0f
                                            : 1830.0f;
        const float room = std::max(80.0f, right - text_x - (item.star ? 44.0f : 0.0f));
        const std::vector<std::string>* lines = nullptr;
        const bool described = !item.sub.empty();
        if (described && item.setting) lines = &wrap(kSub, item.sub, 1830.0f - text_x);
        const float baseline = y + 12.0f - (described ? 13.0f * focus : 0.0f);
        draw_label(kTitle, item.title, text_x, baseline, room, label,
                   i == level.selected && panel_t < 0.5f ? focus : 0.0f);
        if (item.star) {
          const float w = std::min(room, text_width(kTitle, item.title));
          draw_glyph(icon_path("xmb/star"), text_x + w + 28.0f, baseline - 11.0f, 38.0f, label);
        }
        if (has_value && panel_t < 0.99f) {
          draw_text(kSub, fit(kSub, item.value, 1830.0f - kValueX), kValueX, baseline - 1.0f,
                    label * (1.0f - panel_t));
        }
        if (described && focus > 0.05f) {
          const float sub_alpha = label * smooth(focus * 2.0f - 1.0f) * 0.92f;
          if (lines != nullptr) {
            for (std::size_t n = 0; n < lines->size() && n < 3; ++n) {
              draw_text(kSub, panel_t > 0.5f ? fit(kSub, (*lines)[n], room) : (*lines)[n], text_x,
                        baseline + 34.0f + 31.0f * static_cast<float>(n), sub_alpha);
            }
          } else {
            draw_text(kSub, fit(kSub, item.sub, room), text_x, baseline + 34.0f, sub_alpha);
          }
        }
      }
    }
    if (back > 0.02f && relative > -1.5f) {
      draw_glyph(icon_path("buttons/icon_button_default_left"), spine + 128.0f, kRowY, 30.0f,
                 0.9f * back * alpha * clamp01(relative + 2.0f) * dim);
    }
  }

  float notice_alpha() const {
    return smooth(notice_time / 0.4f) * smooth((2.6f - notice_time) / 0.25f);
  }

  void draw_grid(Level& level, float relative, float alpha) {
    const float live = clamp01(1.0f - std::abs(relative)) * alpha;
    if (live <= 0.004f) return;
    const float shift = relative > 0.0f ? 170.0f * relative : 250.0f * relative;
    const float dim = 1.0f - 0.5f * panel_t;
    const bool wide = level.cell_aspect > 1.2f;
    const int first = std::max(0, (static_cast<int>(level.row) - 3) * kGridColumns);
    const int last = std::min(static_cast<int>(level.items.size()) - 1,
                              (static_cast<int>(level.row) + 4) * kGridColumns);
    for (int pass = 0; pass < 2; ++pass) {
      for (int i = first; i <= last; ++i) {
        const bool selected = i == level.selected;
        if (selected != (pass == 1)) continue;
        float x = 0.0f;
        float y = 0.0f;
        grid_cell(level, i, x, y);
        const float shown = live * smooth((y - 170.0f) / 90.0f) * smooth((1000.0f - y) / 110.0f);
        if (shown <= 0.004f) continue;
        Item& item = level.items[static_cast<std::size_t>(i)];
        const float size = wide ? (selected ? 190.0f : 172.0f) : (selected ? 222.0f : 196.0f);
        if (selected) {
          const float w = (wide ? size * 1.25f : size) + 12.0f;
          const float h = w / level.cell_aspect + (wide ? 6.0f : 0.0f);
          const float pulse = 0.5f - 0.5f * std::cos(static_cast<float>(time) * 1.85f);
          xmb::render::rounded_rect_style style;
          style.corner_radius = 12.0f * s;
          style.border_width = 3.0f * s;
          style.border_color = color{1.0f, 1.0f, 1.0f, shown * mix(0.65f, 1.0f, pulse)};
          gfx->draw_rounded_rect(box(x + shift - w * 0.5f, y - h * 0.5f, w, h),
                                 color{1.0f, 1.0f, 1.0f, shown * 0.18f}, style);
        }
        draw_icon(item.icon, x + shift, y, size, shown, selected ? 1.0f : 0.82f * dim);
        if (selected && !wide) draw_film(x + shift, y, size, size, 7.0f, shown * film_of(item, false));
        if (item.star) {
          draw_glyph(icon_path("xmb/star"), x + shift + size * 0.5f - 20.0f, y - size * 0.5f + 20.0f,
                     40.0f, shown);
        }
      }
    }
    if (level.items.empty()) return;
    const Item& item = level.items[static_cast<std::size_t>(level.selected)];
    draw_text(kPanel, level.status, 1186.0f + shift, 222.0f, live * dim, Align::center);
    const float free = 1.0f - notice_alpha();  // messages use the same place
    draw_text(kTitle, fit(kTitle, item.title, 1160.0f), 1186.0f + shift, 1006.0f, live * dim * free,
              Align::center, 1.0f - panel_t);
    draw_text(kSub, fit(kSub, item.sub, 1160.0f), 1186.0f + shift, 1042.0f, live * dim * 0.85f * free,
              Align::center);
  }

  // Perspective covers: vertical slices keep the texture straight without
  // needing a depth buffer or a separate shader.
  void draw_cover(const texture* image, float cx, float cy, float size, float turn, float alpha) {
    constexpr int kSlices = 10;
    std::array<vertex, kSlices * 6 * 2> mesh{};
    std::size_t at = 0;
    const float angle = turn * 1.05f;
    const float half = size * 0.5f;
    const auto project = [&](float u, float v, float& x, float& y) {
      const float lx = (u - 0.5f) * size;
      const float z = lx * std::sin(angle);
      const float k = 1400.0f / (1400.0f + z + std::abs(turn) * 150.0f);
      x = (cx + lx * std::cos(angle) * k) * s;
      y = (cy + half + (v - 1.0f) * size * k + (k - 1.0f) * half * 0.9f) * s;
    };
    const auto put = [&](float u, float v, float tex_v, float a) {
      vertex out;
      project(u, v, out.x, out.y);
      out.u = u;
      out.v = tex_v;
      out.a = a;
      mesh[at++] = out;
    };
    for (int n = 0; n < kSlices; ++n) {
      const float u0 = static_cast<float>(n) / kSlices;
      const float u1 = static_cast<float>(n + 1) / kSlices;
      put(u0, 0.0f, 0.0f, alpha); put(u0, 1.0f, 1.0f, alpha); put(u1, 0.0f, 0.0f, alpha);
      put(u1, 0.0f, 0.0f, alpha); put(u0, 1.0f, 1.0f, alpha); put(u1, 1.0f, 1.0f, alpha);
      // Reflection: the lower 40 % of the cover, fading to nothing.
      const float r = alpha * 0.28f;
      put(u0, 1.01f, 1.0f, r); put(u0, 1.41f, 0.6f, 0.0f); put(u1, 1.01f, 1.0f, r);
      put(u1, 1.01f, 1.0f, r); put(u0, 1.41f, 0.6f, 0.0f); put(u1, 1.41f, 0.6f, 0.0f);
    }
    xmb::render::triangle_draw draw;
    draw.vertices = mesh;
    draw.image = image;
    draw.depth = false;
    gfx->draw_textured_triangles({&draw, 1});
  }

  void draw_coverflow(Level& level, float relative, float alpha) {
    const float live = clamp01(1.0f - std::abs(relative)) * alpha;
    if (live <= 0.004f || level.items.empty()) return;
    const float dim = 1.0f - 0.4f * panel_t;
    const int center = static_cast<int>(std::lround(level.position));
    const int last = static_cast<int>(level.items.size()) - 1;
    for (int ring = 7; ring >= 0; --ring) {
      for (const int side : {-1, 1}) {
        if (ring == 0 && side == 1) continue;
        const int i = center + side * ring;
        if (i < 0 || i > last) continue;
        const float d = static_cast<float>(i) - level.position;
        const float turn = std::clamp(d, -1.0f, 1.0f);
        const float x = 960.0f + turn * 270.0f + d * 110.0f;
        const float size = mix(400.0f, 330.0f, std::abs(turn));
        const float shown = live * dim * clamp01(7.0f - std::abs(d));
        const Item& item = level.items[static_cast<std::size_t>(i)];
        const TextureStore::Entry* entry = textures.get(item.icon.path, 512);
        const float y = 490.0f + std::abs(turn) * 18.0f;
        if (entry == nullptr) {  // loading, or a game without an icon
          draw_cover(nullptr, x, y, size, turn, shown * 0.18f);
          entry = textures.get(icon_path("categories/icon_category_game"));
          if (entry != nullptr) draw_cover(&entry->texture, x, y, size, turn, shown * 0.6f);
          continue;
        }
        draw_cover(&entry->texture, x, y, size, turn, shown * entry->fade);
        if (i == level.selected) {
          draw_film(x, y, size, size, 0.0f, shown * film_of(item, false) * smooth(1.0f - std::abs(turn) * 8.0f));
        }
      }
    }
    const Item& item = level.items[static_cast<std::size_t>(level.selected)];
    draw_text(kBig, fit(kBig, item.title, 1500.0f), 960.0f, 900.0f, live * dim, Align::center,
              0.8f * (1.0f - panel_t));
    draw_text(kSub, fit(kSub, item.sub, 1300.0f), 960.0f, 946.0f, live * dim * 0.85f, Align::center);
  }

  void draw_level(std::size_t index, Level& level, float alpha) {
    const float relative = static_cast<float>(index) - depth;
    if (level.mode == Mode::grid) return draw_grid(level, relative, alpha);
    if (level.mode == Mode::cover) return draw_coverflow(level, relative, alpha);
    draw_list(level, relative, index == 0, 0.0f, alpha * (1.0f - cover_t));
  }

  void draw_cross(float alpha) {
    if (columns.empty()) return;
    const float drilled = clamp01(depth);
    const float dim = 1.0f - 0.5f * panel_t;
    const float hide = 1.0f - cover_t;
    // Rows of the current column, and of its neighbour while sliding between
    // categories.
    if (depth > 0.0f || !stack.empty()) {
      draw_level(0, level_at(0), alpha);
      for (std::size_t i = 0; i < stack.size(); ++i) draw_level(i + 1, stack[i], alpha);
      if (leaving) draw_level(stack.size() + 1, *leaving, alpha);
    } else {
      for (int i = 0; i < static_cast<int>(columns.size()); ++i) {
        const float d = static_cast<float>(i) - category_position;
        if (std::abs(d) >= 1.0f) continue;
        const float seen = smooth(1.0f - std::abs(d) * 1.35f);
        draw_list(columns[static_cast<std::size_t>(i)].level, 0.0f, true, d * 210.0f, alpha * seen);
      }
    }
    for (int i = 0; i < static_cast<int>(columns.size()); ++i) {
      const Column& column = columns[static_cast<std::size_t>(i)];
      const float d = static_cast<float>(i) - category_position;
      const float focus = smooth(1.0f - std::abs(d));
      const float reach = std::abs(d) <= 1.0f ? 210.0f * std::abs(d) : 210.0f + 199.0f * (std::abs(d) - 1.0f);
      float x = kSpineX + (d < 0.0f ? -reach : reach);
      const bool current = i == category;
      if (current) x = mix(x, kAnchorX, drilled);
      if (x < -120.0f || x > 2040.0f) continue;
      float shown = alpha * hide * mix(0.66f * dim, 1.0f, focus);
      shown *= current ? clamp01(2.0f - depth) : 1.0f - drilled;
      shown *= 1.0f - 0.72f * smooth(spot_t) * (1.0f - drilled);
      draw_icon(column.icon, x, mix(kCatY, 281.0f, focus), mix(94.0f, 150.0f, focus), shown);
      draw_text(kCategory, column.label, x, 362.0f,
                alpha * hide * smooth(focus * 2.0f - 1.0f) * (1.0f - drilled) * dim *
                    (1.0f - 0.72f * smooth(spot_t)),
                Align::center);
    }
  }

  void soft_shadow(float cx, float cy, float w, float h, float alpha) {
    xmb::render::rounded_rect_style style;
    for (int ring = 0; ring < 4; ++ring) {
      const float grow = 3.0f + 5.0f * static_cast<float>(ring);
      style.corner_radius = (10.0f + grow) * s;
      gfx->draw_rounded_rect(
          box(cx - w * 0.5f - grow, cy - h * 0.5f - grow + 6.0f, w + grow * 2.0f, h + grow * 2.0f),
          color{0.0f, 0.0f, 0.0f, 0.10f * alpha}, style);
    }
  }

  // The large cover of the focused game. Its film takes the same place, no
  // wider than the cover, and stands on the middle line of the screen.
  void draw_big_cover(float alpha) {
    const float room = alpha * (1.0f - panel_t) * (1.0f - cover_t);
    if (room <= 0.004f) return;
    const Item* item = focused();
    const float film = item != nullptr ? film_of(*item, true) : 0.0f;
    const float cx = kCoverLeft + 210.0f;
    const TextureStore::Entry* entry = big_path.empty() ? nullptr : textures.get(big_path, 512);
    if (entry != nullptr && big_t > 0.004f) {
      const float iw = static_cast<float>(entry->texture.width());
      const float ih = static_cast<float>(entry->texture.height());
      const float k = 420.0f / std::max(iw, ih) * mix(0.94f, 1.0f, big_t);
      const float a = room * big_t * (1.0f - film);
      soft_shadow(cx, kMiddleY, iw * k, ih * k, a);
      gfx->draw_rounded_image(entry->texture,
                              box(cx - iw * k * 0.5f, kMiddleY - ih * k * 0.5f, iw * k, ih * k),
                              color{1.0f, 1.0f, 1.0f, a}, 10.0f * s);
    }
    const float a = room * film;
    if (a <= 0.004f) return;
    constexpr float kFilmW = 420.0f;
    constexpr float kFilmH = kFilmW * 9.0f / 16.0f;
    soft_shadow(cx, kMiddleY, kFilmW, kFilmH, a);
    draw_film(cx, kMiddleY, kFilmW, kFilmH, 10.0f, a);
    if (settings.hints == 0 || !film_fits()) return;
    const std::string label = S("На весь экран", "Full screen");
    const float left = cx - (text_width(kSub, label) + 44.0f) * 0.5f;
    const float y = kMiddleY + kFilmH * 0.5f + 44.0f;
    draw_button("Y", left + 16.0f, y, 0.9f * a);
    draw_text(kSub, label, left + 44.0f, y + 9.0f, 0.9f * a);
  }

  void draw_cinema() {
    if (cinema_t <= 0.004f) return;
    const float t = smooth(cinema_t);
    fill(0.0f, 0.0f, 1920.0f, 1080.0f, color{0.0f, 0.0f, 0.0f, t});
    if (video_frame.width <= 0 || video_t <= 0.004f) return;
    const float k = std::min(1920.0f / static_cast<float>(video_frame.width),
                             1080.0f / static_cast<float>(video_frame.height));
    const float w = static_cast<float>(video_frame.width) * k;
    const float h = static_cast<float>(video_frame.height) * k;
    const float alpha = smooth(video_t) * (settings.game_video == 1 ? 1.0f : t);
    draw_film(mix(film_box.x + film_box.width * 0.5f, 960.0f, t),
              mix(film_box.y + film_box.height * 0.5f, 540.0f, t), mix(film_box.width, w, t),
              mix(film_box.height, h, t), 10.0f * (1.0f - t), alpha);
  }

  // ========================================================== status bar
  void draw_status(float alpha) {
    if (alpha <= 0.004f) return;
    const int style = settings.status_style;
    const float y = 111.0f;
    if (glass() && style == 0) pane(1336.0f, 83.0f, 584.0f, 56.0f, alpha, 0.25f);
    if (glass() && style == 2) pane(0.0f, 83.0f, 1920.0f, 56.0f, alpha, 0.25f);
    if (style == 0) {
      xmb::render::rounded_rect_style frame;
      frame.corner_radius = 4.0f * s;
      frame.border_width = 2.0f * s;
      frame.border_color = color{1.0f, 1.0f, 1.0f, 0.42f * alpha};
      gfx->draw_rounded_rect(box(1336.0f, 83.0f, 640.0f, 56.0f),
                             color{1.0f, 1.0f, 1.0f, 0.05f * alpha}, frame);
    } else if (style == 2) {
      fill(0.0f, 83.0f, 1920.0f, 56.0f, color{1.0f, 1.0f, 1.0f, 0.07f * alpha});
      fill(0.0f, 83.0f, 1920.0f, 2.0f, color{1.0f, 1.0f, 1.0f, 0.22f * alpha});
      fill(0.0f, 137.0f, 1920.0f, 2.0f, color{1.0f, 1.0f, 1.0f, 0.22f * alpha});
    }
    if (style == 2) {
      if (!columns.empty()) {
        const Column& column = columns[static_cast<std::size_t>(category)];
        draw_icon(column.icon, 150.0f, y, 50.0f, alpha);
        draw_text(kPanel, column.label, 186.0f, y + 10.0f, alpha);
      }
    }
    // Analogue clock face, then date and time to its left.
    const float cx = 1797.0f;
    xmb::render::rounded_rect_style ring;
    ring.corner_radius = 16.0f * s;
    ring.border_width = 3.0f * s;
    ring.border_color = ink(alpha);
    gfx->draw_rounded_rect(box(cx - 16.0f, y - 16.0f, 32.0f, 32.0f), color{0, 0, 0, 0}, ring);
    const auto hand = [&](float turn, float length) {
      const float a = turn * 6.2831853f;
      const float dx = std::sin(a);
      const float dy = -std::cos(a);
      const float w = 1.5f;
      const color white = ink(alpha);
      const std::array<vertex, 6> quad{
          corner((cx - dy * w) * s, (y + dx * w) * s, white),
          corner((cx + dy * w) * s, (y - dx * w) * s, white),
          corner((cx + dx * length - dy * w) * s, (y + dy * length + dx * w) * s, white),
          corner((cx + dx * length - dy * w) * s, (y + dy * length + dx * w) * s, white),
          corner((cx + dy * w) * s, (y - dx * w) * s, white),
          corner((cx + dx * length + dy * w) * s, (y + dy * length - dx * w) * s, white)};
      gfx->draw_mesh(quad);
    };
    const float minutes = static_cast<float>(clock.tm_min) / 60.0f;
    hand((static_cast<float>(clock.tm_hour % 12) + minutes) / 12.0f, 7.5f);
    hand(minutes, 12.0f);

    char text[48];
    char date[16] = "";
    if (settings.date_format != 2) {
      const int a = settings.date_format == 0 ? clock.tm_mday : clock.tm_mon + 1;
      const int b = settings.date_format == 0 ? clock.tm_mon + 1 : clock.tm_mday;
      std::snprintf(date, sizeof(date), "%d/%d  ", a, b);
    }
    if (settings.clock_24h != 0) {
      std::snprintf(text, sizeof(text), "%s%d:%02d", date, clock.tm_hour, clock.tm_min);
    } else {
      const int hour = clock.tm_hour % 12 == 0 ? 12 : clock.tm_hour % 12;
      std::snprintf(text, sizeof(text), "%s%d:%02d %s", date, hour, clock.tm_min,
                    clock.tm_hour < 12 ? "AM" : "PM");
    }
    draw_text(kPanel, text, 1770.0f, y + 10.0f, alpha, Align::right);
    float x = 1770.0f - text_width(kPanel, text) - 34.0f;

    if (device.battery >= 0) {
      if (settings.battery_percent != 0) {
        const std::string percent = std::to_string(device.battery) + "%";
        draw_text(kSub, percent, x, y + 9.0f, alpha, Align::right);
        x -= text_width(kSub, percent) + 12.0f;
      }
      xmb::render::rounded_rect_style shell;
      shell.corner_radius = 4.0f * s;
      shell.border_width = 2.0f * s;
      shell.border_color = ink(alpha);
      gfx->draw_rounded_rect(box(x - 40.0f, y - 10.0f, 36.0f, 20.0f), color{0, 0, 0, 0}, shell);
      fill(x - 4.0f, y - 4.0f, 3.0f, 8.0f, ink(alpha));
      const float level = clamp01(static_cast<float>(device.battery) / 100.0f);
      const color charge = device.charging        ? color{0.55f, 1.0f, 0.6f, alpha}
                           : device.battery <= 15 ? color{1.0f, 0.42f, 0.36f, alpha}
                                                  : ink(alpha);
      fill(x - 36.5f, y - 6.5f, 29.0f * level, 13.0f, charge);
      x -= 62.0f;
    }
    if (device.network == 1) {
      for (int i = 0; i < 3; ++i) {
        const float h = 8.0f + 6.0f * static_cast<float>(i);
        fill(x - 22.0f + 9.0f * static_cast<float>(i), y + 10.0f - h, 6.0f, h,
             ink(alpha * (i < device.signal ? 1.0f : 0.3f)));
      }
    }
  }

  // ============================================================== panels
  static float panel_top(const Panel& panel) {
    const int rows = std::min(kPanelRows, static_cast<int>(panel.options.size()));
    // Short menus start beside the focused row, long ones grow upwards.
    return std::min(kRowY - 20.0f, 960.0f - static_cast<float>(rows - 1) * kPanelRow);
  }

  void draw_panel() {
    if (panel_t <= 0.004f) return;
    const Panel* panel = !panels.empty() ? &panels.back() : closing_panel ? &*closing_panel : nullptr;
    if (panel == nullptr) return;
    const float t = smooth(panel_t);
    const float x = kPanelX + (1.0f - t) * 260.0f;
    const color tint{std::min(1.0f, bottom[0] * 0.5f + 0.5f), std::min(1.0f, bottom[1] * 0.5f + 0.5f),
                     std::min(1.0f, bottom[2] * 0.5f + 0.5f), 1.0f};
    const auto veil = [&](float a) { return color{tint.r, tint.g, tint.b, a * t}; };
    const auto shade = [&](float a) { return color{0.0f, 0.0f, 0.0f, a * t}; };
    // A sheet of light from the edge of the list to the edge of the screen:
    // brightest at its left side, gone after a third of the width.
    if (glass()) {
      pane(x, 0.0f, 1920.0f - x, 1080.0f, t, 0.50f);
      horizontal_gradient(x, x + 120.0f, 0.0f, 1080.0f, veil(0.30f), veil(0.15f));
      horizontal_gradient(x + 120.0f, x + 520.0f, 0.0f, 1080.0f, veil(0.15f), veil(0.02f));
    } else {
      horizontal_gradient(x, 1920.0f, 0.0f, 1080.0f, shade(0.20f), shade(0.34f));
      horizontal_gradient(x, x + 250.0f, 0.0f, 1080.0f, veil(0.26f), veil(0.20f));
      horizontal_gradient(x + 250.0f, x + 420.0f, 0.0f, 1080.0f, veil(0.20f), veil(0.0f));
    }
    horizontal_gradient(x - 26.0f, x, 0.0f, 1080.0f, shade(0.0f), shade(0.16f));
    fill(x - 2.0f, 0.0f, 2.0f, 1080.0f, color{1.0f, 1.0f, 1.0f, 0.55f * t});

    const float slide = panel_slide * 130.0f;
    const float content = t * (1.0f - std::abs(panel_slide));
    const float base = panel_top(*panel);
    const int rows = static_cast<int>(panel->options.size());
    if (!panel->title.empty()) {
      draw_text(kSub, fit(kSub, panel->title, 540.0f), x + 20.0f + slide, base - 82.0f, content * 0.75f);
      horizontal_gradient(x + 20.0f, 1880.0f, base - 64.0f, base - 62.0f,
                          color{1, 1, 1, 0.35f * content}, color{1, 1, 1, 0.0f});
    }
    for (int i = 0; i < rows; ++i) {
      const float at = static_cast<float>(i) - panel_scroll;
      if (at < -1.0f || at > static_cast<float>(kPanelRows)) continue;
      const float shown = content * clamp01(at + 1.0f) * clamp01(static_cast<float>(kPanelRows) - at);
      const float y = base + at * kPanelRow;
      const Option& option = panel->options[static_cast<std::size_t>(i)];
      const bool selected = i == panel->selected;
      float text_x = x + 20.0f + slide;
      if (selected) {
        horizontal_gradient(x, x + 480.0f, y - 25.0f, y + 25.0f, color{1.0f, 1.0f, 1.0f, 0.16f * shown},
                            color{1.0f, 1.0f, 1.0f, 0.0f});
      }
      if (option.tint) {
        const Rgb& c = *option.tint;
        xmb::render::rounded_rect_style style;
        style.corner_radius = 3.0f * s;
        const float grow = selected ? 4.0f : 0.0f;
        if (selected) {
          style.border_width = 3.0f * s;
          style.border_color = color{1.0f, 1.0f, 1.0f, shown};
        }
        gfx->draw_rounded_rect(box(text_x - grow, y - 18.0f - grow, 36.0f + 2 * grow, 36.0f + 2 * grow),
                               color{std::min(1.0f, c[0]), std::min(1.0f, c[1]), std::min(1.0f, c[2]), shown},
                               style);
        text_x += 56.0f;
      }
      const float right = option.more ? 1850.0f : option.checked ? 1846.0f : 1890.0f;
      draw_text(kPanel, fit(kPanel, option.label, right - text_x), text_x, y + 10.0f,
                shown * (selected ? 1.0f : 0.82f), Align::left,
                selected ? mix(0.4f, 1.0f, panel_glow) : 0.0f);
      if (option.more) {
        draw_glyph(icon_path("buttons/icon_button_default_right"), 1872.0f, y, 26.0f, shown * 0.9f);
      }
      if (option.checked) {
        xmb::render::rounded_rect_style dot;
        dot.corner_radius = 6.0f * s;
        gfx->draw_rounded_rect(box(1866.0f, y - 6.0f, 12.0f, 12.0f), color{1, 1, 1, shown}, dot);
      }
    }
    if (panel_scroll > 0.05f) {
      draw_glyph(icon_path("buttons/icon_button_default_up"), x + 34.0f, base - 42.0f, 22.0f, content * 0.8f);
    }
    if (panel_scroll + static_cast<float>(kPanelRows) < static_cast<float>(rows) - 0.05f) {
      draw_glyph(icon_path("buttons/icon_button_default_down"), x + 34.0f,
                 base + kPanelRow * kPanelRows - 12.0f, 22.0f, content * 0.8f);
    }
  }

  // ============================================================= dialogs
  void draw_dialog() {
    if (!dialog || dialog_t <= 0.004f) return;
    const float t = smooth(dialog_t);
    fill(0.0f, 0.0f, 1920.0f, 1080.0f, color{0.0f, 0.0f, 0.0f, 0.22f * t});
    if (glass()) pane(0.0f, 198.0f, 1920.0f, 682.0f, t, 0.45f);
    for (const float y : {198.0f, 879.0f}) {
      if (glass()) {
        hairline(0.0f, 1920.0f, y, 0.75f * t);
      } else {
        fill(0.0f, y, 1920.0f, 2.0f, color{1.0f, 1.0f, 1.0f, 0.35f * t});
      }
    }
    const Dialog& d = *dialog;
    if (!d.rows.empty()) {
      const float row = 48.0f;
      const float total = static_cast<float>(d.rows.size()) * row;
      const bool art = d.icon.art;
      const float head = art ? 190.0f : 130.0f;
      float y = 540.0f - (total + head + 30.0f) * 0.5f;
      draw_icon(d.icon, 960.0f, y + head * 0.5f, art ? 190.0f : 140.0f, t);
      y += head + 62.0f;
      for (const auto& [name, value] : d.rows) {
        draw_text(kPanel, name, 850.0f, y, t * 0.85f, Align::right);
        draw_text(kPanel, fit(kPanel, value, 950.0f), 886.0f, y, t);
        y += row;
      }
    } else {
      const std::vector<std::string>& lines = wrap(kTitle, d.text, 1240.0f);
      float y = 552.0f - static_cast<float>(lines.size()) * 25.0f + (d.title.empty() ? 0.0f : 36.0f);
      if (!d.title.empty()) {
        draw_text(kBig, fit(kBig, d.title, 1500.0f), 960.0f, y - 56.0f, t, Align::center);
      }
      for (const std::string& line : lines) {
        draw_text(kTitle, line, 960.0f, y, t * 0.95f, Align::center);
        y += 50.0f;
      }
    }
    const int count = static_cast<int>(d.buttons.size());
    for (int i = 0; i < count; ++i) {
      const float x = 960.0f + (static_cast<float>(i) - static_cast<float>(count - 1) * 0.5f) * 340.0f;
      const bool selected = i == d.selected;
      draw_text(kTitle, d.buttons[static_cast<std::size_t>(i)].first, x, 826.0f,
                t * (selected ? 1.0f : 0.55f), Align::center, selected ? 1.0f : 0.0f);
    }
    float x = count > 0 ? 780.0f : 890.0f;
    if (count > 0) {
      x = draw_button("A", x, 932.0f, t);
      draw_text(kPanel, S("Выбрать", "Enter"), x, 942.0f, t);
      x += text_width(kPanel, S("Выбрать", "Enter")) + 76.0f;
    }
    x = draw_button("B", x, 932.0f, t);
    draw_text(kPanel, S("Назад", "Back"), x, 942.0f, t);
  }

  void draw_viewer() {
    if (viewer.empty() || viewer_t <= 0.004f) return;
    fill(0.0f, 0.0f, 1920.0f, 1080.0f, color{0.0f, 0.0f, 0.0f, viewer_t});
    const std::string& path = viewer[static_cast<std::size_t>(viewer_index)].path;
    // The grid keeps small copies under the plain path; "//" makes a separate
    // full-size entry for the same file.
    std::string full = path;
    const std::size_t slash = full.rfind('/');
    if (slash != std::string::npos) full.insert(slash, "/");
    const TextureStore::Entry* entry = textures.get(full, 1920);
    const TextureStore::Entry* shown = entry != nullptr ? entry : textures.get(path, 512);
    if (shown != nullptr) {
      const float iw = static_cast<float>(shown->texture.width());
      const float ih = static_cast<float>(shown->texture.height());
      const float k = std::min(1920.0f / iw, 1080.0f / ih);
      gfx->draw_image(shown->texture,
                      box(960.0f - iw * k * 0.5f, 540.0f - ih * k * 0.5f, iw * k, ih * k),
                      color{1.0f, 1.0f, 1.0f, viewer_t});
    }
  }

  void draw_hint(float alpha) {
    const Item* item = focused();
    if (settings.hints == 0 || item == nullptr || !item->options) return;
    const float a = alpha * (1.0f - panel_t) * (1.0f - dialog_t) *
                    smooth((focus_time - 0.7f) / 0.35f);
    if (a <= 0.004f) return;
    const std::string label = S("Параметры", "Options");
    const float w = text_width(kSub, label) + 74.0f;
    const bool low = !stack.empty() && stack.back().mode != Mode::list;
    const float x = 1830.0f - w;
    const float y = low ? 1010.0f : 975.0f;
    draw_button("X", x + 30.0f, y, a);
    draw_text(kSub, label, x + 58.0f, y + 9.0f, a);
  }

  void draw_boot() {
    const float out = booting ? 1.0f : 1.0f - ui_t;
    if (settings.startup == 0 || out <= 0.004f) return;
    const bool full = settings.startup == 2;
    const float logo_out = full ? 4.6f : 3.0f;
    const float veil = booting ? 1.0f - 0.45f * smooth((boot - 0.4f) / 1.6f) : 0.55f * out;
    fill(0.0f, 0.0f, 1920.0f, 1080.0f, color{0.0f, 0.0f, 0.0f, veil * (booting ? 1.0f : out)});
    const float logo = out * smooth((boot - 0.5f) / 0.9f) * (1.0f - smooth((boot - logo_out) / 0.6f));
    const TextureStore::Entry* entry = textures.get("romfs:/logo_switchxmb.png");
    if (entry != nullptr && logo > 0.004f) {
      const float w = 620.0f;
      const float h = w * static_cast<float>(entry->texture.height()) /
                      static_cast<float>(entry->texture.width());
      gfx->draw_image(entry->texture, box(1764.0f - w, 530.0f - h * 0.5f, w, h),
                      color{1.0f, 1.0f, 1.0f, logo});
    }
    if (!full) return;
    const float warning = out * smooth((boot - 5.6f) / 0.5f) * (1.0f - smooth((boot - 9.4f) / 0.5f));
    if (warning <= 0.004f) return;
    draw_text(kPanel, S("ПРЕДУПРЕЖДЕНИЕ ОБ ЭПИЛЕПСИИ", "PHOTOSENSITIVITY WARNING"), 330.0f, 480.0f, warning);
    const std::vector<std::string>& lines =
        wrap(kPanel, S("Если у вас или ваших родственников были эпилептические приступы, перед "
                       "игрой проконсультируйтесь с врачом. Мигающее изображение может вызвать "
                       "приступ, даже если раньше их не было.",
                       "If you have a history of epilepsy or seizures, consult a doctor before "
                       "playing. Flashing images may trigger seizures even in people who never "
                       "had them."),
             1260.0f);
    float y = 526.0f;
    for (const std::string& line : lines) {
      draw_text(kPanel, line, 330.0f, y, warning);
      y += 42.0f;
    }
  }

  // ============================================================== render
  void render() {
    if (gfx == nullptr) return;
    if (gfx->text_cache_full()) {
      gfx->reset_text_cache();
      text_ids.clear();
      fitted.clear();
      wrapped.clear();
    }
    const bool targets = sync_targets();
    if (targets) draw_scene();

    const rect screen{0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height)};
    const float under = ui_t * (1.0f - smooth(dialog_t));
    gfx->set_default_target();
    gfx->begin_frame(width, height, true, color{0.0f, 0.0f, 0.0f, 1.0f});
    if (targets) {
      gfx->set_glass_source(blur_a);
      gfx->draw_target(scene, screen);
      // Art and films chosen for the game are there to be seen: they only darken.
      const float spot = smooth(spot_t) * (1.0f - cinema_t);
      const float soft = std::max(blur_t, spot * (1.0f - own_t * ui_t));
      if (soft > 0.004f && blur_a.valid()) gfx->draw_target(blur_a, screen, blend_mode::alpha, soft);
      gfx->draw_rect(screen, color{0.0f, 0.0f, 0.0f, std::max(0.14f * blur_t, 0.26f * spot)});
    }
    draw_cross(under);
    draw_big_cover(under);
    draw_status(under * (1.0f - panel_t) * (1.0f - 0.8f * smooth(spot_t)));
    draw_panel();
    draw_hint(under);
    draw_dialog();
    draw_viewer();
    draw_cinema();
    if (notice_time > 0.0f) {
      const float a = ui_t * notice_alpha();
      const float w = text_width(kPanel, notice) + 80.0f;
      const float wide = w * 0.5f + 60.0f;
      const color dark{0.0f, 0.0f, 0.0f, 0.62f * a};
      const color clear{0.0f, 0.0f, 0.0f, 0.0f};
      horizontal_gradient(960.0f - wide, 960.0f - wide * 0.5f, 985.0f, 1051.0f, clear, dark);
      fill(960.0f - wide * 0.5f, 985.0f, wide, 66.0f, dark);
      horizontal_gradient(960.0f + wide * 0.5f, 960.0f + wide, 985.0f, 1051.0f, dark, clear);
      hairline(960.0f - wide, 960.0f + wide, 984.0f, 0.6f * a);
      hairline(960.0f - wide, 960.0f + wide, 1050.0f, 0.6f * a);
      draw_text(kPanel, notice, 960.0f, 1028.0f, a, Align::center);
    }
    draw_boot();
    if (launch_t > 0.004f) {
      fill(0.0f, 0.0f, 1920.0f, 1080.0f, color{0.0f, 0.0f, 0.0f, launch_t});
    }
    gfx->end_frame();
  }

  void set_size(int w, int h) {
    width = std::max(1, w);
    height = std::max(1, h);
    s = static_cast<float>(height) / 1080.0f;
    select_styles();
  }
};

// ================================================================== public
Launcher::Launcher(Platform& platform) : impl_(std::make_unique<Impl>(platform)) {}
Launcher::~Launcher() { shutdown(); }

bool Launcher::initialize(renderer& gfx, int width, int height) {
  Impl& d = *impl_;
  if (!gfx.valid()) return false;
  d.gfx = &gfx;
  load_settings(d.settings);
  d.library.load();
  d.apply_language();
  d.load_current_theme();
  d.clock = d.platform.local_time();
  d.device = d.platform.status();
  d.set_size(width, height);
  if (d.style_id(kTitle) < 0) {
    log_line("[xmb] no usable font, cannot start");
    return false;
  }
  d.textures.start(gfx, d.platform);
  d.platform.set_volumes(d.settings.ui_volume, d.settings.music_volume);
  d.platform.set_mixer([video = &d.video](std::int16_t* out, std::size_t frames) {
    video->mix(out, frames);
  });
  d.platform.art_key(d.settings.steamgriddb_key);
  d.columns = d.build_columns();
  for (std::size_t i = 0; i < d.columns.size(); ++i) {
    if (d.columns[i].id == "game") d.category = static_cast<int>(i);
  }
  d.category_position = static_cast<float>(d.category);
  d.booting = d.settings.startup != 0;
  d.start_loader();
  return true;
}

void Launcher::shutdown() {
  if (!impl_ || impl_->gfx == nullptr) return;
  Impl& d = *impl_;
  if (d.loader.joinable()) d.loader.join();
  if (d.unpacker.joinable()) d.unpacker.join();
  if (d.scanner.joinable()) d.scanner.join();
  d.platform.set_mixer({});
  d.stop_video();
  d.stop_moving();
  d.gfx->destroy_texture(d.moving_now);
  d.gfx->destroy_texture(d.moving_next);
  d.textures.stop();
  d.release_targets();
  d.gfx = nullptr;
}

void Launcher::resize(int width, int height) {
  if (width <= 0 || height <= 0 || (width == impl_->width && height == impl_->height)) return;
  impl_->release_targets();
  impl_->set_size(width, height);
}

void Launcher::press(Button button, int repeat) { impl_->press(button, repeat); }
void Launcher::touch(Touch phase, float x, float y) { impl_->touch(phase, x, y); }
void Launcher::update(double dt) { impl_->update(dt); }
void Launcher::render() { impl_->render(); }
bool Launcher::exit_requested() const { return impl_->exit; }

void Launcher::report_frame_time(double average_ms, double late) {
  Impl& d = *impl_;
  if (d.settings.render_scale != 0 || d.booting) return;
  // One long frame is a file being read; a slow GPU is late most of the time.
  const bool slow = late > 0.5;
  d.slow_seconds = slow ? d.slow_seconds + 1 : 0;
  d.calm_seconds = late < 0.05 ? d.calm_seconds + 1 : 0;
  if (d.slow_seconds >= 3 && d.auto_scale > 0.5f) {
    d.keep_scale = d.raised;  // full size was too much after all
    d.auto_scale -= 0.25f;
  } else if (d.calm_seconds >= 30 && d.auto_scale < 1.0f && !d.keep_scale) {
    d.raised = true;
    d.auto_scale += 0.25f;
  } else {
    return;
  }
  d.slow_seconds = d.calm_seconds = 0;
  log_line("[xmb] auto quality: %.1f ms per frame, background at %d%%", average_ms,
           background_percent());
}

int Launcher::background_percent() const {
  return impl_->settings.render_scale == 0
             ? static_cast<int>(std::lround(impl_->auto_scale * 100.0f))
             : impl_->settings.render_scale;
}

bool Launcher::settled() const {
  Impl& d = *impl_;
  if (d.loading() || d.booting || d.unpacking || d.scanning || !d.unpack_checked || d.textures.busy()) return false;
  if (d.moving_loader.joinable() && !d.moving_done) return false;
  {
    const std::lock_guard lock(d.inbox.mutex);
    if (d.inbox.titles || d.inbox.tracks || d.inbox.homebrew) return false;
  }
  return d.ui_t > 0.99f && std::abs(d.depth - static_cast<float>(d.stack.size())) < 0.01f;
}

std::string Launcher::describe() const {
  Impl& d = *impl_;
  if (d.columns.empty()) return {};
  std::string out = d.columns[static_cast<std::size_t>(d.category)].id;
  for (const Level& level : d.stack) out += "/" + level.id;
  const Item* item = d.focused();
  out += ":" + (item != nullptr ? item->key : std::string("-"));
  if (!d.panels.empty()) {
    const Panel& panel = d.panels.back();
    out += " panel=" + panel.options[static_cast<std::size_t>(panel.selected)].label;
  }
  if (d.dialog_open) out += " dialog";
  if (d.cinema) out += " film";
  if (d.viewer_open) out += " viewer=" + std::to_string(d.viewer_index);
  return out;
}

}  // namespace xmb
