module;

#include "launcher/library.hpp"
#include "launcher/platform.hpp"
#include "launcher/settings.hpp"
#include "log.hpp"
#include "maxmb/content.hpp"
#include "paths.hpp"

#include "image_texture.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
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

import openxmb.switch_render;
import openxmb.switch_theme;

#include "launcher/textures.hpp"

namespace xmb {
namespace {

using openxmb::render::background_mode;
using openxmb::render::background_params;
using openxmb::render::blend_mode;
using openxmb::render::color;
using openxmb::render::rect;
using openxmb::render::render_target;
using openxmb::render::renderer;
using openxmb::render::texture;
using openxmb::render::vertex;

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

enum Style { kTitle, kSub, kCategory, kPanel, kBig, kSmall, kStyleCount };
constexpr std::array<int, kStyleCount> kStyleSize{34, 25, 25, 29, 46, 21};

// ------------------------------------------------------------------ model
struct Icon {
  std::string path;
  bool badge = false;  // the PS3 wrench in the corner (settings rows)
  bool art = false;    // full-colour picture drawn as a tile
  float aspect = 1.0f;
};

struct Option {
  std::string label;
  std::function<void()> act = nullptr;
  std::function<std::vector<Option>()> more = nullptr;  // opens a nested list
  std::function<void()> preview = nullptr;              // runs while focused
  int swatch = -2;                            // -2 none, else theme colour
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
struct Inbox {
  std::mutex mutex;
  std::optional<std::vector<UserInfo>> users;
  std::optional<std::vector<TitleInfo>> titles;
  std::optional<std::vector<HomebrewInfo>> homebrew;
  std::optional<std::vector<Photo>> photos;
  std::optional<std::vector<Track>> tracks;
  std::optional<std::vector<Section>> sections;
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

std::string cached_art(std::uint64_t id) {
  char stem[96];
  std::snprintf(stem, sizeof(stem), "%s/%016llx", kArtCacheDir,
                static_cast<unsigned long long>(id));
  for (const char* ext : {".png", ".jpg", ".jpeg"}) {
    if (file_exists(std::string(stem) + ext)) return std::string(stem) + ext;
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
  std::array<float, 3> top{};
  std::array<float, 3> bottom{};
  float night = 0.0f;
  bool theme_ready = false;
  double wave_clock = 20.0;
  std::string art_path;       // wanted picture
  std::string art_shown;      // picture being drawn
  float art_t = 0.0f;
  float wallpaper_t = 0.0f;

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
      if (take(inbox.titles, titles)) titles_ready = true;
      if (take(inbox.homebrew, homebrew)) homebrew_ready = true;
      take(inbox.photos, photos);
      take(inbox.tracks, tracks);
      take(inbox.sections, sections);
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
    configure_art();
    refresh();
  }

  void apply_settings() {
    const bool before = russian;
    apply_language();
    if (before != russian && !columns.empty()) refresh();
    platform.set_volumes(settings.ui_volume, settings.music_volume);
    focus_done = false;  // artwork or game music may have been switched
    if (settings.game_art == 0) art_path.clear();
    if (settings.game_music == 0 && playing.empty()) platform.music_stop();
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
      if (swatches && value >= 0) option.swatch = value;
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
                         S("Цвет, фон и волны.", "Colour, background and waves."),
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
    out.push_back(action("controllers", S("Настройки контроллеров", "Controller Settings"),
                         S("Открывает системное окно подключения контроллеров.",
                           "Opens the console's controller window."),
                         badge("xmb/controller"),
                         [this] { run_action(SystemAction::controllers); }));
    out.push_back(action("switch", S("Настройки Nintendo Switch", "Nintendo Switch Settings"),
                         S("Открывает меню HOME: системные настройки находятся в нём, "
                           "и консоль не даёт приложениям открыть их напрямую.",
                           "Opens the HOME Menu: the console keeps its settings there and "
                           "does not let apps open them directly."),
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

  std::vector<Item> theme_items() {
    std::vector<Item> out;
    const Icon dot = sys("ps3/menu_drivers");
    std::vector<std::pair<int, std::string>> colors{{-1, S("Исходный", "Original")}};
    const std::array<const char*, 12> ru{"Январь", "Февраль", "Март", "Апрель", "Май",
                                         "Июнь", "Июль", "Август", "Сентябрь", "Октябрь",
                                         "Ноябрь", "Декабрь"};
    for (int i = 0; i < 12; ++i) {
      colors.push_back({i, russian ? std::string(ru[static_cast<std::size_t>(i)])
                                   : std::string(openxmb::switch_port::month_name(i))});
    }
    out.push_back(choice("color", S("Цвет", "Color"),
                         S("Цвет фона. Исходный меняется каждый месяц, как на PS3.",
                           "Background colour. Original changes every month, like on PS3."),
                         dot, &Settings::color, std::move(colors), true));
    out.push_back(choice("background", S("Фон", "Background"),
                         S("Своя картинка: /switch/SwitchXMB/background.png или .jpg",
                           "Own picture: /switch/SwitchXMB/background.png or .jpg"),
                         dot, &Settings::background,
                         {{0, S("Оригинал", "Original")},
                          {1, S("Простые волны", "Simple waves")},
                          {2, S("Без волн", "No waves")},
                          {3, S("Своя картинка", "Own picture")}}));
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
    // Only the rows that change the chosen background are offered.
    if (settings.background <= 1) {
      out.push_back(choice("speed", S("Скорость волн", "Wave speed"), {}, dot,
                           &Settings::wave_speed,
                           {{0, S("Стоят на месте", "Still")},
                            {50, S("Медленно", "Slow")},
                            {100, S("Обычно", "Normal")},
                            {160, S("Быстро", "Fast")}}));
    }
    if (settings.background != 3) {
      out.push_back(choice("bright", S("Яркость фона", "Background brightness"), {}, dot,
                           &Settings::wave_brightness,
                           {{60, "60%"}, {80, "80%"}, {100, "100%"}, {120, "120%"}}));
    }
    if (settings.background == 0) {
      out.push_back(toggle("particles", S("Искры", "Sparkles"),
                           S("Мерцающие частицы вдоль волны.", "Glittering dust along the wave."),
                           dot, &Settings::particles));
    }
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
    out.push_back(toggle("sgdb", "SteamGridDB",
                         S("Скачивает фоны по названию игры. Нужен ваш ключ API; названия игр "
                           "отправляются на steamgriddb.com.",
                           "Downloads backgrounds by game name. Needs your API key; game names "
                           "are sent to steamgriddb.com."),
                         dot, &Settings::steamgriddb));
    Item key = action("sgdb-key", S("Ключ SteamGridDB", "SteamGridDB key"),
                      S("Бесплатный ключ: steamgriddb.com → Preferences → API.",
                        "Free key: steamgriddb.com → Preferences → API."),
                      dot, [this] {
      std::string text = settings.steamgriddb_key;
      if (!platform.keyboard(S("Ключ API SteamGridDB", "SteamGridDB API key"), text)) return;
      std::erase_if(text, [](char c) { return static_cast<unsigned char>(c) <= ' '; });
      settings.steamgriddb_key = text;
      settings_changed();
      configure_art();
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
    row("Волна PS3", "PS3 wave",
        file_exists(kLinesPath) ? S("Ваш lines.qrc", "Your lines.qrc")
                                : S("Встроенная замена (нет lines.qrc)",
                                    "Built-in stand-in (no lines.qrc)"));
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
    item.icon = {title.icon, false, true};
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
    return out;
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
  Item photo_item(const std::vector<Photo>& list, int index) {
    Item item;
    const Photo& photo = list[static_cast<std::size_t>(index)];
    item.key = photo.path;
    item.title = photo.path.substr(photo.path.rfind('/') + 1);
    // Album names start with YYYYMMDDhhmmss.
    if (item.title.size() >= 14 &&
        std::all_of(item.title.begin(), item.title.begin() + 14,
                    [](char c) { return c >= '0' && c <= '9'; })) {
      item.title = item.title.substr(6, 2) + "." + item.title.substr(4, 2) + "." +
                   item.title.substr(0, 4) + "  " + item.title.substr(8, 2) + ":" +
                   item.title.substr(10, 2);
    }
    item.icon = {photo.path, false, true, 16.0f / 9.0f};
    item.act = [this, list, index] {
      viewer = list;
      viewer_index = index;
      viewer_open = true;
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
    if (viewer_open) return press_viewer(button);
    if (dialog_open) return press_dialog(button);
    if (!panels.empty()) return press_panel(button, repeat);
    press_menu(button, repeat);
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
    if (booting || viewer_open) return press(Button::a, 0);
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
    approach(blur_t, panel_open || dialog_open || !stack.empty() ? 1.0f : 0.0f, dt, 8.0f);
    const bool cover = !stack.empty() && stack.back().mode == Mode::cover;
    approach(cover_t, cover ? 1.0f : 0.0f, dt, 11.0f);
    notice_time = std::max(0.0f, notice_time - dt);

    if (pending_launch) {
      approach(launch_t, 1.0f, dt, 9.0f);
      if (launch_t > 0.985f) {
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

    update_focus(dt);
  }

  void update_theme(float dt) {
    static constexpr std::array<float, 6> kHours{-1.0f, 13.0f, 6.375f, 18.5f, 19.5f, 22.0f};
    const float fixed = kHours[static_cast<std::size_t>(settings.day_night)];
    const float hour = fixed >= 0.0f ? fixed
                                     : static_cast<float>(clock.tm_hour) +
                                           static_cast<float>(clock.tm_min) / 60.0f;
    const int month = settings.color >= 0 ? settings.color : clock.tm_mon;
    const auto target = openxmb::switch_port::month_gradient(month, hour);
    if (!theme_ready) {
      top = target.top;
      bottom = target.bottom;
      night = target.night_day_blend;
      theme_ready = true;
      return;
    }
    for (std::size_t i = 0; i < 3; ++i) {
      approach(top[i], target.top[i], dt, 4.0f);
      approach(bottom[i], target.bottom[i], dt, 4.0f);
    }
    approach(night, target.night_day_blend, dt, 4.0f);
  }

  void configure_art() {
    platform.art_configure(settings.steamgriddb != 0 ? settings.steamgriddb_key : std::string{});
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
    }
    if (calm && id != 0 && focus_time > 0.55f && !focus_done) {
      focus_done = true;
      if (settings.game_art != 0) {
        art_path = find_media(id, {"background.png", "background.jpg", "background.jpeg"});
        if (art_path.empty() && settings.steamgriddb != 0) {
          art_path = cached_art(id);
          if (art_path.empty() && !settings.steamgriddb_key.empty()) {
            platform.art_request(id, item->title);
          }
        }
      }
      if (playing.empty() && settings.game_music != 0) {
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
                   color{1.0f, 1.0f, 1.0f, std::min(1.0f, alpha)}, 1.0f, 1.6f * s,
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

  void draw_glyph(const std::string& path, float cx, float cy, float size, float alpha) {
    if (alpha <= 0.004f) return;
    const TextureStore::Entry* entry = textures.get(path, 512);
    if (entry == nullptr) return;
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
    const auto low = [&](std::size_t i) { return mix(1.0f, std::min(1.0f, bottom[i]), 0.26f); };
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
    quad(0.0f, 0.0f, 1.0f, 1.0f, 1.0f, alpha, true);
    openxmb::render::triangle_draw draw;
    draw.vertices = mesh;
    draw.image = &image;
    draw.depth = false;
    gfx->draw_textured_triangles({&draw, 1});
  }

  void draw_icon(const Icon& icon, float cx, float cy, float size, float alpha) {
    if (alpha <= 0.004f) return;
    if (icon.art) {
      const float w = icon.aspect > 1.0f ? size * 1.25f : size;
      const float h = w / icon.aspect;
      const TextureStore::Entry* entry = textures.get(icon.path, 512);
      const float shown = entry != nullptr ? entry->fade : 0.0f;
      if (shown < 1.0f) {
        openxmb::render::rounded_rect_style style;
        style.corner_radius = 7.0f * s;
        gfx->draw_rounded_rect(box(cx - w * 0.5f, cy - h * 0.5f, w, h),
                               color{1.0f, 1.0f, 1.0f, 0.15f * alpha * (1.0f - shown)}, style);
        if (icon.path.empty() || textures.failed(icon.path)) {
          draw_glyph(icon_path("categories/icon_category_game"), cx, cy, h * 0.6f, alpha * 0.6f);
        }
      }
      if (entry != nullptr) {
        gfx->draw_rounded_image(entry->texture, box(cx - w * 0.5f, cy - h * 0.5f, w, h),
                                color{1.0f, 1.0f, 1.0f, alpha * shown}, 7.0f * s);
      }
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
    openxmb::render::rounded_rect_style style;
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

  std::string wallpaper() {
    for (const char* name : {"/background.png", "/background.jpg", "/background.jpeg"}) {
      std::string path = std::string(kDataDir) + name;
      const TextureStore::Entry* entry = textures.get(path, 1920);
      if (entry != nullptr || !textures.failed(path)) return path;
    }
    return {};
  }

  void draw_scene() {
    background_params params;
    params.time_seconds = static_cast<float>(wave_clock);
    params.top = {top[0], top[1], top[2], 1.0f};
    params.bottom = {bottom[0], bottom[1], bottom[2], 1.0f};
    params.night = night;
    const auto light = openxmb::switch_port::effect_colour(bottom);
    params.theme = {light[0], light[1], light[2], 1.0f};
    params.brightness = static_cast<float>(settings.wave_brightness) / 100.0f *
                        smooth(static_cast<float>(time) / 1.2f);
    params.mode = settings.background == 0   ? background_mode::original
                  : settings.background == 1 ? background_mode::wave
                                             : background_mode::monthly;
    params.particles_enabled = settings.particles != 0;
    const bool msaa = scene_msaa.valid();
    render_target& target = msaa ? scene_msaa : scene;
    gfx->set_target(&target);
    gfx->begin_frame(target.width(), target.height(), true, color{0.0f, 0.0f, 0.0f, 1.0f});
    gfx->draw_background(params);
    const auto cover = [&](const std::string& path, float alpha) {
      const TextureStore::Entry* entry = textures.get(path, 1920);
      if (entry == nullptr || alpha <= 0.004f) return;
      const float tw = static_cast<float>(target.width());
      const float th = static_cast<float>(target.height());
      const float iw = static_cast<float>(entry->texture.width());
      const float ih = static_cast<float>(entry->texture.height());
      const float k = std::max(tw / iw, th / ih);
      gfx->draw_image(entry->texture,
                      rect{(tw - iw * k) * 0.5f, (th - ih * k) * 0.5f, iw * k, ih * k},
                      color{1.0f, 1.0f, 1.0f, alpha});
      // Keep white labels readable over bright pictures.
      gfx->draw_rect(rect{0.0f, 0.0f, tw, th}, color{0.0f, 0.0f, 0.0f, 0.38f * alpha});
    };
    if (settings.background == 3) cover(wallpaper(), 1.0f);
    if (!art_shown.empty()) cover(art_shown, art_t * ui_t);
    gfx->end_frame();
    if (msaa) gfx->resolve_target(scene_msaa, scene);

    if (blur_t > 0.01f && blur_a.valid() && blur_b.valid()) {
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
        // Root rows pass behind the category icons on their way up.
        if (root && d < 0.0f && d > -1.0f) shown *= 1.0f - 0.9f * smooth(1.0f - std::abs(d + 0.5f) * 2.4f);
        const float ghost = mix(0.22f, 0.85f, focus);
        const float far = clamp01(relative + 2.0f);  // grandparents disappear
        const float icon_alpha =
            shown * mix(mix(0.62f, 1.0f, focus), ghost, back) * far * clamp01(1.0f - std::max(0.0f, relative));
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
        draw_icon(item.icon, x, y, size, icon_alpha * mix(dim, 1.0f, focus));

        const float label = shown * text_live * mix(0.6f, 1.0f, focus) * dim;
        if (label <= 0.004f) continue;
        const float text_x = spine + (small && !item.icon.art ? 66.0f : kTextX);
        const bool has_value = !item.value.empty();
        const bool beside_status = y > 50.0f && y < 170.0f;  // rows above the categories
        const float right = panel_t > 0.5f ? kPanelX - 30.0f
                            : has_value    ? kValueX - 30.0f
                            : beside_status ? 1316.0f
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
          openxmb::render::rounded_rect_style style;
          style.corner_radius = 12.0f * s;
          style.border_width = 3.0f * s;
          style.border_color = color{1.0f, 1.0f, 1.0f, shown * mix(0.65f, 1.0f, pulse)};
          gfx->draw_rounded_rect(box(x + shift - w * 0.5f, y - h * 0.5f, w, h),
                                 color{1.0f, 1.0f, 1.0f, shown * 0.18f}, style);
        }
        draw_icon(item.icon, x + shift, y, size, shown * (selected ? 1.0f : 0.82f * dim));
        if (item.star) {
          draw_glyph(icon_path("xmb/star"), x + shift + size * 0.5f - 20.0f, y - size * 0.5f + 20.0f,
                     40.0f, shown);
        }
      }
    }
    if (level.items.empty()) return;
    const Item& item = level.items[static_cast<std::size_t>(level.selected)];
    fill(0.0f, 0.0f, 0.0f, 0.0f, {});
    draw_text(kTitle, fit(kTitle, item.title, 1160.0f), 1186.0f + shift, 1006.0f, live * dim,
              Align::center, 1.0f - panel_t);
    draw_text(kSub, fit(kSub, item.sub, 1160.0f), 1186.0f + shift, 1042.0f, live * dim * 0.85f,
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
    openxmb::render::triangle_draw draw;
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
      draw_icon(column.icon, x, mix(kCatY, 281.0f, focus), mix(94.0f, 150.0f, focus), shown);
      draw_text(kCategory, column.label, x, 362.0f,
                alpha * hide * smooth(focus * 2.0f - 1.0f) * (1.0f - drilled) * dim, Align::center);
    }
  }

  // ========================================================== status bar
  void draw_status(float alpha) {
    if (alpha <= 0.004f) return;
    const int style = settings.status_style;
    const float y = 111.0f;
    if (style == 0) {
      openxmb::render::rounded_rect_style frame;
      frame.corner_radius = 4.0f * s;
      frame.border_width = 2.0f * s;
      frame.border_color = color{1.0f, 1.0f, 1.0f, 0.42f * alpha};
      gfx->draw_rounded_rect(box(1336.0f, 83.0f, 640.0f, 56.0f),
                             color{1.0f, 1.0f, 1.0f, 0.05f * alpha}, frame);
    } else if (style == 2) {
      fill(0.0f, 83.0f, 1920.0f, 56.0f, color{1.0f, 1.0f, 1.0f, 0.07f * alpha});
      fill(0.0f, 83.0f, 1920.0f, 2.0f, color{1.0f, 1.0f, 1.0f, 0.22f * alpha});
      fill(0.0f, 137.0f, 1920.0f, 2.0f, color{1.0f, 1.0f, 1.0f, 0.22f * alpha});
      if (!columns.empty()) {
        const Column& column = columns[static_cast<std::size_t>(category)];
        draw_icon(column.icon, 150.0f, y, 50.0f, alpha);
        draw_text(kPanel, column.label, 186.0f, y + 10.0f, alpha);
      }
    }
    // Analogue clock face, then date and time to its left.
    const float cx = 1797.0f;
    openxmb::render::rounded_rect_style ring;
    ring.corner_radius = 16.0f * s;
    ring.border_width = 3.0f * s;
    ring.border_color = color{1.0f, 1.0f, 1.0f, alpha};
    gfx->draw_rounded_rect(box(cx - 16.0f, y - 16.0f, 32.0f, 32.0f), color{0, 0, 0, 0}, ring);
    const auto hand = [&](float turn, float length) {
      const float a = turn * 6.2831853f;
      const float dx = std::sin(a);
      const float dy = -std::cos(a);
      const float w = 1.5f;
      const color white{1.0f, 1.0f, 1.0f, alpha};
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
      openxmb::render::rounded_rect_style shell;
      shell.corner_radius = 4.0f * s;
      shell.border_width = 2.0f * s;
      shell.border_color = color{1.0f, 1.0f, 1.0f, alpha};
      gfx->draw_rounded_rect(box(x - 40.0f, y - 10.0f, 36.0f, 20.0f), color{0, 0, 0, 0}, shell);
      fill(x - 4.0f, y - 4.0f, 3.0f, 8.0f, color{1.0f, 1.0f, 1.0f, alpha});
      const float level = clamp01(static_cast<float>(device.battery) / 100.0f);
      const color charge = device.charging        ? color{0.55f, 1.0f, 0.6f, alpha}
                           : device.battery <= 15 ? color{1.0f, 0.42f, 0.36f, alpha}
                                                  : color{1.0f, 1.0f, 1.0f, alpha};
      fill(x - 36.5f, y - 6.5f, 29.0f * level, 13.0f, charge);
      x -= 62.0f;
    }
    if (device.network == 1) {
      for (int i = 0; i < 3; ++i) {
        const float h = 8.0f + 6.0f * static_cast<float>(i);
        fill(x - 22.0f + 9.0f * static_cast<float>(i), y + 10.0f - h, 6.0f, h,
             color{1.0f, 1.0f, 1.0f, alpha * (i < device.signal ? 1.0f : 0.3f)});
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
    horizontal_gradient(x, 1920.0f, 0.0f, 1080.0f, shade(0.20f), shade(0.34f));
    horizontal_gradient(x, x + 250.0f, 0.0f, 1080.0f, veil(0.26f), veil(0.20f));
    horizontal_gradient(x + 250.0f, x + 420.0f, 0.0f, 1080.0f, veil(0.20f), veil(0.0f));
    fill(x - 2.0f, 0.0f, 2.0f, 1080.0f, color{1.0f, 1.0f, 1.0f, 0.5f * t});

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
      if (option.swatch >= 0) {
        const auto c = openxmb::switch_port::month_gradient(option.swatch, 13.0f).top;
        openxmb::render::rounded_rect_style style;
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
        openxmb::render::rounded_rect_style dot;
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
    for (const float y : {198.0f, 879.0f}) {
      fill(0.0f, y, 1920.0f, 2.0f, color{1.0f, 1.0f, 1.0f, 0.35f * t});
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
    openxmb::render::rounded_rect_style style;
    style.corner_radius = 6.0f * s;
    gfx->draw_rounded_rect(box(x, y - 24.0f, w, 48.0f), color{0.0f, 0.0f, 0.0f, 0.30f * a}, style);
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

    gfx->set_default_target();
    gfx->begin_frame(width, height, true, color{0.0f, 0.0f, 0.0f, 1.0f});
    const rect screen{0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height)};
    if (targets) {
      gfx->draw_target(scene, screen);
      if (blur_t > 0.01f && blur_a.valid()) {
        gfx->draw_target(blur_a, screen, blend_mode::alpha, blur_t);
        gfx->draw_rect(screen, color{0.0f, 0.0f, 0.0f, 0.14f * blur_t});
      }
    }
    const float under = ui_t * (1.0f - smooth(dialog_t));
    draw_cross(under);
    draw_status(under * (1.0f - panel_t));
    draw_panel();
    draw_hint(under);
    draw_dialog();
    draw_viewer();
    if (notice_time > 0.0f) {
      const float a = ui_t * smooth(notice_time / 0.4f) * smooth((2.6f - notice_time) / 0.25f);
      const float w = text_width(kPanel, notice) + 80.0f;
      openxmb::render::rounded_rect_style style;
      style.corner_radius = 8.0f * s;
      gfx->draw_rounded_rect(box(960.0f - w * 0.5f, 40.0f, w, 66.0f),
                             color{0.0f, 0.0f, 0.0f, 0.62f * a}, style);
      draw_text(kPanel, notice, 960.0f, 83.0f, a, Align::center);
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
  d.clock = d.platform.local_time();
  d.device = d.platform.status();
  d.set_size(width, height);
  if (d.style_id(kTitle) < 0) {
    log_line("[xmb] no usable font, cannot start");
    return false;
  }
  d.textures.start(gfx, d.platform);
  d.platform.set_volumes(d.settings.ui_volume, d.settings.music_volume);
  d.configure_art();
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

void Launcher::report_frame_time(double average_ms) {
  Impl& d = *impl_;
  if (d.settings.render_scale != 0 || d.booting) return;
  d.slow_seconds = average_ms > 19.0 ? d.slow_seconds + 1 : 0;
  if (d.slow_seconds < 3 || d.auto_scale <= 0.5f) return;
  d.slow_seconds = 0;
  d.auto_scale -= 0.25f;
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
  if (d.loading() || d.booting || d.textures.busy()) return false;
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
  if (d.viewer_open) out += " viewer=" + std::to_string(d.viewer_index);
  return out;
}

}  // namespace xmb
