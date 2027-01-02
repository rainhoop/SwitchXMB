module;

#include "jukebox.hpp"
#include "launcher/audio.hpp"
#include "launcher/chores.hpp"
#include "launcher/flight.hpp"
#include "launcher/library.hpp"
#include "launcher/moving.hpp"
#include "launcher/music.hpp"
#include "launcher/platform.hpp"
#include "launcher/roms.hpp"
#include "launcher/scene.hpp"
#include "launcher/settings.hpp"
#include "launcher/text.hpp"
#include "launcher/p3t.hpp"
#include "launcher/theme.hpp"
#include "launcher/video.hpp"
#include "launcher/wallpaper_engine.hpp"
#include "log.hpp"
#include "maxmb/content.hpp"
#include "paths.hpp"

#include "image_texture.hpp"

#include <algorithm>
#include <chrono>
#include <array>
#include <atomic>
#include <fstream>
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
#include <numeric>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

module xmb.launcher;

import xmb.render;

#include "launcher/stage.hpp"
#include "launcher/textures.hpp"

namespace xmb {
namespace {

using xmb::render::background_params;
using xmb::render::blend_mode;
using xmb::render::color;
using xmb::render::glass_look;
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

// A part of the layout drawn larger: a point (x, y) of it stands at
// (x * scale + this x, y * scale + this y) of the screen.
struct Lens {
  float scale = 1.0f, x = 0.0f, y = 0.0f;
  float over(float at) const { return at * scale + x; }
  float down(float at) const { return at * scale + y; }
  float left(float at) const { return (at - x) / scale; }  // and back
  float top(float at) const { return (at - y) / scale; }
};
// As on the PSP: the cross further left, the focused row in the middle.
constexpr Lens kLargeCross{1.35f, 470.0f - 1.35f * kSpineX, 540.0f - 1.35f * kRowY};
constexpr Lens kLargePanel{1.35f, 1920.0f - 1.35f * 1920.0f, 1050.0f - 1.35f * 985.0f};
constexpr const char* kVideoTrial = XMB_DATA_DIR "/cache/video_chip.txt";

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
    {1, -0.10f, 0.00f, 0.26f, 0.36f, 1.2f, 0.30f, 0.9f, 1.0f, 0.4f, 0.11f, 0.95f, 1.0f, 0.0f, 2, 0.35f},
}};

enum Style { kTitle, kSub, kCategory, kPanel, kBig, kSmall, kClock, kLockClock, kTime, kStyleCount };
constexpr std::array<int, kStyleCount> kStyleSize{34, 25, 25, 29, 46, 21, 150, 216, 74};

// ------------------------------------------------------------------ model
struct Icon {
  std::string path;
  bool badge = false;  // the PS3 wrench in the corner (settings rows)
  bool art = false;    // full-colour picture drawn as a tile
  float aspect = 1.0f;
  std::optional<std::array<Rgb, 2>> colors = std::nullopt;  // tile without a picture
  std::vector<std::string> samples = {};  // icons shown on the tile (icon sets)
  bool white = false;                     // the samples are plain glyphs to be shaded
  const char* blank = "categories/icon_category_game";  // stands in for a missing picture
  bool film = false;                      // a video: marked with a triangle
  bool fill = false;                      // cut to the shape of the tile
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
  bool live = false;     // the song that plays
  bool running = false;  // the game or app that is suspended
  std::string cover;     // large picture on the right, "" = none
};

enum class Mode { list, grid, cover, shelf };

struct Level {
  std::string id;
  std::vector<Item> items;
  std::function<std::vector<Item>()> rebuild;
  std::string empty;
  std::string status;  // a line above a grid
  Mode mode = Mode::list;
  int across = kGridColumns;     // of a grid
  bool compact = false;          // a list of names only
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

// The controller that is being calibrated, with its dialog open.
struct Calibrating {
  std::string pad;
  float wait = 3.0f;     // before it begins: time to put the controller down
  bool started = false;
  Calibration now;
};

struct Photo {
  std::string path;
  std::string day;  // "2026-12-18"
  bool video = false;
  // Previews of themes
  std::string key = {};    // of the item it stands for, "" = the path
  std::string title = {};
  std::string pick = {};   // what A does with it
  std::string large = {};  // a better picture than `path`, once it is on the card
  std::string url = {};    // where to get it
};

struct Section {
  std::string name;
  std::string icon;
  std::vector<maxmb::content_item> items;
};

// Results handed from the loader thread to the main thread.
struct ThemeScan {
  std::vector<Theme> themes;
  int language = 0;
  bool packed = false;  // there are .p3t files to unpack
};

struct Inbox {
  std::optional<ThemeScan> scan;
  std::mutex mutex;
  std::optional<std::vector<UserInfo>> users;
  std::optional<std::vector<TitleInfo>> titles;
  std::optional<std::vector<HomebrewInfo>> homebrew;
  std::optional<std::vector<Photo>> photos;
  std::optional<MusicIndex> music;
  bool music_done = false;
  std::optional<std::vector<Playlist>> playlists;
  std::optional<std::vector<Section>> sections;
  std::optional<RomScan> roms;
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

// The console keeps screenshots and videos as YYYY/MM/DD/<time>-<game>.jpg or
// .mp4, both on the SD card and in its own memory. Newest first.
std::vector<Photo> scan_album(std::vector<std::string> roots) {
  std::vector<Photo> out;
  // Some games save their own pictures to Extra/<game>/, with the same folders inside.
  for (std::size_t i = 0, count = roots.size(); i < count; ++i) {
    const std::string extra = roots[i] + "/Extra";
    for (const DirEntry& game : list_directory(extra)) {
      if (game.directory) roots.push_back(extra + "/" + game.name);
    }
  }
  for (const std::string& root : roots) {
    const std::size_t before = out.size();
    for (const DirEntry& year : list_directory(root.ends_with(':') ? root + "/" : root)) {
      if (!year.directory || year.name.size() != 4) continue;
      for (const DirEntry& month : list_directory(root + "/" + year.name)) {
        if (!month.directory) continue;
        const std::string month_path = root + "/" + year.name + "/" + month.name;
        for (const DirEntry& day : list_directory(month_path)) {
          if (!day.directory) continue;
          for (const DirEntry& file : list_directory(month_path + "/" + day.name)) {
            const std::string ext = lower_extension(file.name);
            if (file.directory || (ext != ".jpg" && ext != ".mp4")) continue;
            out.push_back({month_path + "/" + day.name + "/" + file.name,
                           year.name + "-" + month.name + "-" + day.name, ext == ".mp4"});
          }
        }
      }
    }
    log_line("[xmb] album in %s: %d files", root.c_str(), static_cast<int>(out.size() - before));
  }
  const auto name = [](const Photo& one) { return std::string_view(one.path).substr(one.path.rfind('/') + 1); };
  std::stable_sort(out.begin(), out.end(), [&](const Photo& a, const Photo& b) { return name(a) > name(b); });
  return out;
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

// No game at all, 0, stands for the startup screen.
std::string title_folder_of(std::uint64_t id) {
  if (id == 0) return kStartupDir;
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
std::string find_startup() {
  for (const char* name : {"/picked_video.mp4", "/video.mp4"}) {
    if (std::string path = std::string(kStartupDir) + name; file_exists(path)) return path;
  }
  return {};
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
  return kind == ArtKind::icon ? "icon" : kind == ArtKind::video || kind == ArtKind::startup ? "video" : "background";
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
  Lens lens;       // what is drawn now
  // Everything until the end of the block is drawn through `look`. The letters
  // are made in that size, not stretched.
  struct Magnify {
    Impl& d;
    Magnify(Impl& impl, const Lens& look) : d(impl) {
      if (look.scale == 1.0f) return;
      d.lens = look;
      d.s *= look.scale;
      d.select_styles();
      d.rest();
    }
    ~Magnify() {
      if (d.lens.scale == 1.0f) return;
      d.lens = {};
      d.s = static_cast<float>(d.height) / 1080.0f;
      d.select_styles();
      d.rest();
    }
    Magnify(const Magnify&) = delete;
    Magnify& operator=(const Magnify&) = delete;
  };
  void rest() {
    const float unit = s / lens.scale;
    gfx->set_motion({1.0f, std::round(lens.x * unit), std::round(lens.y * unit), 1.0f});
  }
  Lens cross_lens() const { return settings.menu_scale != 0 ? kLargeCross : Lens{}; }
  Lens panel_lens() const { return settings.menu_scale != 0 ? kLargePanel : Lens{}; }
  float panel_left() const { return panel_lens().over(kPanelX); }  // on the screen

  // ------------------------------------------------------------- content
  std::vector<UserInfo> users;
  std::vector<TitleInfo> titles;
  std::vector<HomebrewInfo> homebrew;
  std::map<std::string, std::int64_t> app_starts;
  std::vector<Photo> photos;
  MusicIndex music;
  std::unordered_map<std::string, int> song_at;  // path -> place in music.songs
  std::vector<Playlist> playlists;
  std::unordered_set<std::string> favourites;    // paths
  bool music_started = false;
  bool music_ready = false;
  std::thread music_loader;
  std::atomic<bool> music_halt{false};
  std::vector<Section> sections;
  RomScan rom_scan;  // games of older consoles
  std::unordered_map<std::uint64_t, std::size_t> rom_at;  // place in rom_scan.roms
  std::thread rom_loader;
  bool roms_started = false;
  bool roms_ready = false;
  bool covers_due = false;  // of what was found
  std::atomic<bool> roms_stop{false};
  std::unordered_map<std::uint64_t, std::string> own_icons;
  bool photos_ready = false;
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
  bool placed = false;  // the row the menu opens on has been chosen
  bool steered = false;  // a button moved the cursor before that

  std::vector<Panel> panels;
  std::optional<Panel> closing_panel;
  float panel_t = 0.0f;
  float panel_slide = 0.0f;
  float panel_scroll = 0.0f;
  float panel_glow = 1.0f;

  std::optional<Dialog> dialog;
  bool dialog_open = false;
  std::optional<Calibrating> calibrating;
  float dialog_t = 0.0f;

  std::vector<Photo> viewer;
  int viewer_index = 0;
  bool viewer_open = false;
  float viewer_t = 0.0f;
  float viewer_idle = 0.0f;   // seconds since the last button
  int viewer_named = -1;      // the shot the two labels belong to
  std::string viewer_title;
  std::optional<std::string> viewer_file;  // of the picture in full size, "" = there is none yet
  std::string viewer_place;

  // The music player
  AudioPlayer audio;
  std::string playing;        // path of the current song, "" = the player is off
  std::vector<Song> queue;
  std::vector<int> order;     // how the queue is played
  int order_at = 0;
  bool paused = false;
  bool held = false;          // silent while a film is watched
  bool kept_awake = false;
  int failures = 0;           // songs in a row that did not open
  bool player_open = false;
  float player_t = 0.0f;
  Song player_song;           // stays while the screen fades out
  Icon player_blank;
  std::string player_line;
  std::string player_album;
  std::string player_place;
  std::string player_next;
  std::string music_query;
  std::mt19937 dice{std::random_device{}()};

  std::string notice;
  float notice_time = 0.0f;

  double time = 0.0;
  float boot = 0.0f;  // seconds since start while the boot screen is up
  bool booting = false;
  std::string startup_film;
  bool film_boot = false;    // it plays, or its last picture fades into the menu
  float ui_t = 0.0f;
  float focus_time = 0.0f;  // seconds since the selection last moved
  std::uint64_t focus_id = 0;
  bool focus_done = false;  // artwork and music of the focused game are chosen
  // What the card has for the focused game.
  struct Found {
    int ticket = 0;
    bool art_known = false;
    std::string art, film, music;
  };
  int focus_ticket = 0;  // of the last question to the card
  std::mutex found_mutex;
  std::optional<Found> found;
  std::atomic<bool> save_failed{false};
  float blur_t = 0.0f;
  float cover_t = 0.0f;
  bool exit = false;

  std::function<void()> pending_launch;  // runs once the screen is black
  float launch_t = 0.0f;
  // The menu on its way into a game or back, see flight.hpp.
  flight::Show show;
  bool show_waits = false;    // for the list of games, a moment
  bool show_hurries = false;  // a button was pressed
  bool show_centred = false;  // kTrains: the chosen row goes to the middle or comes from there
  float show_waited = 0.0f;
  int show_kind = 0;          // the setting it was prepared for
  std::uint64_t show_id = 0;  // the game it came from
  std::string show_name;
  Icon show_icon;
  bool launched = false;
  std::uint64_t running_shown = 0;  // the suspended game the lists know about
  bool home_checked = false;        // the failure of the last request was shown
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
  MovingReader moving;         // moving background of the theme
  int moving_refused = 0;      // uploads without memory
  texture moving_now;
  texture moving_next;
  int moving_at = -1;          // picture in moving_now
  int moving_after = -1;
  SceneStage stage;            // or its 3D scene
  double stage_time = 0.0;
  double front_wait = 0.0;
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
  // The names of full-screen pictures in the store, kept to make them once.
  struct ScreenKey {
    std::string path, key;
    const std::string& of(const std::string& wanted) {
      if (wanted != path) {
        path = wanted;
        key = wanted.empty() ? wanted : wanted + std::string(TextureStore::kScreen);
      }
      return key;
    }
  };
  ScreenKey wallpaper_key, art_key, art_next_key;
  std::string wallpaper_asked;  // the settings wallpaper_now was found for
  int wallpaper_choice = -1;
  std::string big_path;       // large cover on the right
  float big_t = 0.0f;

  VideoPlayer video;
  VideoPlayer::Frame video_frame;
  std::string video_path;     // wanted film, "" = none
  bool video_ready = false;   // a picture of it has been uploaded
  float video_t = 0.0f;
  // A film as the background of the menu, over its own first picture.
  VideoPlayer wall;
  float wall_width = 0.0f, wall_height = 0.0f;  // of the film, 0 = nothing shown yet
  std::string wall_path;      // what the textures hold
  double wall_at = 0.0;       // goes on from there
  float wall_t = 0.0f;
  float wall_idle = 0.0f;     // since it was last needed
  bool wall_bad = false;
  float wall_rest = 0.0f;     // seconds until it may try again
  // A wallpaper is looked at, and a scene put together, on a thread of its own.
  struct Fitting {
    std::string key, path, problem;
  } fitting;
  Chores chores;
  std::thread fitter;
  std::atomic<bool> fitted_up{false};
  bool fitting_now = false;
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
    std::vector<std::string> games;  // similar names, offered when the right game was not found
    bool searching = false;
    int page = 1;          // startup films come in pages
    bool more = false;
  };
  std::optional<Picker> picker;
  struct Trophies {
    TrophyPage games;
    TrophyPage game;  // the one that is open
    std::string name;
    bool games_due = true;  // not answered yet
    bool game_due = false;
    std::vector<TrophyRow> news;  // to be shown one after another
    float news_time = 0.0f;       // of the first one, 0 = not begun
    float ask_in = 2.0f;          // seconds until the new ones are asked for, < 0 = done
    int tries = 0;
    float seen_for = 0.0f;  // how long the cursor stands on the column
    bool check = false;     // the account was typed just now: say whether it is accepted
  } trophies;
  struct Fetch {
    std::uint64_t id = 0;
    ArtKind kind = ArtKind::icon;
  };
  std::optional<Fetch> fetch;

  // The catalogue of PS3 themes on themezer.net
  struct Catalogue {
    ThemeQuery query;
    std::vector<ArtItem> found;
    int total = 0;
    bool searching = false;
    bool ended = false;    // the last page is here
  };
  std::optional<Catalogue> catalogue;
  struct ThemeFetch {
    std::string id, name, author;
    bool stopped = false;
  };
  std::optional<ThemeFetch> theme_fetch;
  std::string preview_fetch;                // a large preview on its way: its file without the ending
  std::set<std::string> previews;           // asked for while the viewer was open
  std::function<void()> after_preview;      // the choice made meanwhile
  std::optional<ThemeFetch> theme_arrived;  // waits to be unpacked

  std::tm clock{};
  DeviceStatus device;
  float status_timer = 0.0f;

  // ---------------------------------------------------------- GL objects
  render_target scene;
  render_target scene_msaa;
  render_target scene_band;  // a resolved strip, while there is no memory for the whole
  int smooth_tries = 0;
  double smooth_wait = 0.0;
  render_target scene_raw;  // resolved, its edges not smoothed yet
  render_target blur_a;
  render_target blur_b;
  render_target front;      // the menu so far, behind windows of glass
  render_target front_a;    // blurred
  render_target front_b;
  float scene_scale = 0.0f;
  bool scene_aa = false;
  float auto_scale = 1.0f;  // of the waves
  int slow_seconds = 0;
  int calm_seconds = 0;
  bool raised = false;      // the size went up again once
  bool keep_scale = false;  // and had to come down: no more attempts

  std::string app_shown;      // like running_shown
  bool closing = false;       // the suspended game was asked to close
  float closing_time = 0.0f;
  std::function<void()> after_close;
  bool music_asked = false;   // the service plays our music: give it back
  bool music_taken = false;
  // Lists of the console and the state of the HOME menu replacement, read on a
  // thread of their own: the rows appear when they are there.
  std::array<std::vector<SystemEntry>, kSystemLists> lists;
  std::array<bool, kSystemLists> lists_known{};
  std::array<bool, kSystemLists> lists_wanted{};
  std::array<bool, kSystemLists> lists_being_read{};
  float wifi_wait = 0.0f;
  std::array<std::optional<std::vector<SystemEntry>>, kSystemLists> lists_read;  // the thread's
  std::optional<home::InstallState> home_state;
  std::optional<home::InstallState> home_state_read;
  bool home_state_wanted = false;  // reads many megabytes: only when somebody looks
  bool was_at_home = false;
  std::thread asker;
  bool asking = false;
  std::atomic<bool> asked{false};
  float bluetooth_wait = 0.0f;
  bool was_looking = false;
  bool headphones_searching = false;
  float headphones_time = 0.0f;
  std::string zone_group;     // "Europe"

  std::optional<HomebrewInfo> update_found;  // a newer SwitchXMB on the card
  bool release_asked = false;  // the check of the day
  bool release_wanted = false; // install it once it is here
  double release_look = 0.0;
  UpdateStatus release_shown;
  bool update_asked = false;
  bool updated = false;       // the first start of this version
  bool update_told = false;

  bool locked = false;
  bool lock_resumes = false;  // unlocking returns to the game
  bool lock_touched = false;
  std::optional<HomeOptions> home_told;  // the service knows this much
  // Music with the screen off.
  bool dark = false;
  bool dark_by_hand = false;       // from the menu: any button lights it
  bool dark_ends = false;          // asked the console to sleep
  float dark_for = 0.0f;
  float dark_silent = 0.0f;
  std::uint32_t power_keys = 0;
  float lock_t = 0.0f;
  float idle = 0.0f;          // seconds without a button
  float idle_check = 0.0f;
  float lock_in = 0.0f;       // how far its parts have come in
  float dark_t = 0.0f;        // black before and after sleep

  std::array<std::array<int, kStyleCount>, 4> style_ids{};
  std::array<int, 4> style_heights{};  // two screens, each in the usual and the large size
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
  // Russian and English sit next to each other, the rest is looked up by the
  // English text (text.hpp).
  static const char* L(const char* ru, const char* en) { return tr(ru, en); }
  static std::string S(const char* ru, const char* en) { return tr(ru, en); }

  void apply_language() {
    set_language(settings.language == 0 ? platform.language() : settings.language);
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
      for (Column& column : columns) {
        if (column.id == "game" && !steered) focus_all_games(column.level);
      }
      // An app is in a list that comes later.
      placed = steered || app_listed();
      if (placed && !steered) focus_running();
    }
  }

  // Back from a game or an app the cursor stands on it, in its folder too.
  void focus_running() {
    if (!stack.empty() || running() == 0) return;
    const std::string app = running_row();
    const Rom* rom = running_rom();
    const std::string home = rom != nullptr ? rom_column(rom->system) : app.empty() ? "game" : "apps";
    const auto choose = [&](Level& level) {
      for (std::size_t i = 0; i < level.items.size(); ++i) {
        if (app.empty() ? level.items[i].title_id != running() : level.items[i].key != app) continue;
        level.selected = static_cast<int>(i);
        level.position = static_cast<float>(i);
        level.row = static_cast<float>(level.selected / level.across);
        return true;
      }
      return false;
    };
    for (std::size_t i = 0; i < columns.size(); ++i) {
      if (columns[i].id != home) continue;
      Level& level = columns[i].level;
      if (!choose(level)) {
        const std::string folder = app.empty() ? library.folder_of(running()) : std::string{};
        const auto row = std::find_if(level.items.begin(), level.items.end(),
                                      [&](const Item& item) { return !folder.empty() && item.key == "folder:" + folder; });
        if (row == level.items.end()) return;
        Level inside = row->open();
        if (!choose(inside)) return;
        level.selected = static_cast<int>(row - level.items.begin());
        level.position = static_cast<float>(level.selected);
        open_level(std::move(inside));
        depth = 1.0f;
      }
      category = static_cast<int>(i);
      category_position = static_cast<float>(i);
      moved();
      return;
    }
  }

  // The menu opens on "All games".
  static void focus_all_games(Level& level) {
    for (std::size_t i = 0; i < level.items.size(); ++i) {
      if (level.items[i].key != "all") continue;
      level.selected = static_cast<int>(i);
      level.position = static_cast<float>(i);
      return;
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
    level.row = static_cast<float>(level.selected / level.across);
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
      try {
        auto users_found = platform.load_users();
        post(inbox.users, std::move(users_found));
        post(inbox.icons, scan_icons());
        post(inbox.titles, platform.load_titles(user));
        const bool app_first = !platform.home().app.empty();  // the cursor waits for it
        if (app_first) post(inbox.homebrew, platform.load_homebrew());
        std::vector<Photo> shots = scan_album(platform.album_folders());
        const auto films = std::count_if(shots.begin(), shots.end(), [](const Photo& one) { return one.video; });
        log_line("[xmb] album: %d pictures, %d films", static_cast<int>(shots.size()) - static_cast<int>(films),
                 static_cast<int>(films));
        post(inbox.photos, std::move(shots));
        if (!app_first) post(inbox.homebrew, platform.load_homebrew());
        post(inbox.sections, scan_sections());
      } catch (const std::bad_alloc&) {
        log_line("[xmb] no memory for the lists of the menu");
      }
      const std::lock_guard lock(loader_mutex);
      loader_running = false;
    });
  }

  // Reading the tags of a large collection for the first time takes a while,
  // so it does not hold up the games.
  void start_music() {
    if (music_started || settings.show_music == 0) return;
    music_started = true;
    music_loader = std::thread([this] {
      platform.prepare_worker();
      try {
        const std::vector<std::string> folders{kMusicDir, "sdmc:/music"};
        post(inbox.playlists, load_playlists(folders));
        MusicIndex all = scan_music(folders, music_halt, [this](MusicIndex part) { post(inbox.music, std::move(part)); });
        const std::lock_guard lock(inbox.mutex);
        inbox.music = std::move(all);
      } catch (const std::bad_alloc&) {
        log_line("[music] no memory for the collection");
      }
      const std::lock_guard lock(inbox.mutex);
      inbox.music_done = true;
    });
  }

  // Only for those who switched the tabs on.
  // Asks for the covers that are neither on the card nor chosen by the user.
  void ask_covers() {
    if (settings.rom_tabs == 0 || settings.rom_covers == 0 || !roms_ready || !rom_scan.complete) return;
    std::vector<CoverWanted> wanted;
    for (const Rom& rom : rom_scan.roms) {
      if (!rom.cover.empty() || own_icons.contains(rom.id) || rom_scan.no_cover.contains(rom.id)) continue;
      std::string file = rom.path.substr(rom.path.rfind('/') + 1);
      file.resize(std::min(file.rfind('.'), file.size()));
      if ((file.size() == 5 && (file[0] == 'E' || file[0] == 'e')) || rom.path.ends_with(".rpx")) file = rom.name;  // EBOOT.PBP
      wanted.push_back({rom.id, std::move(file), rom_systems()[static_cast<std::size_t>(rom.system)].thumbnails});
    }
    platform.cover_request(std::move(wanted));
  }
  void take_covers() {
    if (covers_due && titles_ready) {  // the covers the user chose are known by then
      covers_due = false;
      ask_covers();
    }
    std::uint64_t id = 0;
    std::string path;
    bool came = false;
    while (platform.cover_poll(id, path)) {
      const auto at = rom_at.find(id);
      if (at == rom_at.end()) continue;
      rom_scan.roms[at->second].cover = path;
      came = true;
    }
    if (came) refresh();
  }

  // The whole card is searched the first time and when asked to: `again`.
  void start_roms(bool again = false) {
    if (roms_started || settings.rom_tabs == 0) return;
    roms_started = true;
    if (rom_loader.joinable()) rom_loader.join();
    rom_loader = std::thread([this, again] {
      platform.prepare_worker();
      RomScan all;
      try {
        make_rom_folders(kRomDir);
        if (again) std::remove((std::string(kBoxDir) + "/none.txt").c_str());
        std::vector<std::string> places;
        bool searched = false;
        if (std::ifstream file(kRomPlaces); file) {
          searched = true;
          for (std::string line; std::getline(file, line);) {
            if (!line.empty()) places.push_back(line);
          }
        }
        all = scan_roms(kRomDir, kRetroArchDir, places, kTicoDir);
        add_saved_covers(all, kBoxDir);
        if (again || !searched) {
          all.complete = false;
          post(inbox.roms, std::move(all));
          places = find_rom_places("sdmc:", kRomDir, roms_stop);
          if (roms_stop) return;  // the next start looks again
          std::ofstream file(kRomPlaces, std::ios::trunc);
          for (const std::string& place : places) file << place << '\n';
          file.close();
          all = scan_roms(kRomDir, kRetroArchDir, places, kTicoDir);
          add_saved_covers(all, kBoxDir);
        }
      } catch (const std::bad_alloc&) {
        log_line("[xmb] no memory for the roms");
      }
      post(inbox.roms, std::move(all));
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

  // -------------------------------------------------- lists of the console
  static std::size_t slot(SystemList list) { return static_cast<std::size_t>(list); }
  void ask(SystemList list) { lists_wanted[slot(list)] = true; }
  // The rows of a list that is read when somebody opens it.
  const std::vector<SystemEntry>& entries(SystemList list) {
    if (!lists_known[slot(list)]) ask(list);
    return lists[slot(list)];
  }

  bool in_level(std::string_view id) const {
    return std::any_of(stack.begin(), stack.end(), [id](const Level& level) { return level.id == id; });
  }

  void update_lists(float dt) {
    const bool at_home = in_level("home");  // looked at again whenever it is opened
    if (at_home && !was_at_home) home_state_wanted = true;
    was_at_home = at_home;
    if (in_level("bluetooth") || in_level("bt-search") || in_level("pads")) {  // things come and go by themselves
      bluetooth_wait -= dt;
      if (bluetooth_wait <= 0.0f) {
        bluetooth_wait = 1.5f;
        ask(in_level("pads") ? SystemList::pads : SystemList::headphones);
      }
    } else {
      bluetooth_wait = 0.0f;
    }
    if (in_level("wifi")) {
      wifi_wait -= dt;
      if (wifi_wait <= 0.0f) {
        wifi_wait = kWifiPause;
        ask(SystemList::nearby);
        refresh();
      }
    } else {
      wifi_wait = 0.0f;
    }
    // Opening the search starts it, leaving stops it.
    const bool looking = in_level("bt-search");
    if (looking && !was_looking) start_search();
    was_looking = looking;
    if (headphones_searching) {
      headphones_time += dt;
      if (headphones_time > 60.0f || !looking) stop_search();
    }
    if (asking) {
      if (!asked) return;
      asker.join();
      asking = false;
      bool changed = lists_being_read[slot(SystemList::nearby)];  // "Searching…" ends
      for (std::size_t i = 0; i < kSystemLists; ++i) {
        if (!lists_read[i]) continue;
        changed = changed || !lists_known[i] || lists[i] != *lists_read[i];
        lists[i] = std::move(*lists_read[i]);
        lists_known[i] = true;
        lists_read[i].reset();
      }
      if (home_state_read) {
        changed = changed || home_state != home_state_read;
        home_state = std::exchange(home_state_read, std::nullopt);
      }
      if (changed) refresh();
    }
    // The games come first: both read the card.
    const bool state = home_state_wanted && (!loading() || in_level("home"));
    const auto wanted = lists_wanted;
    lists_being_read = wanted;
    if (!state && std::none_of(wanted.begin(), wanted.end(), [](bool one) { return one; })) return;
    if (state) home_state_wanted = false;
    lists_wanted = {};
    asking = true;
    asked = false;
    asker = std::thread([this, wanted, state] {
      platform.prepare_worker();
      try {
        for (std::size_t i = 0; i < kSystemLists; ++i) {
          if (wanted[i]) lists_read[i] = platform.system_list(static_cast<SystemList>(i));
        }
        if (state) home_state_read = platform.home_install_state();
      } catch (const std::bad_alloc&) {
        log_line("[xmb] no memory for a list of the console");
      }
      asked = true;
    });
  }

  // Does something with an entry and reads the list again.
  bool command(SystemCommand what, const std::string& id, SystemList list) {
    const std::string error = platform.system_do(what, id);
    ask(list);
    if (error.empty()) return true;
    message(S("Консоль отказала", "The console refused"), S("Код ошибки: ", "Error code: ") + error);
    return false;
  }

  void start_search() {
    if (!command(SystemCommand::headphones_search, {}, SystemList::headphones)) return;
    headphones_searching = true;
    headphones_time = 0.0f;
    refresh();
  }

  void stop_search() {
    headphones_searching = false;
    (void)platform.system_do(SystemCommand::headphones_stop, {});
    refresh();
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
      if (take(inbox.homebrew, homebrew)) {
        homebrew_ready = true;
        find_update();
      }
      if (take(inbox.photos, photos)) photos_ready = true;
      if (take(inbox.playlists, playlists)) find_favourites();
      if (take(inbox.music, music)) {
        music_ready = inbox.music_done;
        song_at.clear();
        for (std::size_t i = 0; i < music.songs.size(); ++i) song_at[music.songs[i].path] = static_cast<int>(i);
      }
      take(inbox.sections, sections);
      if (take(inbox.roms, rom_scan)) {
        roms_ready = covers_due = true;
        rom_at.clear();
        for (std::size_t i = 0; i < rom_scan.roms.size(); ++i) rom_at[rom_scan.roms[i].id] = i;
      }
      std::swap(scan, inbox.scan);
    }
    if (scan) {
      scanning = false;
      if (scan->language == language()) {
        changed = changed || !themes_known || scan->themes.size() != known_themes.size();
        known_themes = std::move(scan->themes);
        files_seen.clear();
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
    const Plural form = plural(n);
    // English has no second form: that key is only for the translations.
    std::snprintf(text, sizeof(text), form == Plural::one   ? L("%zu игра", "%zu title")
                                      : form == Plural::few ? L("%zu игры", "%zu titles (few)")
                                                            : L("%zu игр", "%zu titles"), n);
    return text;
  }

  // ============================================================= actions
  // ------------------------------------------------------- suspended game
  bool serves() const { return platform.home().active && !platform.home().old_service; }
  // A game that was told to close is gone for the menu at once, though it may
  // still be saving for a second or two.
  std::uint64_t running() const { return closing ? 0 : platform.home().running; }
  const std::string& running_app() const {
    static const std::string none;
    return closing ? none : platform.home().app;
  }
  std::uint64_t running_game() const { return running_app().empty() ? running() : 0; }
  // Of an emulator with a file the service tells "app.nro\nfile", as much as fits.
  static std::string app_key(const std::string& app, const std::string& file) {
    return with_file(app, file).substr(0, sizeof(home::Status::app) - 1);
  }
  const Rom* find_rom(std::uint64_t id) const {
    const auto at = rom_at.find(id);
    return at != rom_at.end() ? &rom_scan.roms[at->second] : nullptr;
  }
  const Rom* running_rom() const {
    const std::string& app = running_app();
    const std::size_t line = app.find('\n');
    if (line == std::string::npos) return nullptr;
    const auto bare = [](std::string_view path) { return path.starts_with("sdmc:") ? path.substr(5) : path; };
    const std::string_view file = bare(std::string_view(app).substr(line + 1));
    const bool cut = app.size() == sizeof(home::Status::app) - 1;
    for (const Rom& rom : rom_scan.roms) {
      if (cut ? bare(rom.path).starts_with(file) : bare(rom.path) == file) return &rom;
    }
    return nullptr;
  }
  static std::string rom_key(std::uint64_t id) {
    char text[32];
    std::snprintf(text, sizeof(text), "rom:%016llx", static_cast<unsigned long long>(id));
    return text;
  }
  static std::string rom_column(int system) { return std::string("roms-") + rom_systems()[static_cast<std::size_t>(system)].id; }
  // The row of what runs in place of a game, "" = nothing does.
  std::string running_row() const {
    if (running_app().empty()) return {};
    if (const Rom* rom = running_rom()) return rom_key(rom->id);
    return "app:" + running_app().substr(0, running_app().find('\n'));
  }
  bool app_listed() const {
    if (running_app().empty()) return true;
    const bool file = running_app().find('\n') != std::string::npos && settings.rom_tabs != 0;
    return homebrew_ready && (!file || roms_ready);
  }
  std::string running_name() const {
    const HomeMenu& now = platform.home();
    if (const Rom* rom = running_rom()) return rom->name;
    if (!now.app.empty()) return app_name(now.app.substr(0, now.app.find('\n')));
    const TitleInfo* title = find_title(now.running);
    return title != nullptr ? title->name : std::string("?");
  }
  std::string app_name(const std::string& path) const {
    for (const HomebrewInfo& app : homebrew) {
      if (app.path == path) return app.name;
    }
    return path.substr(path.rfind('/') + 1);
  }
  // The menu stays alive while the game closes; `then` runs when it is gone.
  void close_running(std::function<void()> then = {}) {
    after_close = std::move(then);
    closing = true;
    closing_time = 0.0f;
    platform.close_title();
  }
  void update_closing(float dt) {
    if (!closing) return;
    closing_time += dt;
    if (platform.home().running == 0) {
      closing = false;
      notice_time = std::min(notice_time, 0.3f);
      const std::function<void()> act = std::exchange(after_close, {});
      if (act) act();
    } else if (closing_time > 15.0f) {  // the service gives up long before
      closing = false;
      after_close = {};
      show_notice(S("Не удалось закрыть: ", "Could not close: ") + running_name());
    } else if (after_close && notice_time < 1.0f) {  // something waits for it
      show_notice(S("Закрывается: ", "Closing: ") + running_name());
    }
  }
  void ask_close(std::string yes, std::function<void()> then) {
    confirm((platform.home().app.empty() ? S("Сейчас приостановлена игра «", "A game is suspended: \"")
                                         : S("Сейчас приостановлено приложение «", "An app is suspended: \"")) +
                running_name() +
                S("». Закрыть? Несохранённое будет потеряно.", "\". Close it? Unsaved progress will be lost."),
            std::move(yes), [this, then = std::move(then)] { close_running(then); });
  }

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
    // The console does not open its window of the profiles while a game is
    // suspended: 2345-0048 every time, and never without one (logs of 1.15.7 and 1.15.8).
    const auto after_game = [&] {
      std::function<void()> again = [this, action, argument] {
        run_action(action, argument);
        start_loader();
      };
      if (closing) return start_after_close(std::move(again));
      ask_close(S("Закрыть и продолжить", "Close and continue"), std::move(again));
    };
    const bool game = serves() && platform.home().running != 0;
    if (game && action == SystemAction::create_user) return after_game();
    const std::string error = platform.run(action, argument);
    if (error == kCancelled) return;
    if (game && action == SystemAction::edit_user_icon && error == "2345-0048") return after_game();
    if (!error.empty()) {
      std::string hint = S("Код ошибки: ", "Error code: ") + error;
      if (!platform.application_mode() && !platform.home().active) {
        hint += S("\nСейчас SwitchXMB запущен в режиме апплета. Запустите его, "
                  "удерживая R при старте любой игры: так доступны все функции.",
                  "\nSwitchXMB is running in applet mode. Hold R while starting any "
                  "game to run it with full access.");
      }
      message(S("Не удалось выполнить действие", "The action failed"), hint);
    }
  }

  void begin_launch(std::function<void()> act) {
    close_panels();
    show = {settings.launch_motion, false, 0.0f};
    show_id = 0;
    show_centred = true;
    const Item* item = focused();
    show_name = item != nullptr ? item->title : std::string{};
    platform.play(show.on() ? Sound::leave : Sound::launch);
    pending_launch = std::move(act);
  }

  // ------------------------------------------------- the way back from it
  void load_way() {
    static constexpr std::array<const char*, flight::kKinds> kNames{"", "past", "line", "tunnel", "cascade", "trains"};
    show_kind = settings.launch_motion;
    platform.load_way(kNames[static_cast<std::size_t>(show_kind)]);
  }
  void come_back() {
    if (settings.launch_motion == 0) return;
    show = {settings.launch_motion, true, 0.0f};
    show_waits = true;
    show_hurries = false;
    show_waited = 0.0f;
    show_id = 0;
    show_name.clear();
    ui_t = 1.0f;
  }
  // The new choice in the settings shows itself.
  void try_way() {
    come_back();
    if (!show.on()) return;
    show_waits = false;
    show_centred = true;
    if (const Item* item = focused()) show_name = item->title;
    platform.play(Sound::arrive);
  }
  // The game that is suspended, or else what was started last.
  void find_left() {
    if (running() != 0) {
      show_id = running_game();
      show_name = running_name();
    } else {
      const TitleInfo* last = nullptr;
      for (const TitleInfo& title : titles) {
        if (title.last_played > 0 && (last == nullptr || title.last_played > last->last_played)) last = &title;
      }
      const bool app = last != nullptr && std::any_of(app_starts.begin(), app_starts.end(), [&](const auto& one) {
        return one.second > static_cast<std::int64_t>(last->last_played);
      });
      if (last != nullptr && !app) {
        show_id = last->id;
        show_name = last->name;
      }
    }
    show_centred = false;
    if (show_id == 0) {
      const Item* item = focused();
      show_centred = item != nullptr && !running_app().empty() && item->key == running_row();
      return;
    }
    show_icon = title_icon(show_id);
    for (const Item& item : active().items) show_centred = show_centred || item.title_id == show_id;
  }
  void update_show(float dt) {
    if (!show.on() || !show.home) return;
    if (show_waits) {
      show_waited += dt;
      if ((!titles_ready || !app_listed()) && show_waited < 0.6f) return;
      if (show_name.empty()) find_left();
      // The game stands in the middle from the start: its picture comes first.
      if (show.kind == flight::kTrains && show_id != 0 && show_waited < 0.6f &&
          textures.get(show_icon.path, 512) == nullptr && !textures.failed(show_icon.path)) {
        return;
      }
      show_waits = false;
      platform.play(Sound::arrive);
      return;
    }
    show.t += show_hurries ? dt * 4.0f : dt;
    if (show.t >= show.length()) show = {};
  }

  void launch_title(std::uint64_t id) {
    if (closing) return start_after_close([this, id] { launch_title(id); });
    if (running_game() == id && id != 0) return resume_title();
    if (running() != 0) {
      return ask_close(S("Закрыть и запустить", "Close and start"), [this, id] { start_title(id); });
    }
    start_title(id);
  }

  // Chosen while the last game is still closing: starts when that is done.
  void start_after_close(std::function<void()> act) {
    after_close = std::move(act);
    notice_time = 0.0f;
  }

  void resume_title() {
    if (closing) return;
    begin_launch([this] {
      platform.resume_title();
      launched = true;
      launched_time = 0.0f;
    });
  }

  void start_title(std::uint64_t id) {
    begin_launch([this, id] {
      const std::string error = platform.launch_title(id, settings.active_user);
      if (error == kCancelled) return;
      if (error.empty()) {
        // The system now closes this app and starts the game. Stay on the
        // black screen until it does; leave on our own if it never asks.
        launched = true;
        launched_time = 0.0f;
        return;
      }
      std::string text = S("Код ошибки: ", "Error code: ") + error + "\n";
      text += platform.application_mode() || platform.home().active
                  ? S("Проверьте, что картридж вставлен, а игра не повреждена.",
                      "Check that the game card is inserted and the game is not corrupted.")
                  : S("Запустите SwitchXMB через удержание R при старте любой игры: "
                      "в режиме апплета запуск игр может быть запрещён.",
                      "Start SwitchXMB by holding R while launching any game: applet "
                      "mode may not be allowed to start games.");
      message(S("Не удалось запустить игру", "The game could not be started"), text);
    });
  }

  // The installed game whose place homebrew takes to get its memory: the
  // chosen one, else the one nobody has played for the longest time.
  std::uint64_t homebrew_host() const {
    if (!serves() || settings.homebrew_memory == 0) return 0;
    const std::uint64_t wanted = std::strtoull(settings.homebrew_title.c_str(), nullptr, 16);
    if (wanted != 0 && find_title(wanted) != nullptr) return wanted;
    std::vector<const TitleInfo*> all;
    for (const TitleInfo& title : titles) all.push_back(&title);
    std::sort(all.begin(), all.end(), [](const TitleInfo* a, const TitleInfo* b) {
      return a->last_played != b->last_played ? a->last_played < b->last_played : a->id < b->id;
    });
    // A game on a card or an archived one takes no space and may not start.
    for (const TitleInfo* title : all) {
      if (platform.title_size(title->id) > 0) return title->id;
    }
    return 0;
  }

  // `file`: what the app opens, "" = nothing.
  void launch_homebrew(const std::string& path, const std::string& file = {}) {
    if (closing) return start_after_close([this, path, file] { launch_homebrew(path, file); });
    const std::uint64_t host = homebrew_host();
    if (host == 0) return launch_small(path, file);
    if (running_app() == app_key(path, file)) return resume_title();
    if (running() == 0) return launch_big(path, file, host);
    Dialog box;
    box.text = S("Чтобы дать приложению всю память, нужно закрыть «", "To give the app all the memory, \"") +
               running_name() +
               S("». Несохранённое будет потеряно. Без закрытия приложение получит меньше памяти.",
                 "\" has to be closed. Unsaved progress will be lost. Without that the app gets less memory.");
    box.buttons.push_back({S("Закрыть и запустить", "Close and start"), [this, path, file, host] {
      close_running([this, path, file, host] { launch_big(path, file, host); });
    }});
    box.buttons.push_back({S("Не закрывать", "Keep it"), [this, path, file] { launch_small(path, file); }});
    box.buttons.push_back({S("Отмена", "Cancel"), {}});
    box.selected = 2;
    open_dialog(std::move(box));
  }

  void launch_big(const std::string& path, const std::string& file, std::uint64_t host) {
    begin_launch([this, path, file, host] {
      const std::string error = platform.launch_homebrew_app(path, file, host, settings.active_user);
      if (error.empty()) {
        app_started(file.empty() ? path : file);
        launched = true;
        launched_time = 0.0f;
      } else {
        message(S("Не удалось запустить приложение", "The app could not be started"), error);
      }
    });
  }

  void launch_small(const std::string& path, const std::string& file = {}) {
    begin_launch([this, path, file] {
      const std::string error = platform.launch_homebrew(path, file);
      if (error.empty()) {
        app_started(file.empty() ? path : file);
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

  void keep_settings() {
    log_to_file(settings.logs != 0);
    chores.add([this, copy = settings] {
      if (!save_settings(copy)) save_failed = true;
    });
  }
  void settings_changed() {
    keep_settings();
    apply_settings();
    platform.art_key(settings.steamgriddb_key);
    refresh();
  }

  void apply_settings() {
    const int before = language();
    apply_language();
    const bool other = before != language();
    if (theme.path != settings.theme || other) timed("a new theme", [&] { load_current_theme(); });
    if (other) themes_known = false;
    if (other && !columns.empty()) refresh();
    if (icons_read != settings.icons) load_icons();  // reads the card
    start_music();
    start_roms();
    platform.set_volumes(settings.ui_volume, settings.music_volume);
    focus_done = false;  // artwork or game music may have been switched
    if (settings.game_art == 0) art_path.clear();
    if (settings.game_video == 0) video_path.clear();
    if (settings.game_music == 0 && playing.empty()) platform.music_stop();
    if (show_kind != settings.launch_motion) {
      load_way();
      try_way();
    }
  }

  void load_current_theme() {
    theme = load_theme(settings.theme, language_code(language()));
    if (theme.path.empty()) {  // deleted from the card: back to the standard look
      settings.theme.clear();
      if (settings.color == kColorOfTheme) settings.color = kColorByMonth;
    }
    load_icons();
    load_moving_background();
    wallpaper_choice = -1;  // the same path can be another picture now
    find_wallpaper();
    platform.load_sounds(theme.sounds ? theme.path + "/sounds" : std::string{});
  }

  // The icons come from the theme unless another set was chosen.
  std::optional<std::string> icons_read;  // the choice they were loaded for
  void load_icons() {
    icons_read = settings.icons;
    const std::string& wanted = settings.icons.empty() ? theme.icon_set : settings.icons;
    Theme from;
    if (wanted.empty()) {
      from = theme;
    } else if (wanted != kStandardIcons) {
      from = load_theme(wanted, language_code(language()));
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
    stage.stop(gfx);
    moving.stop();
    moving_at = -1;
    moving_after = -1;
    moving_refused = 0;
    moving_rests = false;
  }
  void load_moving_background() {
    stop_moving();
    if (gfx == nullptr) return;
    if (!theme.scene.empty()) return stage.start(theme.scene, [this] { platform.prepare_worker(); });
    if (theme.moving.empty()) {
      gfx->destroy_texture(moving_now);
      gfx->destroy_texture(moving_next);
      return;
    }
    moving.start(theme.moving, [this] { platform.prepare_worker(); });
  }
  // Another picture was chosen over the moving one of the theme: its memory goes
  // to that one, 10 to 30 MB.
  bool moving_rests = false;
  void rest_moving(bool own) {
    if (own == !moving_rests || (theme.scene.empty() && theme.moving.empty())) return;
    if (own) return load_moving_background();
    if (stage.reading() || moving.busy()) return;
    stop_moving();
    gfx->destroy_texture(moving_now);
    gfx->destroy_texture(moving_next);
    moving_rests = true;
  }
  // Uploads the picture of this moment, and the next one while they blend.
  // Returns how far the next one shows, < 0 = nothing to show.
  float update_moving() {
    if (!moving.ok() || moving_refused > 5) return -1.0f;
    const MovingPicture& film = moving.picture();
    if (film.format != 0 && !gfx->reads_dxt()) return -1.0f;
    const double at = time * 1000.0 / film.frame_ms;
    const double whole = std::floor(at);
    const int now = static_cast<int>(std::fmod(whole, film.frames));
    const int after = (now + 1) % film.frames;
    const float left = static_cast<float>((1.0 - (at - whole)) * film.frame_ms);
    moving.want(now, after);
    const auto put = [&](texture& into, int& holds, int index) {
      return moving.with(index, [&](const std::vector<std::uint8_t>& data) {
        const bool good = gfx->update_texture(into, film.width, film.height, film.format, data.data(), data.size());
        holds = good ? index : -1;
        if (!good) ++moving_refused;
        return good;
      });
    };
    if (moving_at != now) {
      if (moving_after == now) {
        std::swap(moving_now, moving_next);
        std::swap(moving_at, moving_after);
      } else {
        (void)put(moving_now, moving_at, now);  // a slow card: the old one stays a little longer
      }
    }
    if (moving_at < 0) return -1.0f;
    if (moving_at != now || film.fade_ms == 0 || left >= static_cast<float>(film.fade_ms)) return 0.0f;
    if (moving_after != after && !put(moving_next, moving_after, after)) return 0.0f;
    return 1.0f - left / static_cast<float>(film.fade_ms);
  }

  const std::vector<Theme>& all_themes() {  // read from the card once
    if (!themes_known) known_themes = list_themes(language_code(language()));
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
      add("photo", S("Фото и видео", "Photos & videos"), sys("categories/icon_category_photo"), photo_items());
    }
    if (settings.show_music != 0) {
      add("music", S("Музыка", "Music"), sys("categories/icon_category_music"), music_items(),
          music_started && !music_ready
              ? S("Чтение музыки…", "Reading the music…")
              : S("Положите музыку в папку /music или /switch/SwitchXMB/music на SD-карте",
                  "Put music into /music or /switch/SwitchXMB/music on the SD card"));
    }
    add("game", S("Игра", "Game"), sys("categories/icon_category_game"), game_items(),
        titles_ready ? S("Установленных игр нет", "No games installed")
                     : S("Загрузка…", "Loading…"));
    for (const Library::Tab& tab : library.tabs()) {
      add(("tab:" + tab.name).c_str(), tab.name, sys(tab.icon.c_str()), tab_items(tab),
          S("Нажмите X на игре или приложении и выберите «На вкладку»",
            "Press X on a game or an app and choose Add to a tab"));
    }
    if (settings.rom_tabs != 0) {
      for (int n = 0; n < static_cast<int>(rom_systems().size()); ++n) {
        if (rom_off(n)) continue;
        std::vector<Item> found = rom_items(n);
        if (!found.empty()) add(rom_column(n).c_str(), rom_systems()[static_cast<std::size_t>(n)].name, rom_icon(n), std::move(found));
      }
    }
    if (trophies_on() && settings.show_trophies != 0) {
      add("trophies", S("Трофеи", "Trophies"), sys("xmb/trophy"), trophy_games(), trophy_trouble(trophies.games, trophies.games_due));
    }
    for (const Section& section : sections) {
      Icon icon = section.icon.empty() ? sys("icon_files_folder") : Icon{section.icon};
      add(("section:" + section.name).c_str(), section.name, icon, section_items(section));
    }
    if (settings.show_apps != 0) {
      add("apps", S("Приложения", "Apps"), sys("xmb/apps"), app_items(),
          titles_ready ? S("Положите приложения .nro в папку /switch на SD-карте", "Put .nro apps into /switch on the SD card")
                       : S("Загрузка…", "Loading…"));
    }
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
      item.options = [this, id = user.id, name = user.name] {
        Options options;
        options.push_back({S("Изменить значок", "Change icon"), [this, id] {
          run_action(SystemAction::edit_user_icon, id);
          start_loader();
        }});
        options.push_back({S("Изменить имя", "Change nickname"), [this, id, name] {
          std::string text = name;
          if (!platform.keyboard(S("Имя профиля", "Nickname"), text, 10)) return;
          text = nickname(text);
          if (text.empty() || text == name) return;
          run_action(SystemAction::edit_user_name, id + text);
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
    if (!platform.home().active) out.push_back(action("exit", S("Выйти из SwitchXMB", "Leave SwitchXMB"),
                         S("Возвращает в меню homebrew.", "Returns to the homebrew menu."),
                         sys("xmb/exit"), [this] { exit = true; }));
    if (!platform.application_mode()) {
      out.push_back(action("sleep", S("Спящий режим", "Sleep"), {}, sys("xmb/moon"),
                           [this] { run_action(SystemAction::sleep); }));
    }
    out.push_back(action("restart", S("Перезапустить SwitchXMB", "Restart SwitchXMB"),
                         S("Меню закроется и откроется снова.", "The menu closes and opens again."),
                         sys("xmb/restart"), [this] {
      const std::string error = platform.run(SystemAction::restart_menu, {});
      if (!error.empty()) return message(S("Не удалось перезапустить", "Could not restart"), error);
      exit = true;
    }));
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
    out.push_back(folder("internet", S("Настройки интернета", "Internet Settings"),
                         S("Wi-Fi, сохранённые сети и режим полёта.",
                           "Wi-Fi, saved networks and airplane mode."),
                         badge("categories/icon_category_network"), &Impl::internet_items));
    out.push_back(folder("bluetooth", S("Настройки Bluetooth", "Bluetooth Settings"),
                         S("Беспроводные наушники, колонки и контроллеры.",
                           "Wireless headphones, speakers and controllers."),
                         badge("xmb/globe"), &Impl::bluetooth_items));
    out.push_back(folder("pads", S("Контроллеры и сенсоры", "Controllers and Sensors"),
                         S("Подключение, кнопки, вибрация, сенсорный экран и NFC.",
                           "Pairing, buttons, vibration, touch screen and NFC."),
                         badge("xmb/controller"), &Impl::pad_items));
    out.push_back(folder("data", S("Управление данными", "Data Management"),
                         S("Свободное место, игры, сохранения и место для снимков.",
                           "Free space, games, save data and where screenshots go."),
                         badge("icon_files_folder"), &Impl::data_items));
    out.push_back(folder("notices", S("Настройки уведомлений", "Notification Settings"),
                         S("Громкость и о чём сообщает консоль.",
                           "Volume and what the console tells about."),
                         badge("xmb/info"), &Impl::notice_items));
    out.push_back(folder("clock", S("Настройки даты и времени", "Date and Time Settings"),
                         S("Время, часовой пояс и вид часов.",
                           "Time, time zone and the look of the clock."),
                         badge("xmb/clock"), &Impl::clock_items));
    out.push_back(folder("columns", S("Настройки меню", "Menu Settings"),
                         S("Язык, шрифт, заставка и дополнительные разделы.",
                           "Language, font, startup screen and extra categories."),
                         badge("categories/icon_category_settings"), &Impl::menu_items));
    out.push_back(folder("power-saving", S("Настройки энергосбережения", "Power Save Settings"),
                         S("Когда консоль засыпает сама.", "When the console goes to sleep."),
                         badge("xmb/moon"), &Impl::sleep_items));
    out.push_back(folder("console", S("Настройки консоли", "Console Settings"),
                         S("Имя, язык и регион консоли, обновления и другое.",
                           "Name, language and region of the console, updates and more."),
                         badge("items/icon_switch_settings"), &Impl::console_items));
    out.push_back(folder("home", S("Меню HOME", "HOME Menu"),
                         S("Запускать SwitchXMB вместо стандартного меню или вернуть его обратно.",
                           "Start SwitchXMB in place of the standard menu, or bring that back."),
                         badge("xmb/star"), &Impl::home_items));
    const std::string fresh = newest_version();
    Item update = folder("update", S("Обновление SwitchXMB", "SwitchXMB Update"),
                         update_found ? S("На SD-карте лежит новая версия.", "A new version is on the SD card.")
                         : fresh.empty() ? S("Новые версии из интернета или с SD-карты.",
                                             "New versions from the internet or the SD card.")
                                         : S("На GitHub вышла новая версия.", "A new version is out on GitHub."),
                         badge("xmb/restart"), &Impl::update_items);
    update.value = fresh.empty() ? std::string(kVersion) : S("Есть ", "Found ") + fresh;
    out.push_back(std::move(update));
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
        fresh.trophy_user = settings.trophy_user;
        fresh.trophy_key = settings.trophy_key;
        fresh.active_user = settings.active_user;
        settings = fresh;
        settings_changed();
      });
    }));
    return out;
  }

  // ------------------------------------------------- SwitchXMB as HOME menu
  std::vector<Item> home_items() {
    using home::InstallState;
    std::vector<Item> out;
    if (!home_state) {
      home_state_wanted = true;
      out.push_back(action("home-wait", S("Проверка файлов…", "Checking the files…"), {}, sys("xmb/info"), {}));
      return out;
    }
    const InstallState state = *home_state;
    if (state == InstallState::unsupported) {
      out.push_back(action("home-none", S("Недоступно", "Not available"),
                           S("На SD-карте нет папки atmosphere: заменить меню может только Atmosphère.",
                             "There is no atmosphere folder on the SD card: only Atmosphère can "
                             "replace the menu."),
                           sys("xmb/info"), [this] { platform.play(Sound::cancel); }));
      return out;
    }
    if (state != InstallState::installed) {
      const bool update = state == InstallState::outdated;
      out.push_back(action("home-install",
                           update ? S("Обновить", "Update")
                                  : S("Поставить SwitchXMB вместо меню HOME",
                                      "Put SwitchXMB in place of the HOME menu"),
                           update ? S("Служба на карте осталась от другой версии.",
                                      "The service on the card is from another version.")
                                  : S("Будет открываться при включении консоли и по кнопке HOME.",
                                      "Opens when the console starts and with the HOME button."),
                           sys("xmb/star"), [this, state] { ask_home_install(state); }));
    }
    if (platform.home().active) {
      out.push_back(toggle("homebrew-memory", S("Вся память приложениям", "Full memory for apps"),
                           S("Homebrew запускается вместо одной из установленных игр и получает её память. "
                             "Сама игра и её сохранения не меняются.",
                             "Homebrew runs in place of an installed game and gets its memory. The game "
                             "and its saves are not changed."),
                           sys("xmb/apps"), &Settings::homebrew_memory));
      const TitleInfo* host = find_title(homebrew_host());
      if (settings.homebrew_memory != 0) {
        out.push_back(action("homebrew-title", S("Вместо какой игры", "In place of which game"),
                             (host != nullptr ? host->name : S("Нет подходящей игры", "No suitable game")) +
                                 S(". Другую можно выбрать в её меню по кнопке X.",
                                   ". Pick another one in its own menu with the X button."),
                             sys("xmb/info"), [this] {
          settings.homebrew_title.clear();
          settings_changed();
          show_notice(S("Игра снова выбирается сама", "The game is chosen automatically again"));
        }));
      }
      out.push_back(choice("lock-screen", S("Экран блокировки", "Lock screen"),
                           S("После сна показывает часы, пока не нажата кнопка. В играх консоль засыпает на пару "
                             "секунд позже.",
                             "Shows the clock after sleep until a button is pressed. In games the console falls "
                             "asleep a couple of seconds later."),
                           sys("xmb/info"), &Settings::lock_screen,
                           {{0, S("Выкл.", "Off")}, {1, S("В меню", "In the menu")}, {2, S("В меню и играх", "In the menu and games")}}));
    }
    if (state == InstallState::installed || state == InstallState::outdated) {
      out.push_back(action("home-remove", S("Вернуть стандартное меню HOME", "Restore the standard HOME menu"),
                           S("Убирает службу SwitchXMB и перезапускает консоль.",
                             "Removes the SwitchXMB service and restarts the console."),
                           sys("xmb/restart"), [this] {
        confirm(S("Вернуть стандартное меню HOME? Консоль перезапустится, запущенная игра закроется. "
                  "SwitchXMB останется обычным приложением.",
                  "Restore the standard HOME menu? The console restarts and a running game closes. "
                  "SwitchXMB stays as an ordinary app."),
                S("Вернуть", "Restore"), [this] { remove_home(); });
      }));
    }
    out.push_back(action("home-help", S("Если консоль не запускается", "If the console does not start"),
                         S("Как вернуть стандартное меню без SwitchXMB.",
                           "How to get the standard menu back without SwitchXMB."),
                         sys("xmb/info"), [this] {
      message(S("Как вернуть меню HOME", "Getting the HOME menu back"), home_rescue());
    }));
    return out;
  }

  std::string home_rescue() const {
    return S("После двух неудачных включений SwitchXMB сам возвращает стандартное меню. Вручную: "
             "выключите консоль, вставьте SD-карту в компьютер и удалите папку "
             "atmosphere/contents/0100000000001000.",
             "After two failed starts SwitchXMB brings the standard menu back by itself. By hand: turn "
             "the console off, put the SD card into a computer and delete the folder "
             "atmosphere/contents/0100000000001000.");
  }

  void ask_home_install(home::InstallState state) {
    std::string text =
        S("Пробная функция. Сделайте копию SD-карты.\n"
          "Пока стоит замена, недоступны обновление прошивки, eShop и новости. Изменённая "
          "система всегда несёт риск бана.\n",
          "Experimental. Back up the SD card.\n"
          "While it is installed, System Settings, eShop and News are not available. A modified "
          "system always carries the risk of a ban.\n");
    if (state == home::InstallState::foreign) {
      text += S("Сейчас стоит другая замена меню. Она сохранится и вернётся при удалении.\n",
                "Another menu replacement is installed. It is kept and comes back on removal.\n");
    }
    text += home_rescue();
    confirm(std::move(text), S("Поставить", "Install"), [this] { install_home(); });
  }

  void install_home() {
    const std::string error = platform.install_home_menu();
    home_state_wanted = true;
    if (error.empty()) home_state = home::InstallState::installed;
    refresh();
    if (!error.empty()) return message(S("Не удалось поставить", "Could not install"), error);
    if (updated || platform.home().active) {
      return ask_restart(S("SwitchXMB обновлён до ", "SwitchXMB updated to ") + kVersion +
                         S(". Служба меню начнёт работать в новой версии после перезапуска консоли. Запущенная игра закроется.",
                           ". The HOME menu service follows after a restart of the console. A running game closes."));
    }
    ask_restart(S("Готово. SwitchXMB откроется вместо меню HOME после перезапуска консоли.",
                  "Done. SwitchXMB opens in place of the HOME menu after a restart."));
  }

  void remove_home() {
    const std::string error = platform.remove_home_menu();
    home_state_wanted = true;
    if (error.empty() && !platform.home().active) home_state = home::InstallState::absent;
    refresh();
    if (!error.empty()) {
      message(S("Не удалось вернуть меню", "Could not restore the menu"), error + "\n" + home_rescue());
    } else if (!platform.home().active) {
      ask_restart(S("Готово. Стандартное меню вернётся после перезапуска консоли.",
                    "Done. The standard menu returns after a restart."));
    }
  }

  void ask_restart(std::string text) {
    Dialog box;
    box.text = std::move(text);
    box.buttons.push_back({S("Перезапустить", "Restart"), [this] { run_action(SystemAction::reboot); }});
    box.buttons.push_back({S("Позже", "Later"), {}});
    open_dialog(std::move(box));
  }

  static constexpr const char* kStandardIcons = "standard";
  static constexpr const char* kGlassIcons = "romfs:/icon_sets/glass";  // belongs to no theme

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
                                  : with_theme(without_theme(settings), load_theme(folder, language_code(language())));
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
      out.back().options = [this, folder = entry.path, name = entry.name, bundled] {
        Options rows{{S("Рассмотреть крупно", "View in large"), [this] { look_at_themes(); }}};
        if (!bundled) rows.push_back({S("Удалить тему", "Delete the theme"), [this, folder, name] { delete_theme(folder, name); }});
        return rows;
      };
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
        if (icon.samples.size() < 3 && seen_file(path)) icon.samples.push_back(path);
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
    const Theme glass = load_theme(kGlassIcons, language_code(language()));
    const Theme* chosen = nullptr;  // what the theme itself shows
    if (!theme.icon_set.empty()) {
      if (theme.icon_set == kGlassIcons) chosen = &glass;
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
    add(kGlassIcons, S("Стекло", "Glass"), S("Прозрачные, сквозь них видны волны", "Clear, the waves show through"),
        &glass, glass.path + "/icons/");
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
    if (settings.icons == kGlassIcons) return S("Стекло", "Glass");
    for (const Theme& entry : all_themes()) {
      if (entry.path == settings.icons && entry.icons) return entry.name;
    }
    return S("Из темы", "From the theme");
  }

  std::string theme_hint() const {
    return S("Y — рассмотреть крупно  ·  темы PS3: файлы .p3t в /switch/SwitchXMB/themes",
             "Y: view in large  ·  PS3 themes: .p3t files in /switch/SwitchXMB/themes");
  }

  // Reading dozens of small files takes the card a while: never in a frame.
  void scan_themes() {
    if (scanning || unpacking) return;
    if (scanner.joinable()) scanner.join();
    scanning = true;
    scanner = std::thread([this, now = language()] {
      platform.prepare_worker();
      try {
        post(inbox.scan, ThemeScan{list_themes(language_code(now)), now, new_p3t_files()});
      } catch (const std::bad_alloc&) {
        log_line("[xmb] no memory for the list of themes");
        post(inbox.scan, ThemeScan{{}, 0, false});  // the list stays as it was
      }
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
    themes_changed();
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
    const std::string chosen = wallpaper();
    const std::string picture = is_film(chosen) ? std::string{} : chosen;  // a theme has a still one
    if (folder.empty() ||
        (!picture.empty() && !copy_file(picture, folder + "/background" + lower_extension(picture)))) {
      show_notice(S("Не удалось записать на SD-карту", "Could not write to the SD card"));
      return;
    }
    themes_changed();
    settings.icons.clear();  // the theme remembers them
    settings = with_theme(settings, load_theme(folder, language_code(language())));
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
    Item shop = action("catalogue", S("Каталог тем Themezer", "Themezer theme catalogue"),
                       S("Тысячи тем PS3 с themezer.net: поиск, просмотр, загрузка.",
                         "Thousands of PS3 themes from themezer.net: search, preview, download."),
                       dot, {});
    shop.open = [this] { return catalogue_level(); };
    out.push_back(std::move(shop));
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
    Item picture = folder("picture", S("Обои", "Wallpapers"),
                          S("Видео, сцены и картинки из /switch/SwitchXMB/wallpapers и снимки из альбома.",
                            "Videos, scenes and pictures from /switch/SwitchXMB/wallpapers, and album screenshots."),
                          dot, &Impl::picture_items);
    picture.open = [this, open = picture.open] {
      read_wallpapers();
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
                         S("Жидкое стекло преломляет у краёв то, что под ним.",
                           "Liquid glass bends what is behind it at its edges."),
                         dot, &Settings::panels,
                         {{0, S("Жидкое стекло", "Liquid glass")}, {1, S("Прозрачные", "Clear")}}));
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

  static bool is_film(const std::string& path) {
    const std::string ext = lower_extension(path);
    return ext == ".mp4" || ext == ".webm" || ext == ".mkv";
  }

  // What lies on the card, read when the list opens. A choice builds the list again,
  // and reading the folder in that frame stopped the menu for half a second (1.15.9).
  struct CardWallpapers {
    std::vector<EngineWallpaper> packages;
    std::vector<std::string> films, pictures, own;  // names; own: next to the settings
  } on_card;
  void read_wallpapers() {
    on_card = {};
    on_card.packages = list_engine_wallpapers(kWallpaperDir);
    for (DirEntry& entry : list_directory(kWallpaperDir)) {
      if (entry.directory) continue;
      const std::string ext = lower_extension(entry.name);
      if (is_film(entry.name)) {
        on_card.films.push_back(std::move(entry.name));
      } else if (ext == ".png" || ext == ".jpg" || ext == ".jpeg") {
        on_card.pictures.push_back(std::move(entry.name));
      }
    }
    for (const char* name : {"background.png", "background.jpg", "background.jpeg"}) {
      if (file_exists(std::string(kDataDir) + "/" + name)) on_card.own.emplace_back(name);
    }
  }

  // Films and scenes in their folders, and films that lie there alone.
  void add_moving(std::vector<Item>& out) {
    for (const EngineWallpaper& one : on_card.packages) {
      const bool film = one.kind == EngineWallpaper::Kind::film;
      const std::string picture = !one.preview.empty() ? one.preview : film ? one.file : std::string{};
      const std::string made = film ? one.file : scene_picture(one.folder);
      Item item = action(one.folder.c_str(), one.title,
                         film ? S("Видео", "Video")
                         : one.kind == EngineWallpaper::Kind::scene ? S("Сцена, без движения", "Scene, without motion")
                         : one.kind == EngineWallpaper::Kind::missing ? S("Скопировано не целиком", "Not copied completely")
                                                                      : S("Не для консоли", "Not for the console"),
                         Icon{picture, false, true, 16.0f / 9.0f}, [this, one] { use_engine(one); });
      item.icon.fill = true;  // previews are square
      item.star = settings.picture != 0 && settings.wallpaper == made;
      out.push_back(std::move(item));
    }
    for (const std::string& name : on_card.films) {
      const std::string path = std::string(kWallpaperDir) + "/" + name;
      Item item = action(path.c_str(), name.substr(0, name.rfind('.')), S("Видео", "Video"),
                         Icon{path, false, true, 16.0f / 9.0f},
                         [this, path] { use_engine({EngineWallpaper::Kind::film, path, {}, path, {}}); });
      item.star = settings.picture != 0 && settings.wallpaper == path;
      out.push_back(std::move(item));
    }
  }
  static std::string scene_picture(const std::string& folder) {
    return std::string(kSceneDir) + "/" + folder.substr(folder.rfind('/') + 1) + ".png";
  }

  void use_engine(const EngineWallpaper& one) {
    if (fitting_now) return;
    if (one.kind == EngineWallpaper::Kind::missing) {
      return message(one.title, S("Не получилось прочитать файлы обоев. Скопируйте папку заново, целиком.",
                                  "The files of the wallpaper could not be read. Copy the whole folder again."));
    }
    if (one.kind == EngineWallpaper::Kind::other) {
      return message(one.title, S("Это веб-страница или программа для Windows. На консоли работают видео и сцены.",
                                  "This is a web page or a Windows program. Videos and scenes work on the console."));
    }
    const bool film = one.kind == EngineWallpaper::Kind::film;
    if (fitter.joinable()) fitter.join();
    fitting = {one.folder, film ? one.file : scene_picture(one.folder), {}};
    fitting_now = true;
    fitted_up = false;
    if (!film) show_notice(S("Собираю картинку сцены…", "Putting the scene together…"));
    fitter = std::thread([this, film, package = one.file] {
      platform.prepare_worker();
      try {
        if (film) {
          fitting.problem = film_problem(package);
        } else {
          mkdir(XMB_DATA_DIR "/cache", 0777);
          mkdir(kSceneDir, 0777);
          fitting.problem = compose_engine_scene(package, fitting.path, 1280, 720, std::string(kSceneDir) + "/part.tmp");
        }
      } catch (const std::bad_alloc&) {
        fitting.problem = "not enough memory";
      }
      fitted_up = true;
    });
  }
  void update_fitting() {
    if (!fitting_now || !fitted_up) return;
    fitter.join();
    fitting_now = false;
    if (fitting.problem.empty()) {
      wallpaper_choice = -1;  // a scene may have been put together anew
      textures.forget(fitting.path);
      settings.wallpaper = fitting.path;
      settings.picture = 1;
      settings_changed();
      show_notice(S("Обои стоят на фоне меню", "The wallpaper is now the menu background"));
      return;
    }
    log_line("[wallpaper] %s: %s", fitting.key.c_str(), fitting.problem.c_str());
    message(S("Обои не подошли", "The wallpaper does not fit"),
            fitting.problem == "too large"  // the words of the two checks, see film_problem()
                ? S("Видео больше 2560×1440, консоли не хватит памяти. Уменьшите его на компьютере до 1920×1080.",
                    "The video is larger than 2560×1440, more than the memory of the console can take. Make it 1920×1080 on a computer.")
            : fitting.problem == "not enough memory" ? S("Консоли не хватило памяти.", "The console ran out of memory.")
            : fitting.problem == "a scene in 3D"
                ? S("Это трёхмерная сцена, собрать из неё картинку не получится.", "This is a 3D scene, no picture can be made of it.")
                : S("Не получилось прочитать файлы обоев. Скопируйте папку заново, целиком.",
                    "The files of the wallpaper could not be read. Copy the whole folder again."));
  }

  // The film behind the menu runs only where it can be seen: not under the lock
  // screen, a game's own picture or film, or while something starts.
  int short_seconds = 0;     // of memory, while it plays
  int wall_refusals = 0;     // in a row
  double wall_since = 0.0;   // when it started
  void forget_wall() {
    wall_t = 0.0f;
    wall_width = wall_height = 0.0f;
    gfx->forget_video();
  }
  void update_wall(float dt) {
    const bool film = !wallpaper_now.empty() && is_film(wallpaper_now);
    if (wall_path != wallpaper_now && !wall_path.empty()) {
      if (!wall.leave()) return;  // the menu does not wait for the decoder
      wall_path.clear();
      wall_at = 0.0;
      wall_bad = false;
      wall_rest = 0.0f;
      wall_refusals = 0;
      if (!film) forget_wall();  // else its last picture stays until the next film has one
    }
    if (!film) return;
    const bool covered = art_t * ui_t > 0.995f || cinema || viewer_open || player_open;
    const bool free = !locked && !dark && !booting && !pending_launch && !launched && !exit;
    if (wall.leaving()) (void)wall.leave();
    const bool wanted = free && !covered && video_path.empty() && video.path().empty() && !wall_bad && !wall.leaving() &&
                        wall_rest <= 0.0f;
    if (wanted) {
      wall_idle = 0.0f;
      if (wall.path().empty()) {
        wall_path = wallpaper_now;
        wall_since = time;
        wall.play_behind(wall_path, [this] { platform.prepare_worker(); }, kVideoTrial, wall_at);
      }
      wall.pause(false);
    } else if (!wall.path().empty() && !wall.leaving()) {
      wall_idle += dt;
      wall.pause(true);
      // Its memory goes to the film of a game at once, else after a while.
      if (!free || !video_path.empty() || wall_idle > 3.0f) {
        wall_at = wall.position();
        (void)wall.leave();
      }
    }
    wall_rest = std::max(0.0f, wall_rest - dt);
    if (wall.gave_way() && !wall.path().empty() && !wall.leaving()) {  // its last picture stays
      if (time - wall_since > 30.0) wall_refusals = 0;
      wall_rest = std::min(60.0f, 4.0f * static_cast<float>(1 << std::min(wall_refusals++, 4)));
      wall_at = wall.position();
      (void)wall.leave();
    }
    if (wall.failed()) {
      wall_bad = true;
      wall.stop();
      forget_wall();
      show_notice(S("Видео на фоне не открылось", "The background video did not open"));
    }
    const bool shown = wall.show([this](const VideoPlayer::Frame& one) {
      wall_width = static_cast<float>(one.width);
      wall_height = static_cast<float>(one.height);
      return gfx->upload_video({one.width, one.height, {one.planes[0].data(), one.planes[1].data(), one.planes[2].data()}}, true);
    });
    if (shown && wall_t <= 0.0f) wall_t = 0.01f;
    if (wall_t > 0.0f) approach(wall_t, 1.0f, dt, 3.0f);
  }

  // Everything that can lie behind the menu.
  std::vector<Item> picture_items() {
    std::vector<Item> out;
    out.push_back(action("none", S("Без обоев", "No wallpaper"), {}, sys("xmb/restart"), [this] {
      settings.picture = 0;
      settings.wallpaper.clear();
      settings_changed();
      show_notice(S("Обои убраны", "The wallpaper is removed"));
    }));
    add_moving(out);
    const auto add = [&](const std::string& path, std::string title, std::string from) {
      Item item = action(path.c_str(), std::move(title), std::move(from),
                         Icon{path, false, true, 16.0f / 9.0f},
                         [this, path] { use_wallpaper(path); });
      item.star = settings.picture != 0 && settings.wallpaper == path;
      out.push_back(std::move(item));
    };
    for (const std::string& name : on_card.own) add(std::string(kDataDir) + "/" + name, name, "/switch/SwitchXMB");
    for (const std::string& name : on_card.pictures) {
      add(std::string(kWallpaperDir) + "/" + name, name, "/switch/SwitchXMB/wallpapers");
    }
    for (std::size_t i = 0; i < std::min<std::size_t>(photos.size(), 60); ++i) {
      if (photos[i].video) continue;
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
    if (const int saver = platform.system_get(SystemOption::sleep_saver); saver >= 0) {
      Item row = action("sleep-saver", S("Беречь заряд во сне", "Save the battery in sleep"),
                        S("С включённым Wi-Fi прошивка будит консоль во сне и может разрядить её за ночь.",
                          "With Wi-Fi on, the firmware keeps waking the sleeping console and can drain it overnight."),
                        sys("xmb/moon"), [this, saver] { ask_sleep_saver(saver == 0); });
      row.value = saver != 0 ? S("Вкл.", "On") : S("Выкл.", "Off");
      out.push_back(std::move(row));
    }
    // Part of the standard menu; ours is in Settings → HOME Menu.
    if (!platform.home().active) add_system(out, "lock", S("Экран блокировки", "Lock screen"),
               S("После сна консоль ждёт трёх нажатий.", "Asks for three presses after sleep."),
               SystemOption::lock_screen, on_off());
    if (out.empty()) out.push_back(unavailable());
    return out;
  }

  void ask_sleep_saver(bool on) {
    confirm(on ? S("Запретить консоли просыпаться для фоновых задач? Во сне не будут загружаться игры и обновления, "
                   "не придут уведомления. Wi-Fi во сне отключится и вернётся при пробуждении. Строки "
                   "добавятся в atmosphere/config/system_settings.ini, выключить можно здесь же.",
                   "Stop the console from waking up for background tasks? Games and updates will not download in "
                   "sleep and no notifications arrive. Wi-Fi goes off in sleep and returns afterwards. The lines "
                   "go into atmosphere/config/system_settings.ini and can be taken out here.")
               : S("Вернуть фоновые задачи во сне? Строки SwitchXMB будут убраны из system_settings.ini.",
                   "Allow background tasks in sleep again? The lines of SwitchXMB leave system_settings.ini."),
            on ? S("Включить", "Turn on") : S("Выключить", "Turn off"), [this, on] {
      const std::string error = platform.system_set(SystemOption::sleep_saver, on ? 1 : 0);
      refresh();
      if (!error.empty()) return message(S("Не удалось записать", "Could not write"), error);
      ask_restart(S("Готово. Начнёт действовать после перезапуска консоли.", "Done. Takes effect after a restart of the console."));
    });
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
    add_system(out, "console-language", S("Язык консоли", "Console language"),
               S("Для игр и системных окон. Изменится после перезапуска консоли.",
                 "For games and system windows. Changes after a restart of the console."),
               SystemOption::language,
               {{10, "Русский"}, {1, "English (US)"}, {12, "English (UK)"}, {3, "Deutsch"}, {2, "Français"},
                {13, "Français (Canada)"}, {4, "Italiano"}, {5, "Español"}, {14, "Español (Latinoamérica)"},
                {9, "Português"}, {17, "Português (Brasil)"}, {8, "Nederlands"}, {0, "日本語"}, {7, "한국어"},
                {15, "简体中文"}, {16, "繁體中文"}});
    add_system(out, "region", S("Регион консоли", "Console region"),
               S("Влияет на список языков в некоторых играх. ", "Some games choose their languages by it. ") + restart,
               SystemOption::region,
               {{2, S("Европа", "Europe")}, {1, S("Америка", "The Americas")}, {0, S("Япония", "Japan")},
                {3, S("Австралия и Новая Зеландия", "Australia and New Zealand")},
                {4, S("Гонконг, Тайвань и Корея", "Hong Kong, Taiwan and Korea")}});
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
    add_system(out, "battery-percent", S("Заряд в процентах", "Battery percentage"),
               S("В системных окнах. В SwitchXMB проценты видны всегда.", "In the console's windows. SwitchXMB always shows it."),
               SystemOption::battery_percent, on_off());
    add_system(out, "zoom", S("Увеличение экрана", "Magnifier"),
               S("Два нажатия HOME увеличивают картинку в игре.", "Two presses of HOME magnify the picture of a game."),
               SystemOption::zoom, on_off());
    add_system(out, "keyboard-layout", S("Раскладка USB-клавиатуры", "USB keyboard layout"), {},
               SystemOption::keyboard_layout,
               {{11, "Русский"}, {1, "English (US)"}, {2, "English (US, International)"}, {3, "English (UK)"},
                {8, "Deutsch"}, {4, "Français"}, {5, "Français (Canada)"}, {9, "Italiano"}, {6, "Español"},
                {7, "Español (Latinoamérica)"}, {10, "Português"}, {0, "日本語"}, {12, "한국어"},
                {13, "简体中文"}, {14, "繁體中文"}});
    const int pin = platform.system_get(SystemOption::parental_pin);
    if (pin >= 0) {
      Item parental = action("parental", S("Родительский контроль", "Parental controls"),
                             pin != 0 ? S("Нажмите A, чтобы сменить PIN-код.", "Press A to change the PIN.")
                                      : S("Ограничений нет. Включить их можно только в стандартном меню.",
                                          "No restrictions. Only the standard menu can turn them on."),
                             sys("ps3/menu_user"), {});
      if (pin != 0) parental.act = [this] { run_action(SystemAction::change_pin); };
      parental.value = pin != 0 ? S("Вкл.", "On") : S("Выкл.", "Off");
      out.push_back(std::move(parental));
    }
    out.push_back(action("mii", S("Редактор Mii", "Mii editor"), {}, sys("ps3/menu_user"),
                         [this] { run_action(SystemAction::mii); }));
    out.push_back(action("not-here", S("Чего здесь нет", "What is missing here"),
                         S("Что умеет только стандартное меню HOME.", "What only the standard HOME menu can do."),
                         sys("xmb/info"), [this] {
      message(S("Только в стандартном меню HOME", "Only in the standard HOME menu"),
              S("Установка обновления прошивки, включение родительского контроля, перенос данных на другую консоль, "
                "перемещение игр между картой и памятью, калибровка стиков, сброс консоли. "
                "Открытых и безопасных вызовов для них нет.",
                "Installing a system update, turning parental controls on, transfer to another console, moving games "
                "between the card and the console, stick calibration, factory reset. There are no "
                "documented and safe calls for them."));
    }));
    return out;
  }

  // ------------------------------------------------------------- internet
  Item connection_status() {
    return action("status", S("Состояние подключения", "Connection status"), {}, badge("xmb/globe"), [this] {
      const SystemInfo info = platform.system_info();
      const DeviceStatus now = platform.status();
      Dialog box;
      box.icon = sys("xmb/globe");
      const auto row = [&](std::string name, const std::string& value) {
        box.rows.push_back({std::move(name), value.empty() ? std::string("—") : value});
      };
      row(S("Подключение", "Connection"), now.network == 1   ? std::string("Wi-Fi")
                                          : now.network == 2 ? S("Кабель", "Cable")
                                                             : S("Нет", "None"));
      row(S("Сеть", "Network"), info.network);
      row(S("IP-адрес", "IP address"), info.ip);
      row(S("Шлюз", "Gateway"), info.gateway);
      row("DNS", info.dns);
      open_dialog(std::move(box));
    });
  }

  std::vector<Item> internet_items() {
    std::vector<Item> out;
    out.push_back(connection_status());
    out.push_back(folder("wifi", S("Поиск сетей Wi-Fi", "Search for Wi-Fi networks"),
                         S("Сети рядом и их сигнал. Список обновляется сам.",
                           "Networks nearby and their signal. The list updates by itself."),
                         badge("player/search"), &Impl::nearby_items));
    out.push_back(action("setup", S("Настроить подключение", "Set up the connection"),
                         S("Системное окно: выбор сети, пароль, ручная настройка.",
                           "The console's window: choice of a network, password, manual setup."),
                         badge("categories/icon_category_network"), [this] { run_action(SystemAction::internet); }));
    add_system(out, "wireless", S("Беспроводная связь", "Wireless communication"),
               S("«Выкл.» — режим полёта: Wi-Fi не работает.", "Off is airplane mode: no Wi-Fi."),
               SystemOption::wireless, on_off());
    out.push_back(folder("networks", S("Сохранённые сети", "Saved networks"),
                         S("К ним консоль подключается сама.", "The console joins them by itself."),
                         badge("categories/icon_category_network"), &Impl::network_list));
    return out;
  }

  Item waiting_row(SystemList list, std::string nothing) {
    const bool known = lists_known[slot(list)];
    return action("nothing", known ? std::move(nothing) : S("Чтение…", "Reading…"), {}, sys("xmb/info"), {});
  }

  std::vector<Item> nearby_items() {
    std::vector<Item> out;
    Item state = action("scan", searching_wifi() ? S("Идёт поиск…", "Searching…") : S("Искать снова", "Search again"),
                        S("Поиск занимает несколько секунд.", "A search takes a few seconds."), sys("player/search"),
                        [this] {
      ask(SystemList::nearby);
      wifi_wait = kWifiPause;
      refresh();
    });
    out.push_back(std::move(state));
    for (const SystemEntry& one : entries(SystemList::nearby)) {
      std::string about = one.secured ? S("С паролем", "Password") : S("Без пароля", "Open");
      if (one.known) about += S("  ·  сохранена", "  ·  saved");
      Item item = action(("wifi:" + one.name).c_str(), one.name, about, sys("categories/icon_category_network"),
                         [this, one] {
        if (one.active) return show_notice(S("Консоль уже в этой сети", "The console is in this network"));
        // Passwords go into the console's own window, never through this program.
        confirm(S("Подключиться к «", "Join \"") + one.name +
                    S("»? Откроется системное окно: выберите в нём эту сеть", "\"? The console's window opens: choose this network there") +
                    (one.secured ? S(" и введите пароль.", " and enter the password.") : std::string(".")),
                S("Открыть", "Open"), [this] { run_action(SystemAction::internet); });
      });
      item.value = one.active ? S("Подключено", "Connected")
                              : S("Сигнал ", "Signal ") + std::to_string(std::clamp(one.value, 0, 3) + 1) + S(" из 4", " of 4");
      out.push_back(std::move(item));
    }
    if (out.size() == 1 && !searching_wifi()) {
      out.push_back(action("wifi-none", S("Сетей не видно", "No networks in sight"),
                           S("Проверьте, включён ли Wi-Fi. Системное окно может показать больше: нажмите A.",
                             "Check that Wi-Fi is on. The console's window may show more: press A."),
                           sys("xmb/info"), [this] { run_action(SystemAction::internet); }));
    }
    return out;
  }
  static constexpr float kWifiPause = 15.0f;
  bool searching_wifi() const {
    const std::size_t i = slot(SystemList::nearby);
    return !lists_known[i] || lists_wanted[i] || (asking && lists_being_read[i]);
  }

  std::vector<Item> network_list() {
    std::vector<Item> out;
    for (const SystemEntry& one : entries(SystemList::networks)) {
      Item item = action(("net:" + one.id).c_str(), one.name, {}, sys("categories/icon_category_network"), {});
      if (one.active) item.value = S("Подключено", "Connected");
      out.push_back(std::move(item));
    }
    if (out.empty()) out.push_back(waiting_row(SystemList::networks, S("Сохранённых сетей нет", "No saved networks")));
    return out;
  }

  // ------------------------------------------------------------ bluetooth
  std::vector<Item> bluetooth_items() {
    std::vector<Item> out;
    add_system(out, "bluetooth", "Bluetooth",
               S("Нужен беспроводным контроллерам и наушникам.", "Wireless controllers and headphones need it."),
               SystemOption::bluetooth, on_off());
    out.push_back(action("bt-setup", S("Настроить подключение", "Set up the connection"),
                         S("Системное окно: сопряжение контроллеров. Для наушников отдельного окна у системы нет, они в "
                           "«Поиске устройств».",
                           "The console's window: pairing of controllers. It has no separate one for headphones, they are "
                           "in \"Search for devices\"."),
                         sys("xmb/controller"), [this] { run_action(SystemAction::controllers); }));
    out.push_back(folder("bt-search", S("Поиск устройств", "Search for devices"),
                         S("Наушники и колонки рядом.", "Headphones and speakers nearby."),
                         sys("player/search"), &Impl::bluetooth_search_items));
    for (const SystemEntry& one : entries(SystemList::headphones)) {
      if (one.known) out.push_back(headphones_item(one));
    }
    out.push_back(action("forget-pads", S("Забыть контроллеры", "Forget controllers"),
                         S("Удаляет сопряжение со всеми беспроводными контроллерами.",
                           "Removes the pairing with every wireless controller."),
                         sys("xmb/controller"), [this] {
      confirm(S("Забыть все беспроводные контроллеры? Их придётся подключать заново: кнопкой сопряжения или "
                "присоединив Joy-Con к консоли.",
                "Forget all wireless controllers? They have to be paired again: with their pairing button or by "
                "attaching the Joy-Con."),
              S("Забыть", "Forget"), [this] {
        if (command(SystemCommand::pads_forget, {}, SystemList::pads)) {
          show_notice(S("Контроллеры забыты", "The controllers are forgotten"));
        }
      });
    }));
    return out;
  }

  Item headphones_item(const SystemEntry& one) {
    Item item = action(("bt:" + one.id).c_str(), one.name,
                       one.known ? S("Сопряжено с консолью", "Paired with the console") : S("Найдено рядом", "Found nearby"),
                       sys("xmb/sound"), [this, one] { headphones_panel(one); });
    if (one.active) item.value = S("Подключено", "Connected");
    return item;
  }

  std::vector<Item> bluetooth_search_items() {
    std::vector<Item> out;
    Item state = action("bt-scan", headphones_searching ? S("Идёт поиск…", "Searching…") : S("Искать снова", "Search again"),
                        S("Включите на наушниках или колонке режим сопряжения. С Bluetooth-звуком работают не больше двух "
                          "беспроводных контроллеров.",
                          "Put the headphones or the speaker into pairing mode. With Bluetooth sound no more than two "
                          "wireless controllers work."),
                        sys("player/search"), [this] { headphones_searching ? stop_search() : start_search(); });
    out.push_back(std::move(state));
    std::size_t found = 0;
    for (const SystemEntry& one : entries(SystemList::headphones)) {
      if (one.known) continue;
      out.push_back(headphones_item(one));
      ++found;
    }
    if (found == 0) {
      out.push_back(action("bt-none", headphones_searching ? S("Пока ничего не найдено", "Nothing found yet")
                                                           : S("Ничего не найдено", "Nothing found"),
                           {}, sys("xmb/info"), {}));
    }
    return out;
  }

  void headphones_panel(const SystemEntry& one) {
    Panel panel;
    panel.title = one.name;
    const auto add = [&](std::string label, SystemCommand what, std::string done) {
      Option row;
      row.label = std::move(label);
      row.act = [this, what, id = one.id, done = std::move(done)] {
        if (headphones_searching && what == SystemCommand::headphones_connect) stop_search();
        if (command(what, id, SystemList::headphones)) show_notice(done);
      };
      panel.options.push_back(std::move(row));
    };
    if (one.active) {
      add(S("Отключить", "Disconnect"), SystemCommand::headphones_disconnect, S("Отключается…", "Disconnecting…"));
    } else {
      add(S("Подключить", "Connect"), SystemCommand::headphones_connect, S("Подключается…", "Connecting…"));
    }
    if (one.known) {
      add(S("Забыть", "Forget"), SystemCommand::headphones_forget, S("Устройство забыто", "The device is forgotten"));
    }
    open_panel(std::move(panel));
  }

  // -------------------------------------------------- controllers, sensors
  std::vector<Item> pad_items() {
    std::vector<Item> out;
    out.push_back(action("controllers", S("Подключить и расставить", "Pair and order"),
                         S("Системное окно: новые контроллеры и номера игроков.",
                           "The console's window: new controllers and player numbers."),
                         badge("xmb/controller"), [this] { run_action(SystemAction::controllers); }));
    for (const SystemEntry& one : entries(SystemList::pads)) {
      Item item = action(("pad:" + one.id).c_str(), one.name,
                         one.user.empty() ? S("Присоединён к консоли", "Attached to the console")
                                          : S("Игрок ", "Player ") + one.user,
                         sys("xmb/controller"), {});
      if (one.value >= 0) {
        item.value = S("Заряд ", "Battery ") + std::to_string(one.value * 25) + "%";
        if (one.active) item.value += S(", заряжается", ", charging");
      }
      out.push_back(std::move(item));
    }
    out.push_back(action("remap", S("Переназначить кнопки", "Change button mapping"),
                         S("Системное окно. Действует во всех играх.", "The console's window. Works in every game."),
                         sys("ps3/menu_drivers"), [this] { run_action(SystemAction::remap_buttons); }));
    out.push_back(action("pad-update", S("Обновить контроллеры", "Update controllers"),
                         S("Ставит прошивку контроллеров, которая хранится в консоли.",
                           "Installs the controller firmware stored in the console."),
                         sys("xmb/restart"), [this] { run_action(SystemAction::update_pads); }));
    out.push_back(action("motion", S("Калибровка датчиков движения", "Motion sensor calibration"),
                         S("Акселерометр и гироскоп: если прицел в играх плывёт сам. Запоминает сам контроллер.",
                           "Accelerometer and gyroscope, when the aim in games moves on its own. The controller remembers it."),
                         sys("ps3/menu_drivers"), [this] { calibration_panel(); }));
    add_system(out, "vibration", S("Сила вибрации", "Vibration strength"), {}, SystemOption::vibration, percents());
    add_system(out, "wired-pads", S("Pro Controller по кабелю", "Pro Controller over its cable"),
               S("Подключённый по USB контроллер работает без радиосвязи.",
                 "A controller on USB works without the radio."),
               SystemOption::wired_pads, on_off());
    add_system(out, "touch-mode", S("Чувствительность экрана", "Touch screen sensitivity"),
               S("Для пальца или для стилуса.", "For fingers or for a stylus."), SystemOption::touch_mode,
               {{1, S("Обычная", "Standard")}, {0, S("Для стилуса", "For a stylus")}});
    add_system(out, "nfc", "NFC", S("Нужен для amiibo.", "Needed for amiibo."), SystemOption::nfc, on_off());
    out.push_back(folder("amiibo", "amiibo", S("Владелец и имя, игровые данные, восстановление.",
                                               "Owner and name, game data, repair."),
                         sys("xmb/star"), &Impl::amiibo_items));
    return out;
  }

  void calibration_panel() {
    Panel panel;
    panel.title = S("Калибровка датчиков движения", "Motion sensor calibration");
    for (const SystemEntry& one : entries(SystemList::pads)) {
      Option row;
      row.label = (one.user.empty() ? "" : one.user + ". ") + one.name;
      row.more = [this, pad = one.id] {
        Options what;
        what.push_back({S("Откалибровать", "Calibrate"), [this, pad] { calibrate(pad); }});
        what.push_back({S("Вернуть заводские значения", "Back to factory values"), [this, pad] {
          const std::string error = platform.calibration_reset(pad);
          if (!error.empty()) return calibration_failed(error);
          show_notice(S("Заводские значения возвращены", "The factory values are back"));
        }});
        return what;
      };
      panel.options.push_back(std::move(row));
    }
    if (panel.options.empty()) return show_notice(S("Контроллеры не найдены", "No controllers found"));
    open_panel(std::move(panel));
  }

  void calibration_failed(const std::string& error) {
    message(S("Калибровка не удалась", "The calibration failed"), error);
  }

  void calibrate(const std::string& pad) {
    Dialog box;
    box.text = S("Положите контроллер на ровную поверхность кнопками вверх и не трогайте его. Измерение начнётся через три "
                 "секунды после нажатия.",
                 "Put the controller on a level surface with the buttons up and do not touch it. Measuring begins three "
                 "seconds after the press.");
    box.buttons.push_back({S("Начать", "Begin"), [this, pad] {
      calibrating.emplace().pad = pad;
      Dialog now;
      now.text = calibration_text();
      open_dialog(std::move(now));
    }});
    box.buttons.push_back({S("Отмена", "Cancel"), {}});
    open_dialog(std::move(box));
  }

  std::string calibration_text() const {
    if (calibrating->now.state == Calibration::State::saving) return S("Сохраняется…", "Saving…");
    return S("Не трогайте контроллер. Идёт измерение…", "Do not touch the controller. Measuring…");
  }

  void update_calibration(float dt) {
    if (!calibrating) return;
    if (!dialog_open || locked) {
      platform.calibration_stop();
      calibrating.reset();
      dialog_open = false;
      return;
    }
    touched();
    Calibrating& one = *calibrating;
    one.wait -= dt;
    if (one.wait > 0.0f) return;
    if (!one.started) {
      one.started = true;
      const std::string error = platform.calibration_start(one.pad);
      if (!error.empty()) {
        calibrating.reset();
        return calibration_failed(error);
      }
    }
    const Calibration::State state = one.now.state;
    one.now = platform.calibration();
    if (one.now.state == state) return;
    if (one.now.state == Calibration::State::working || one.now.state == Calibration::State::saving) {
      dialog->text = calibration_text();
      platform.play(Sound::cursor);
      return;
    }
    const std::string error = one.now.error;
    const bool done = one.now.state == Calibration::State::done;
    platform.calibration_stop();
    calibrating.reset();
    if (!done) return calibration_failed(error);
    platform.play(Sound::ok);
    message({}, S("Датчики движения откалиброваны", "The motion sensors are calibrated"));
  }

  std::vector<Item> amiibo_items() {
    std::vector<Item> out;
    const std::string window = S("Откроется системное окно.", "The console's window opens.");
    out.push_back(action("amiibo-owner", S("Владелец и имя", "Owner and nickname"), window, sys("ps3/menu_user"),
                         [this] { run_action(SystemAction::amiibo_owner); }));
    out.push_back(action("amiibo-erase", S("Удалить данные игр", "Delete game data"), window, sys("icon_files_folder"),
                         [this] { run_action(SystemAction::amiibo_erase); }));
    out.push_back(action("amiibo-restore", S("Восстановить amiibo", "Restore amiibo"), window, sys("xmb/restart"),
                         [this] { run_action(SystemAction::amiibo_restore); }));
    return out;
  }

  // ----------------------------------------------------------------- data
  std::vector<Item> data_items() {
    std::vector<Item> out;
    const SystemInfo info = platform.system_info();
    const auto space = [&](const char* key, std::string title, std::uint64_t free, std::uint64_t total) {
      if (total == 0) return;
      Item item = action(key, std::move(title), bytes_text(free) + S(" свободно из ", " free of ") + bytes_text(total),
                         sys("icon_files_folder"), {});
      item.value = S("Занято ", "Used ") + std::to_string((total - std::min(free, total)) * 100 / total) + "%";
      out.push_back(std::move(item));
    };
    space("sd", S("SD-карта", "SD card"), info.sd_free, info.sd_total);
    space("nand", S("Память консоли", "Console memory"), info.nand_free, info.nand_total);
    out.push_back(folder("software", S("Игры и программы", "Games and software"),
                         S("Сколько занимают. Архивировать или удалить.", "How much they take. Archive or delete."),
                         sys("categories/icon_category_game"), &Impl::software_items));
    out.push_back(folder("saves", S("Сохранения", "Save data"),
                         S("Сохранения игр в памяти консоли.", "Saves of the games in the console's memory."),
                         sys("icon_files_folder"), &Impl::save_items));
    add_system(out, "album-storage", S("Куда сохранять снимки", "Save screenshots to"), {},
               SystemOption::album_storage,
               {{1, S("SD-карта", "SD card")}, {0, S("Память консоли", "Console memory")}});
    return out;
  }

  Icon title_icon(std::uint64_t id) const {
    if (const Rom* rom = find_rom(id)) return rom_cover(*rom);
    const auto own = own_icons.find(id);
    const TitleInfo* title = find_title(id);
    if (own == own_icons.end() && title == nullptr) return sys("categories/icon_category_game");
    return Icon{own != own_icons.end() ? own->second : title->icon, false, true};
  }
  std::string title_name(std::uint64_t id) const {
    if (const TitleInfo* title = find_title(id)) return title->name;
    char text[24];
    std::snprintf(text, sizeof(text), "ID %016llx", static_cast<unsigned long long>(id));
    return text;
  }

  std::vector<Item> software_items() {
    std::vector<Item> out;
    for (const SystemEntry& one : entries(SystemList::software)) {
      if (find_title(one.title) == nullptr) continue;  // deleted a moment ago
      Item item = action(("soft:" + one.id).c_str(), title_name(one.title), {}, title_icon(one.title),
                         [this, one] { software_panel(one); });
      item.value = one.size > 0 ? bytes_text(one.size) : S("В архиве", "Archived");
      out.push_back(std::move(item));
    }
    if (out.empty()) out.push_back(waiting_row(SystemList::software, S("Установленных игр нет", "No games installed")));
    return out;
  }

  void software_panel(const SystemEntry& one) {
    Panel panel;
    panel.title = title_name(one.title);
    if (one.size > 0) {
      Option archive;
      archive.label = S("Архивировать", "Archive");
      archive.act = [this, one] {
        if (platform.home().running == one.title) return busy_title();
        confirm(S("Архивировать «", "Archive \"") + title_name(one.title) +
                    S("»? Файлы игры удалятся, значок и сохранения останутся. Скачать снова можно только игру из eShop.",
                      "\"? Its files are removed, the icon and the saves stay. Only a game from the eShop can be "
                      "downloaded again."),
                S("Архивировать", "Archive"), [this, one] {
          if (command(SystemCommand::archive_title, one.id, SystemList::software)) {
            show_notice(S("Игра в архиве", "The game is archived"));
          }
        });
      };
      panel.options.push_back(std::move(archive));
    }
    Option remove;
    remove.label = S("Удалить с консоли", "Delete from console");
    remove.act = [this, one] {
      if (platform.home().running == one.title) return busy_title();
      delete_title(one.title);
    };
    panel.options.push_back(std::move(remove));
    Option about;
    about.label = S("Информация", "Information");
    about.act = [this, one] { show_title_info(one.title); };
    panel.options.push_back(std::move(about));
    open_panel(std::move(panel));
  }

  void busy_title() {
    message(S("Игра запущена", "The game is running"), S("Сначала закройте её.", "Close it first."));
  }

  std::vector<Item> save_items() {
    std::vector<Item> out;
    for (const SystemEntry& one : entries(SystemList::saves)) {
      std::string owner = S("Общее для всех", "Shared by everybody");
      for (const UserInfo& user : users) {
        if (user.id == one.user) owner = user.name;
      }
      Item item = action(("save:" + one.id).c_str(), title_name(one.title), owner, title_icon(one.title),
                         [this, one, owner] {
        if (platform.home().running == one.title) return busy_title();
        confirm(S("Удалить сохранение «", "Delete the save data of \"") + title_name(one.title) + S("» (", "\" (") + owner +
                    S(")? Вернуть его будет нельзя.", ")? It cannot be brought back."),
                S("Удалить", "Delete"), [this, one] {
          if (command(SystemCommand::delete_save, one.id, SystemList::saves)) {
            show_notice(S("Сохранение удалено", "The save data is deleted"));
          }
        });
      });
      item.value = bytes_text(one.size);
      out.push_back(std::move(item));
    }
    if (out.empty()) out.push_back(waiting_row(SystemList::saves, S("Сохранений нет", "No save data")));
    return out;
  }

  std::vector<Item> notice_items() {
    std::vector<Item> out;
    add_system(out, "notice-volume", S("Громкость уведомлений", "Notification volume"), {}, SystemOption::notice_volume,
               {{0, S("Без звука", "Silent")}, {1, S("Тихо", "Low")}, {2, S("Громко", "High")}});
    add_system(out, "notice-downloads", S("Загрузка завершена", "Download complete"), {},
               SystemOption::notice_downloads, on_off());
    add_system(out, "notice-news", S("Новости", "News"), {}, SystemOption::notice_news, on_off());
    if (out.empty()) out.push_back(unavailable());
    return out;
  }

  // ------------------------------------------------------------ time zone
  std::vector<Item> zone_items() {
    std::vector<Item> out;
    for (const SystemEntry& one : entries(SystemList::time_zones)) {
      const std::string group = one.name.substr(0, one.name.find('/'));
      const bool single = group.size() == one.name.size();
      if (!out.empty() && out.back().title == group) {
        if (one.active) out.back().value = one.name.substr(group.size() + 1);
        continue;
      }
      Item item = action(("zone:" + group).c_str(), group, {}, sys("xmb/globe"), {});
      if (one.active) item.value = single ? S("Выбран", "Selected") : one.name.substr(group.size() + 1);
      if (single) {
        item.act = [this, id = one.id] { set_zone(id); };
      } else {
        item.open = [this, group] {
          zone_group = group;
          Level level;
          level.id = "zone";
          level.items = city_items();
          level.rebuild = [this] { return city_items(); };
          for (std::size_t i = 0; i < level.items.size(); ++i) {
            if (!level.items[i].value.empty()) level.selected = static_cast<int>(i);
          }
          return level;
        };
      }
      out.push_back(std::move(item));
    }
    if (out.empty()) out.push_back(waiting_row(SystemList::time_zones, S("Недоступно", "Unavailable")));
    return out;
  }

  std::vector<Item> city_items() {
    std::vector<Item> out;
    for (const SystemEntry& one : lists[slot(SystemList::time_zones)]) {
      if (!one.name.starts_with(zone_group + "/")) continue;
      std::string city = one.name.substr(zone_group.size() + 1);
      std::replace(city.begin(), city.end(), '_', ' ');
      Item item = action(("city:" + one.id).c_str(), std::move(city), {}, sys("xmb/clock"),
                         [this, id = one.id] { set_zone(id); });
      if (one.active) item.value = S("Выбран", "Selected");
      out.push_back(std::move(item));
    }
    return out;
  }

  void set_zone(const std::string& id) {
    if (!command(SystemCommand::time_zone, id, SystemList::time_zones)) return;
    status_timer = 0.0f;
    show_notice(S("Часовой пояс: ", "Time zone: ") + id);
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
            {2, S("Карусель обложек", "Cover flow")},
            {3, S("Мелкая сетка", "Small grid")},
            {4, S("Крупная сетка", "Large grid")},
            {5, S("Полка", "Shelf")},
            {6, S("Только названия", "Names only")}};
  }
  std::vector<std::pair<int, std::string>> folder_view_values() const {
    std::vector<std::pair<int, std::string>> out{{0, S("Как «Все игры»", "Same as All Games")}};
    for (const auto& [value, label] : view_values()) out.push_back({value + 1, label});
    return out;
  }

  std::vector<Item> library_items() {
    std::vector<Item> out;
    const Icon dot = sys("ps3/menu_drivers");
    out.push_back(choice("sort", S("Порядок игр", "Sort games"),
                         S("Закреплённые игры всегда стоят первыми.",
                           "Pinned games always come first."),
                         dot, &Settings::sort, sort_values()));
    out.push_back(choice("app-sort", S("Порядок приложений", "Sort apps"),
                         S("Homebrew во вкладке «Приложения». Там же: кнопка Y.",
                           "Homebrew in the Apps column. Also there: Y button."),
                         dot, &Settings::app_sort, app_sort_values()));
    out.push_back(choice("view", S("Вид «Все игры»", "View of All Games"),
                         S("Список, три сетки, карусель, полка или одни названия.",
                           "A list, three grids, cover flow, a shelf or names only."),
                         dot, &Settings::game_view, view_values()));
    out.push_back(choice("folder-view", S("Вид ваших папок", "View of your folders"),
                         S("Может отличаться от «Все игры».", "Can differ from All Games."),
                         dot, &Settings::folder_view, folder_view_values()));
    out.push_back(choice("big-cover", S("Обложка справа", "Cover on the right"),
                         S("Обложка выбранной игры рядом со списком.",
                           "Cover of the focused game next to the list."),
                         dot, &Settings::big_cover,
                         {{0, S("Выкл.", "Off")}, {2, S("Небольшая", "Small")}, {1, S("Большая", "Large")}}));
    out.push_back(choice("icon-size", S("Размер значков", "Icon size"),
                         S("Значки игр в списках.", "Icons of games in lists."), dot, &Settings::icon_size,
                         {{0, S("Мелкие", "Small")}, {1, S("Обычные", "Normal")}, {2, S("Крупные", "Large")}}));
    out.push_back(choice("game-line", S("Строка под названием", "Line under the name"),
                         S("Что написано под выбранной игрой.", "What stands under the focused game."),
                         dot, &Settings::game_line,
                         {{0, S("Ничего", "Nothing")},
                          {1, S("Издатель и время", "Publisher and play time")},
                          {2, S("Издатель", "Publisher")},
                          {3, S("Время в игре", "Play time")}}));
    Item hidden = folder("hidden", S("Скрытые игры", "Hidden games"),
                         S("Нажмите A на игре, чтобы вернуть её в список.",
                           "Press A on a game to put it back on the list."),
                         dot, &Impl::hidden_items);
    std::size_t count = 0;
    for (const TitleInfo& title : titles) count += library.hidden(title.id) ? 1 : 0;
    for (const Rom& rom : rom_scan.roms) count += library.hidden(rom.id) ? 1 : 0;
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
    out.push_back(choice("focus-blur", S("Фокус на игре", "Focus on the game"),
                         S("«Мягкий» чуть приглушает соседние строки. «Сильный» ещё размывает и затемняет фон.",
                           "Gentle dims the other rows a little. Strong also blurs and darkens the background."),
                         dot, &Settings::focus_blur,
                         {{0, S("Выкл.", "Off")}, {1, S("Мягкий", "Gentle")}, {2, S("Сильный", "Strong")}}));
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
    for (const Rom& rom : rom_scan.roms) {
      if (!library.hidden(rom.id)) continue;
      Item item = rom_item(rom, rom_systems()[static_cast<std::size_t>(rom.system)].name);
      item.act = [this, id = rom.id] {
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
    add_system(out, "tv-resolution", S("Разрешение телевизора", "TV resolution"),
               S("Если ничего не изменилось, достаньте консоль из док-станции и вставьте снова.",
                 "If nothing changes, take the console out of the dock and put it back."),
               SystemOption::tv_resolution, {{0, S("Авто", "Automatic")}, {1, "1080p"}, {2, "720p"}, {3, "480p"}});
    add_system(out, "tv-range", S("Диапазон RGB", "RGB range"),
               S("Для телевизора. «Полный», если чёрный выглядит серым.", "For the TV. Full, when black looks grey."),
               SystemOption::tv_range,
               {{0, S("Авто", "Automatic")}, {1, S("Полный", "Full")}, {2, S("Ограниченный", "Limited")}});
    add_system(out, "tv-cec", S("Включать телевизор", "Match TV power state"),
               S("Телевизор включается вместе с консолью, если умеет это.",
                 "The TV turns on with the console when it can."),
               SystemOption::tv_cec, on_off());
    add_system(out, "tv-burn-in", S("Защита от выгорания", "Screen burn-in reduction"),
               S("Экран темнеет, если картинка долго не меняется.", "Dims the screen when the picture stands still."),
               SystemOption::tv_burn_in, on_off());
    out.push_back(choice("status", S("Строка состояния", "Status bar"), {}, dot,
                         &Settings::status_style,
                         {{0, S("Рамка, как на PS3", "PS3 frame")},
                          {1, S("Крупные часы", "Large clock")},
                          {2, S("Кольцо заряда", "Charge ring")},
                          {3, S("Линия заряда", "Charge line")}}));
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
    const std::pair<int, std::string> mono{1, S("Моно", "Mono")};
    const std::pair<int, std::string> stereo{2, S("Стерео", "Stereo")};
    add_system(out, "tv-sound", S("Звук на телевизоре", "TV sound"), {}, SystemOption::tv_sound,
               {{4, S("Авто", "Automatic")}, {3, S("Объёмный", "Surround")}, stereo, mono});
    add_system(out, "speaker-sound", S("Звук динамиков", "Speaker sound"), {}, SystemOption::speaker_sound, {stereo, mono});
    add_system(out, "headphone-sound", S("Звук наушников", "Headphone sound"), {}, SystemOption::headphone_sound, {stereo, mono});
    add_system(out, "mute-unplugged", S("Тишина без наушников", "Mute when headphones are unplugged"),
               S("Когда наушники вынули, динамики молчат.", "The speakers stay silent when the headphones come out."),
               SystemOption::mute_unplugged, on_off());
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
    out.push_back(choice("music-dark", S("Музыка с погашенным экраном", "Music with the screen off"),
                         platform.home().active
                             ? S("Пока играет песня, кнопка питания гасит только экран. Потом консоль засыпает сама.",
                                 "While a song plays, the power button turns only the screen off. Later the console falls asleep by itself.")
                             : S("Экран гасится в меню плеера. Кнопкой питания — только когда SwitchXMB стоит вместо меню HOME.",
                                 "The player menu turns the screen off. The power button does it only in place of the HOME menu."),
                         dot, &Settings::music_dark,
                         {{0, S("Выкл.", "Off")}, {1, S("До 30 минут", "Up to 30 minutes")}, {2, S("До часа", "Up to an hour")},
                          {3, S("До 3 часов", "Up to 3 hours")}, {4, S("Без ограничения", "No limit")}}));
    if (platform.home().active) {
      out.push_back(toggle("music-in-games", S("Музыка в играх", "Music in games"),
                           S("Песня из плеера играет дальше в игре и приложении, поверх их звука.",
                             "The song of the player goes on in games and apps, over their own sound."),
                           dot, &Settings::music_in_games));
    }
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
    out.push_back(folder("zones", S("Часовой пояс", "Time zone"), {}, sys("xmb/globe"), &Impl::zone_items));
    if (platform.system_get(SystemOption::auto_clock) == 0) {
      out.push_back(action("set-clock", S("Дата и время", "Date and time"),
                           S("Вводятся вручную: 18.12.2026 15:25", "Typed by hand: 18.12.2026 15:25"), dot, [this] {
        char now[64];
        std::snprintf(now, sizeof(now), "%02d.%02d.%04d %02d:%02d", clock.tm_mday, clock.tm_mon + 1,
                      clock.tm_year + 1900, clock.tm_hour, clock.tm_min);
        std::string text = now;
        if (!platform.keyboard(S("День.месяц.год часы:минуты", "Day.month.year hours:minutes"), text)) return;
        const std::string error = platform.system_do(SystemCommand::clock, text);
        status_timer = 0.0f;
        if (!error.empty()) {
          message(S("Время не изменено", "The time was not changed"), S("Причина: ", "Reason: ") + error);
        }
      }));
    }
    return out;
  }

  std::vector<Item> menu_items() {
    const Icon dot = sys("ps3/menu_drivers");
    std::vector<Item> out;
    std::vector<std::pair<int, std::string>> languages{{0, S("Как в системе", "System")}};
    for (int i = kRussian; i < kLanguages; ++i) languages.push_back({i, language_name(i)});
    out.push_back(choice("language", S("Язык", "Language"), {}, dot, &Settings::language, std::move(languages)));
    out.push_back(choice("font", S("Шрифт", "Font"), {}, dot, &Settings::system_font,
                         {{1, S("Системный", "Console")}, {0, "Play"}, {2, "Exo 2"}, {3, "Rubik"}, {4, "Montserrat"},
                          {5, "Comfortaa"}, {6, "Jura"}, {7, "Fira Sans"}}));
    out.push_back(choice("menu-scale", S("Масштаб меню", "Menu size"),
                         S("Крупные значки и буквы, как на PSP.", "Large icons and letters, as on the PSP."),
                         dot, &Settings::menu_scale,
                         {{0, S("Обычный", "Normal")}, {1, S("Крупный", "Large")}}));
    out.push_back(choice("startup", S("Заставка", "Startup screen"), {}, dot,
                         &Settings::startup,
                         {{0, S("Выключена", "Off")},
                          {1, S("Короткая", "Short")},
                          {2, S("Полная, как на PS3", "Full, like on PS3")}}));
    out.push_back(choice("launch-motion", S("Запуск игры и возврат", "Into a game and back"),
                         S("Как меню уходит, когда запускается игра, и как появляется снова.",
                           "How the menu leaves when a game starts and how it comes back."),
                         dot, &Settings::launch_motion,
                         {{0, S("Затемнение", "Fade to black")},
                          {flight::kPast, S("Пролёт", "Fly past")},
                          {flight::kLine, S("Линия", "Line")},
                          {flight::kTunnel, S("Тоннель", "Tunnel")},
                          {flight::kCascade, S("Каскад", "Cascade")},
                          {flight::kTrains, S("Разъезд", "Parting")}}));
    Item picture = action("startup-film", S("Видеозаставка", "Startup film"),
                          S("Заставки запуска Steam Deck с сайта SteamDeckRepo.",
                            "Startup films of the Steam Deck, from SteamDeckRepo."),
                          dot, [this] { open_picker(0, ArtKind::startup); });
    picture.value = startup_film.empty() ? S("Обычная", "Standard") : S("Своя", "Your own");
    out.push_back(std::move(picture));
    out.push_back(toggle("photo", S("Раздел «Фото и видео»", "Photos & videos category"),
                         S("Снимки экрана и видео из альбома консоли.",
                           "Screenshots and videos from the console's album."),
                         dot, &Settings::show_photo));
    out.push_back(toggle("music", S("Раздел «Музыка»", "Music category"),
                         S("Плеер: песни из /music и /switch/SwitchXMB/music.",
                           "Player for the songs in /music and /switch/SwitchXMB/music."),
                         dot, &Settings::show_music));
    out.push_back(toggle("apps", S("Раздел «Приложения»", "Apps category"),
                         S("Программы homebrew. На ваших вкладках они остаются и без него.",
                           "Homebrew. On your own tabs it stays without this category too."),
                         dot, &Settings::show_apps));
    Item old = folder("roms", S("Игры старых консолей", "Games of older consoles"),
                      S("Вкладки для ваших файлов игр: NES, SNES, PlayStation и другие. Открываются в вашем эмуляторе.",
                        "Tabs for your own game files: NES, SNES, PlayStation and more. They open in your emulator."),
                      dot, &Impl::rom_settings);
    old.value = settings.rom_tabs != 0 ? S("Вкл.", "On") : S("Выкл.", "Off");
    out.push_back(std::move(old));
    Item cups = folder("trophy-setup", "RetroAchievements",
                       S("Ваши трофеи в играх старых консолей, на отдельной вкладке.",
                         "Your trophies in games of older consoles, on a tab of their own."),
                       dot, &Impl::trophy_settings);
    cups.value = trophies_on() ? settings.trophy_user : S("Выкл.", "Off");
    out.push_back(std::move(cups));
    Item own = folder("tabs", S("Свои вкладки", "Your own tabs"),
                      S("Вкладки с играми и приложениями, которые вы выберете.",
                        "Tabs with the games and apps you choose."),
                      dot, &Impl::tab_settings);
    own.value = std::to_string(library.tabs().size());
    out.push_back(std::move(own));
    out.push_back(toggle("logs", S("Журналы", "Logs"),
                         S("Записи о работе меню и сбоях, в /switch/SwitchXMB/logs: три файла.",
                           "Notes about the menu and its crashes, in /switch/SwitchXMB/logs: three files."),
                         dot, &Settings::logs));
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
    row("Автор", "Author", "rainhoop");
    row("Репозиторий", "Repository", "github.com/rainhoop/SwitchXMB");
    row("Консоль", "Console", info.nickname.empty() || info.model.empty() ? info.nickname + info.model
                                                                             : info.nickname + " (" + info.model + ")");
    row("Прошивка", "Firmware", info.firmware);
    row("SD-карта", "SD card", storage(info.sd_free, info.sd_total));
    row("Память консоли", "Console memory", storage(info.nand_free, info.nand_total));
    row("IP-адрес", "IP address", info.ip);
    if (!info.serial.empty()) row("Серийный номер", "Serial number", info.serial);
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
    if (settings.game_line == 1 || settings.game_line == 2) item.sub = title.author;
    const std::string played = settings.game_line == 1 || settings.game_line == 3 ? play_time(title.play_seconds) : std::string{};
    if (!played.empty()) {
      if (!item.sub.empty()) item.sub += "  ·  ";
      item.sub += played;
    }
    if (running_game() == title.id) {
      item.running = true;
      item.sub = S("Приостановлена", "Suspended") + (item.sub.empty() ? "" : "  ·  " + item.sub);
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
    if (running_game() == id) {
      out.push_back({S("Продолжить", "Resume"), [this] { resume_title(); }});
      out.push_back({S("Закрыть игру", "Close the game"), [this] { close_running(); }});
    } else {
      out.push_back({S("Запустить", "Start"), [this, id] { launch_title(id); }});
    }
    out.push_back({library.favorite(id) ? S("Открепить", "Unpin") : S("Закрепить", "Pin"),
                   [this, id] {
      library.set_favorite(id, !library.favorite(id));
      library_changed();
    }});
    if (serves() && settings.homebrew_memory != 0) {
      Option host{S("Запускать приложения вместо неё", "Run apps in its place"), [this, id] {
        char text[24];
        std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(id));
        settings.homebrew_title = text;
        settings_changed();
      }};
      host.checked = std::strtoull(settings.homebrew_title.c_str(), nullptr, 16) == id;
      out.push_back(std::move(host));
    }
    Option move;
    move.label = S("Переместить в папку", "Move to folder");
    move.more = [this, id] { return folder_options(id); };
    out.push_back(std::move(move));
    char row[24];
    std::snprintf(row, sizeof(row), "%016llx", static_cast<unsigned long long>(id));
    out.push_back(tab_option(row));
    Option sort;
    sort.label = S("Упорядочить", "Sort by");
    sort.more = [this] { return sort_options(); };
    out.push_back(std::move(sort));
    out.push_back(artwork_option(id));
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

  // --------------------------------------------------- tabs of the user's own
  std::vector<Item> tab_items(const Library::Tab& tab) {
    std::vector<Item> out;
    for (const std::string& row : tab.rows) {
      if (row.starts_with("app:")) {
        const auto app = std::find_if(homebrew.begin(), homebrew.end(), [&](const HomebrewInfo& one) { return row.compare(4, std::string::npos, one.path) == 0; });
        if (app != homebrew.end()) out.push_back(app_item(*app));
      } else if (row.starts_with("rom:")) {
        const Rom* rom = find_rom(std::strtoull(row.c_str() + 4, nullptr, 16));
        if (rom != nullptr && !library.hidden(rom->id)) out.push_back(rom_item(*rom, rom_systems()[static_cast<std::size_t>(rom->system)].name));
      } else {
        const TitleInfo* title = find_title(std::strtoull(row.c_str(), nullptr, 16));
        if (title != nullptr && !library.hidden(title->id)) out.push_back(title_item(*title));
      }
    }
    return out;
  }
  // Asks for a name; "" when there is no new tab.
  std::string new_tab() {
    std::string text;
    if (!platform.keyboard(S("Название вкладки", "Tab name"), text)) return {};
    text = Library::clean_folder_name(text);
    if (text.empty()) return {};
    if (library.add_tab(text)) return text;
    show_notice(S("Такая вкладка уже есть", "This tab already exists"));
    return {};
  }
  // `row` is the key of a game or an app.
  Option tab_option(const std::string& row) {
    Option out;
    out.label = S("На вкладку", "Add to a tab");
    out.more = [this, row] {
      Options rows;
      for (const Library::Tab& tab : library.tabs()) {
        const bool there = tab.has(row);
        Option one{tab.name, [this, row, name = tab.name, there] {
          library.set_on_tab(name, row, !there);
          library_changed();
          show_notice((there ? S("Убрано с вкладки: ", "Taken off the tab: ") : S("Добавлено на вкладку: ", "Added to the tab: ")) + name);
        }};
        one.checked = there;
        rows.push_back(std::move(one));
      }
      rows.push_back({S("Новая вкладка…", "New tab…"), [this, row] {
        const std::string name = new_tab();
        if (name.empty()) return;
        library.set_on_tab(name, row, true);
        library_changed();
        show_notice(S("Добавлено на вкладку: ", "Added to the tab: ") + name);
      }});
      return rows;
    };
    return out;
  }
  Options tab_icon_options(const std::string& name, const std::string& now) {
    const std::array<std::pair<const char*, std::string>, 9> kinds{{
        {"icon_files_folder", S("Папка", "Folder")},
        {"categories/icon_category_game", S("Геймпад", "Gamepad")},
        {"xmb/star", S("Звезда", "Star")},
        {"xmb/apps", S("Приложения", "Apps")},
        {"categories/icon_category_music", S("Музыка", "Music")},
        {"ps3/movies", S("Кино", "Film")},
        {"xmb/globe", S("Глобус", "Globe")},
        {"xmb/moon", S("Луна", "Moon")},
        {"xmb/palette", S("Палитра", "Palette")}}};
    Options out;
    for (const auto& [icon, label] : kinds) {
      Option one{label, [this, name, icon = std::string(icon)] {
        library.set_tab_icon(name, icon);
        library_changed();
      }};
      one.checked = now == icon;
      out.push_back(std::move(one));
    }
    return out;
  }
  Options tab_options(const std::string& name, const std::string& icon) {
    Options out;
    Option look;
    look.label = S("Значок", "Icon");
    look.more = [this, name, icon] { return tab_icon_options(name, icon); };
    out.push_back(std::move(look));
    out.push_back({S("Переименовать", "Rename"), [this, name] {
      std::string to = name;
      if (!platform.keyboard(S("Название вкладки", "Tab name"), to)) return;
      to = Library::clean_folder_name(to);
      if (to.empty() || to == name) return;
      if (!library.rename_tab(name, to)) return show_notice(S("Такая вкладка уже есть", "This tab already exists"));
      library_changed();
    }});
    out.push_back({S("Удалить вкладку", "Remove the tab"), [this, name] {
      confirm(S("Игры и приложения останутся на своих местах. Удалить эту вкладку?", "The games and apps stay where they are. Remove this tab?"),
              S("Удалить", "Remove"), [this, name] {
        library.remove_tab(name);
        library_changed();
      });
    }});
    return out;
  }
  std::vector<Item> tab_settings() {
    std::vector<Item> out;
    out.push_back(action("new-tab", S("Новая вкладка…", "New tab…"),
                         S("Затем нажмите X на игре или приложении и выберите «На вкладку».",
                           "Then press X on a game or an app and choose Add to a tab."),
                         sys("ps3/add"), [this] {
      const std::string name = new_tab();
      if (name.empty()) return;
      library_changed();
      show_notice(S("Вкладка создана: ", "The tab is ready: ") + name);
    }));
    for (const Library::Tab& tab : library.tabs()) {
      const auto options = [this, name = tab.name, icon = tab.icon] { return tab_options(name, icon); };
      Item item = action(("own-tab:" + tab.name).c_str(), tab.name, S("Значок, название и удаление.", "Icon, name and removal."),
                         sys(tab.icon.c_str()), [this, options, name = tab.name] {
        Panel panel;
        panel.title = name;
        panel.options = options();
        open_panel(std::move(panel));
      });
      item.value = std::to_string(tab_items(tab).size());
      item.options = options;
      out.push_back(std::move(item));
    }
    return out;
  }

  Option artwork_option(std::uint64_t id) {
    Option look;
    look.label = S("Оформление", "Artwork");
    look.more = [this, id] {
      Options kinds;
      kinds.push_back({S("Обложка", "Cover"), [this, id] { open_picker(id, ArtKind::icon); }});
      kinds.push_back({S("Фон", "Background"), [this, id] { open_picker(id, ArtKind::background); }});
      kinds.push_back({S("Видео", "Video"), [this, id] { open_picker(id, ArtKind::video); }});
      return kinds;
    };
    return look;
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
    const TitleInfo* title = id != 0 ? find_title(id) : nullptr;
    const Rom* rom = find_rom(id);
    if (title == nullptr && rom == nullptr && id != 0) return;
    const std::string name = title != nullptr ? title->name : rom != nullptr ? rom_name(rom->name + ".") : std::string{};
    picker = Picker{id, kind, name, {}, {}, true};
    Level level;
    level.id = std::string("art-") + kind_name(kind);
    level.mode = Mode::grid;
    level.cell_aspect = kind == ArtKind::icon ? 1.0f : 16.0f / 9.0f;
    level.items = picker_items();
    level.rebuild = [this] { return picker_items(); };
    open_level(std::move(level));
    search_art();
  }
  void search_for(const std::string& name) {
    picker->query = name;
    picker->page = 1;
    picker->found.clear();
    picker->games.clear();
    search_art();
    refresh();
  }
  void search_art() {
    picker->searching = true;
    if (picker->kind == ArtKind::startup) return platform.startup_search(picker->query, picker->page);
    platform.art_search(picker->kind, picker->query);
  }

  std::vector<Item> picker_items() {
    std::vector<Item> out;
    if (!picker) return out;
    const std::uint64_t id = picker->id;
    const ArtKind kind = picker->kind;
    const float aspect = kind == ArtKind::icon ? 1.0f : 16.0f / 9.0f;
    const auto ask_name = [this] {
      if (!picker) return;
      std::string text = picker->query;
      const bool startup = picker->kind == ArtKind::startup;
      if (!platform.keyboard(startup ? S("Поиск по названию", "Search by name") : S("Название игры", "Game name"), text)) return;
      if (text.empty() && !startup) return;
      search_for(text);
    };
    const auto options = [ask_name] {
      Options rows;
      rows.push_back({S("Искать по другому названию…", "Search for another name…"), ask_name});
      return rows;
    };
    if (id == 0) {
      out.push_back(action("search", S("Поиск по названию", "Search by name"),
                           picker->query.empty() ? S("Сейчас показаны самые популярные", "The most popular ones are shown") : picker->query, sys("player/search"), ask_name));
    }
    const bool startup = kind == ArtKind::startup;
    out.push_back(action("standard", kind == ArtKind::video ? S("Без видео", "No video")
                                                            : S("Стандартное", "Standard"),
                         S("Убирает выбранное раньше. Ваши собственные файлы остаются.",
                           "Removes an earlier choice. Your own files stay."),
                         sys("xmb/restart"), [this, id, kind] {
      remove_picked(id, kind);
      artwork_changed(id, S("Возвращён обычный вид", "Back to the standard look"));
    }));
    if (id != 0) {
      out.push_back(action("game", S("Другая игра…", "Another game…"), picker->query, sys("player/search"), [this, ask_name] {
        if (!picker) return;
        Panel panel;
        panel.title = S("Другая игра", "Another game");
        for (const std::string& name : picker->games) {
          panel.options.push_back({name, [this, name] {
            if (picker) search_for(name);
          }});
        }
        panel.options.push_back({S("Искать по другому названию…", "Search for another name…"), ask_name});
        open_panel(std::move(panel));
      }));
    }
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
      std::string from = found.source;
      if (startup && found.total > 0) from += "  ·  " + std::to_string(found.total) + S(" с", " s");
      Item item = action(found.url.c_str(), found.label, std::move(from),
                         Icon{found.thumb, false, true, aspect}, [this, id, found] {
        if (fetch || theme_fetch) {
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
    if (startup && picker->more && !picker->searching) {
      out.push_back(action("more", S("Показать ещё", "Show more"), {}, sys("buttons/icon_button_default_down"), [this] {
        if (!picker || picker->searching) return;
        ++picker->page;
        search_art();
        refresh();
      }));
    }
    for (Item& item : out) item.options = options;
    return out;
  }

  void remove_picked(std::uint64_t id, ArtKind kind) {
    if (kind == ArtKind::video || kind == ArtKind::startup) stop_video();
    for (const char* type : kPickedTypes) {
      const std::string path = title_folder_of(id) + "/picked_" + kind_name(kind) + type;
      if (!file_exists(path)) continue;
      std::remove(path.c_str());
      textures.forget(path);
    }
    if (kind == ArtKind::video) std::remove((title_folder_of(id) + "/picked_video.m4a").c_str());
  }

  // The chosen picture is shown at once the way it will be at the start.
  void startup_changed() {
    startup_film = find_startup();
    if (startup_film.empty()) return;
    if (settings.startup == 0) {
      settings.startup = 1;
      settings_changed();
    }
    ui_t = 0.0f;
    begin_boot();
  }
  void begin_boot() {
    boot = 0.0f;
    booting = true;
    film_boot = !startup_film.empty();
    if (!film_boot) return;
    stop_video();
    video.play(startup_film, [this] { platform.prepare_worker(); }, false);
  }
  // True while the startup film has the player.
  bool update_startup_film() {
    if (!film_boot) return false;
    static constexpr std::array<float, 4> kLoud{0.0f, 0.30f, 0.60f, 1.0f};
    video.set_volume(booting && !music_plays() ? kLoud[static_cast<std::size_t>(settings.video_sound)] : 0.0f);
    if (booting && video.failed()) {  // the ordinary logo then
      film_boot = false;
      boot = 0.0f;
      stop_video();
      return false;
    }
    if (booting && (video.ended() || boot > 90.0f)) booting = false;
    if (booting || ui_t < 0.99f) return true;
    film_boot = false;
    stop_video();
    return false;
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
    if (id == 0) startup_changed();
    if (picker && !stack.empty() && stack.back().id.starts_with("art-")) go_back();
    focus_done = false;
    refresh();
    show_notice(std::move(text));
  }

  // ----------------------------------------------- catalogue of themes
  // The lists are built again with every picture that arrives, and the card
  // takes half a millisecond to answer: it is asked once for each file.
  bool seen_file(const std::string& path) {
    const auto [at, fresh] = files_seen.try_emplace(path, false);
    if (fresh) at->second = file_exists(path);
    return at->second;
  }
  void themes_changed() {
    icons_read.reset();
    themes_known = false;
    files_seen.clear();
  }
  std::unordered_map<std::string, bool> files_seen;

  static std::string theme_folder(const std::string& id) { return std::string(kThemeDir) + "/themezer-" + id; }

  Level catalogue_level() {
    catalogue.emplace();
    files_seen.clear();  // themes may have been copied meanwhile
    Level level;
    level.id = "catalogue";
    level.mode = Mode::grid;
    level.cell_aspect = 16.0f / 9.0f;
    level.empty = S("Загрузка списка…", "Loading the list…");
    level.rebuild = [this] { return catalogue_items(); };
    ask_themes();
    level.items = catalogue_items();
    return level;
  }

  void ask_themes() {
    catalogue->searching = true;
    platform.theme_search(catalogue->query);
  }
  // Another order or another name: from the first page again.
  void ask_themes_anew() {
    catalogue->found.clear();
    catalogue->total = 0;
    catalogue->ended = false;
    catalogue->query.page = 1;
    ask_themes();
    if (!stack.empty() && stack.back().id == "catalogue") {
      stack.back().selected = 0;
      stack.back().row = 0.0f;
    }
    refresh();
  }

  static std::array<std::string, 3> theme_facts(const std::string& source) {
    const std::size_t last = source.rfind('|');
    const std::size_t middle = last == std::string::npos || last == 0 ? std::string::npos : source.rfind('|', last - 1);
    if (middle == std::string::npos) return {source, "", ""};
    return {source.substr(0, middle), source.substr(middle + 1, last - middle - 1), source.substr(last + 1)};
  }

  std::vector<Item> catalogue_items() {
    std::vector<Item> out;
    if (!catalogue) return out;
    Item search = action("find", catalogue->query.text.empty() ? S("Найти тему…", "Find a theme…") : catalogue->query.text,
                         S("Поиск по названию. Порядок и отбор: кнопка X.", "Search by name. Order and filter: X button."),
                         Icon{"romfs:/icons/player/search.png", false, false, 16.0f / 9.0f},
                         [this] { find_theme(); });
    search.icon = sys("player/search");
    out.push_back(std::move(search));
    for (const ArtItem& found : catalogue->found) {
      const auto [author, count, dynamic] = theme_facts(found.source);
      const bool here = seen_file(theme_folder(found.id) + "/theme.txt");
      std::string about = author + S("  ·  загрузок: ", "  ·  downloads: ") + count;
      if (dynamic == "1") about += S("  ·  динамическая", "  ·  dynamic");
      if (here) about += S("  ·  на карте", "  ·  on the card");
      Icon icon;
      icon.path = found.thumb;
      icon.art = true;
      icon.aspect = 16.0f / 9.0f;
      if (found.thumb.empty()) icon.colors = {day_top, day_bottom};
      out.push_back(action(("tz:" + found.id).c_str(), found.label, std::move(about), std::move(icon),
                           [this, found, author = author, here] {
        if (here) return apply_theme_folder(theme_folder(found.id));
        if (fetch || theme_fetch || unpacking) {
          return show_notice(S("Дождитесь конца загрузки", "Wait for the download to finish"));
        }
        mkdir(kThemeDir, 0777);
        const auto start = [this, found, author] {
          theme_fetch = ThemeFetch{found.id, found.label, author};
          platform.art_fetch(found, theme_folder(found.id));
        };
        if (preview_fetch.empty()) return start();
        after_preview = start;  // one download at a time
      }));
    }
    for (Item& item : out) item.options = [this, look = item.key != "find" && item.icon.path.size() > 0] { return catalogue_options(look); };
    return out;
  }

  // ---- themes in large, over the whole screen
  void look_at_themes() {
    const Item* item = focused();
    if (item == nullptr) return;
    const std::string id = active().id;
    std::vector<Photo> list;
    const auto add = [&](std::string key, std::string path, std::string title, std::string pick) -> Photo& {
      Photo& one = list.emplace_back();
      one.key = std::move(key);
      one.path = std::move(path);
      one.title = std::move(title);
      one.pick = std::move(pick);
      return one;
    };
    const std::string apply = S("Включить", "Apply");
    if (id == "catalogue" && catalogue) {
      for (const ArtItem& found : catalogue->found) {
        if (found.thumb.empty()) continue;
        const bool here = seen_file(theme_folder(found.id) + "/theme.txt");
        Photo& one = add("tz:" + found.id, found.thumb, found.label + "  ·  " + theme_facts(found.source)[0],
                         here ? apply : S("Скачать и включить", "Download and apply"));
        one.large = found.thumb.substr(0, found.thumb.rfind('/')) + "/large-" + found.id;
        one.url = found.large;
      }
    } else if (id == "themes") {
      add("standard", "romfs:/themes/standard.png", S("Стандартная", "Standard"), apply);
      for (const Theme& entry : all_themes()) {
        if (entry.preview.empty() && entry.picture.empty()) continue;
        Photo& one = add(entry.path, entry.preview.empty() ? entry.picture : entry.preview, entry.name, apply);
        one.large = entry.picture;
      }
    } else {
      return;
    }
    const auto here = std::find_if(list.begin(), list.end(), [&](const Photo& one) { return one.key == item->key; });
    if (here == list.end()) {
      platform.play(Sound::cancel);
      return;
    }
    const int index = static_cast<int>(here - list.begin());
    platform.play(Sound::ok);
    open_viewer(std::move(list), index);
  }
  // What the viewer shows in full size: `large` as soon as there is one.
  static std::string viewer_picture(const Photo& photo) {
    if (photo.large.empty()) return photo.path;
    if (photo.url.empty()) return photo.large;
    for (const char* ending : {".jpg", ".png"}) {
      if (file_exists(photo.large + ending)) return photo.large + ending;
    }
    return {};
  }
  void update_previews() {
    if (!preview_fetch.empty() && platform.art_download().state != ArtDownload::State::running) {
      preview_fetch.clear();
      viewer_file.reset();
    }
    if (!viewer_open && viewer.empty() && preview_fetch.empty() && !previews.empty()) {
      for (const std::string& stem : previews) {  // a megabyte for every ten themes
        std::remove((stem + ".jpg").c_str());
        std::remove((stem + ".png").c_str());
      }
      previews.clear();
    }
    if (preview_fetch.empty() && after_preview) std::exchange(after_preview, nullptr)();
    if (!viewer_open || viewer_idle < 0.4f || !preview_fetch.empty() || fetch || theme_fetch) return;
    const Photo& photo = viewer[static_cast<std::size_t>(viewer_index)];
    if (photo.url.empty() || !previews.insert(photo.large).second) return;
    ArtItem wanted;
    wanted.thumb = photo.path;
    wanted.url = photo.url;
    preview_fetch = photo.large;
    platform.art_fetch(wanted, photo.large);
  }

  void find_theme() {
    if (!catalogue) return;
    std::string text = catalogue->query.text;
    if (!platform.keyboard(S("Название темы", "Theme name"), text)) return;
    catalogue->query.text = text;
    ask_themes_anew();
  }

  Options catalogue_options(bool look) {
    Options out;
    if (!catalogue) return out;
    if (theme_fetch) {
      out.push_back({S("Остановить загрузку", "Stop the download"), [this] {
        if (!theme_fetch) return;
        theme_fetch->stopped = true;
        platform.art_stop_download();
      }});
    }
    if (look) out.push_back({S("Рассмотреть крупно", "View in large"), [this] { look_at_themes(); }});
    out.push_back({S("Найти по названию…", "Search by name…"), [this] { find_theme(); }});
    if (!catalogue->query.text.empty()) {
      out.push_back({S("Сбросить поиск", "Clear the search"), [this] {
        if (!catalogue) return;
        catalogue->query.text.clear();
        ask_themes_anew();
      }});
    }
    const auto order = [&](std::string label, ThemeQuery::Order value) {
      Option row;
      row.label = std::move(label);
      row.checked = catalogue->query.order == value;
      row.act = [this, value] {
        if (!catalogue) return;
        catalogue->query.order = value;
        ask_themes_anew();
      };
      out.push_back(std::move(row));
    };
    order(S("Самые скачиваемые", "Most downloaded"), ThemeQuery::Order::downloads);
    order(S("Популярные сейчас", "Trending"), ThemeQuery::Order::trending);
    order(S("Новые", "Newest"), ThemeQuery::Order::newest);
    order(S("Недавно обновлённые", "Recently updated"), ThemeQuery::Order::updated);
    Option kind;
    kind.label = S("Показывать", "Show");
    kind.more = [this] {
      Options rows;
      const std::array<std::string, 3> names{S("Все темы", "All themes"), S("Только динамические", "Only dynamic"),
                                             S("Только обычные", "Only still ones")};
      for (int i = 0; i < 3; ++i) {
        Option row;
        row.label = names[static_cast<std::size_t>(i)];
        row.checked = catalogue && catalogue->query.dynamic == i;
        row.act = [this, i] {
          if (!catalogue) return;
          catalogue->query.dynamic = i;
          ask_themes_anew();
        };
        rows.push_back(std::move(row));
      }
      return rows;
    };
    out.push_back(std::move(kind));
    return out;
  }

  void apply_theme_folder(const std::string& folder) {
    settings = with_theme(without_theme(settings), load_theme(folder, language_code(language())));
    settings_changed();
    show_notice(S("Тема включена", "Theme applied"));
  }

  void update_catalogue() {
    update_previews();
    if (catalogue && !in_level("catalogue")) {
      platform.art_cancel();
      catalogue.reset();
    }
    if (catalogue) {
      const std::size_t before = catalogue->found.size();
      const bool searching = platform.art_results(catalogue->found);
      if (before != catalogue->found.size() || searching != catalogue->searching) {
        if (catalogue->found.size() > before) catalogue->total = catalogue->found.back().total;
        catalogue->searching = searching;
        const int pages = (catalogue->total + kThemesPerPage - 1) / kThemesPerPage;
        if (!searching) catalogue->ended = catalogue->query.page >= pages;
        refresh();
      }
      Level* level = !stack.empty() && stack.back().id == "catalogue" ? &stack.back() : nullptr;
      if (level != nullptr && !catalogue->searching && !catalogue->ended &&
          level->selected + kGridColumns * 2 >= static_cast<int>(level->items.size())) {
        ++catalogue->query.page;
        ask_themes();
      }
      if (level != nullptr) {
        if (theme_fetch) {
          const int percent = platform.art_download().percent;
          level->status = S("Скачивание «", "Downloading \"") + theme_fetch->name + S("»", "\"") +
                          (percent > 0 ? " " + std::to_string(percent) + "%" : "…");
        } else if (theme_arrived) {
          level->status = S("Распаковка темы…", "Unpacking the theme…");
        } else if (catalogue->found.empty()) {
          level->status = catalogue->searching ? S("Загрузка списка…", "Loading the list…")
                          : S("Ничего не нашлось или нет интернета", "Nothing found, or no internet");
        } else {
          level->status = "themezer.net  ·  " + S("тем: ", "themes: ") + std::to_string(catalogue->total) +
                          S("  ·  A — скачать и включить  ·  Y — рассмотреть", "  ·  A: download and apply  ·  Y: view in large");
        }
      }
    }
    if (theme_fetch) {
      const ArtDownload::State state = platform.art_download().state;
      if (state != ArtDownload::State::running) {
        const ThemeFetch done = *std::exchange(theme_fetch, std::nullopt);
        if (state == ArtDownload::State::done) {
          theme_arrived = done;
        } else {
          std::remove((theme_folder(done.id) + ".p3t").c_str());
          show_notice(done.stopped ? S("Загрузка остановлена", "The download was stopped")
                                   : S("Не удалось скачать тему", "The theme could not be downloaded"));
        }
      }
    }
    if (theme_arrived && !unpacking && !scanning) {
      const std::string folder = theme_folder(theme_arrived->id);
      if (!file_exists(folder + "/theme.txt") && !theme_tried) {
        theme_tried = true;
        unpack_themes();
        return;
      }
      const ThemeFetch done = *std::exchange(theme_arrived, std::nullopt);
      theme_tried = false;
      if (!file_exists(folder + "/theme.txt")) {  // the reason has been shown
        std::remove((folder + ".p3t").c_str());
        return;
      }
      // Many themes carry no name of their own; the catalogue knows it.
      if (std::FILE* file = std::fopen((folder + "/theme.txt").c_str(), "a")) {
        const std::string name = Library::clean_folder_name(done.name);
        if (!name.empty()) std::fprintf(file, "name=%s\nname_ru=%s\n", name.c_str(), name.c_str());
        const std::string author = Library::clean_folder_name(done.author);
        if (!author.empty()) std::fprintf(file, "author=%s\n", author.c_str());
        std::fclose(file);
      }
      themes_changed();
      if (in_level("catalogue")) return apply_theme_folder(folder);
      refresh();
      show_notice(S("Тема скачана: ", "Theme downloaded: ") + done.name);
    }
  }
  bool theme_tried = false;

  // A downloaded or copied theme leaves the card.
  static void remove_tree(const std::string& folder) {
    for (const DirEntry& entry : list_directory(folder)) {
      const std::string path = folder + "/" + entry.name;
      entry.directory ? remove_tree(path) : static_cast<void>(std::remove(path.c_str()));
    }
    rmdir(folder.c_str());
  }
  void delete_theme(const std::string& folder, const std::string& name) {
    confirm(S("Удалить тему «", "Delete the theme \"") + name + S("» с SD-карты?", "\" from the SD card?"),
            S("Удалить", "Delete"), [this, folder] {
      if (unpacking || scanning) return show_notice(S("Подождите немного", "Wait a moment"));
      if (settings.theme == folder) settings = without_theme(settings);
      if (settings.icons == folder) settings.icons.clear();
      settings_changed();
      const std::string file = folder.substr(folder.rfind('/') + 1);
      for (const DirEntry& entry : list_directory(kThemeDir)) {
        if (!entry.directory && lower_extension(entry.name) == ".p3t" &&
            Library::clean_folder_name(entry.name.substr(0, entry.name.rfind('.'))) == file) {
          std::remove((std::string(kThemeDir) + "/" + entry.name).c_str());
        }
      }
      remove_tree(folder);
      themes_changed();
      refresh();
      show_notice(S("Тема удалена", "The theme is deleted"));
    });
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
      std::erase_if(picker->found, [this](const ArtItem& item) {
        if (!item.url.empty()) return false;
        std::vector<std::string>& games = picker->games;
        if (games.size() < 12 && std::find(games.begin(), games.end(), item.label) == games.end()) games.push_back(item.label);
        return true;
      });
      if (before != picker->found.size() || searching != picker->searching) {
        if (picker->searching && !searching) {
          picker->more = picker->found.size() >= static_cast<std::size_t>(picker->page * kStartupsPerPage * 2 / 3);
        }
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
      } else if (picker->found.empty() && !picker->games.empty()) {
        level->status = S("Для этого названия ничего нет. Похожие игры — в «Другая игра»",
                          "Nothing for this name. Similar games: see Another game");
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

  // How a folder shows its games. "All games" has a view of its own.
  void set_view(Level& level, bool all) const {
    const int view = all || settings.folder_view == 0 ? settings.game_view : settings.folder_view - 1;
    static constexpr std::array<Mode, 7> kModes{Mode::list, Mode::grid, Mode::cover, Mode::grid,
                                                Mode::grid, Mode::shelf, Mode::list};
    level.mode = kModes[static_cast<std::size_t>(view)];
    level.across = view == 3 ? 8 : view == 4 ? 3 : kGridColumns;
    level.compact = view == 6;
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
      set_view(level, name.empty());
      level.items = titles_in(name);
      level.rebuild = [this, name] { return titles_in(name); };
      return level;
    };
    return item;
  }

  Option view_option(int Settings::*field, std::vector<std::pair<int, std::string>> values) {
    Option view;
    view.label = S("Вид", "View");
    view.more = [this, field, values = std::move(values)] {
      Options views;
      for (const auto& [value, label] : values) {
        Option option;
        option.label = label;
        option.checked = settings.*field == value;
        option.act = [this, field, value = value] {
          settings.*field = value;
          settings_changed();
        };
        views.push_back(std::move(option));
      }
      return views;
    };
    return view;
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
        options.push_back(view_option(&Settings::game_view, view_values()));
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
        options.push_back(view_option(&Settings::folder_view, folder_view_values()));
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

  // ------------------------------------------------------------ trophies
  static constexpr const char* kTrophySeen = XMB_DATA_DIR "/cache/trophies.txt";  // when the newest known one was earned
  static constexpr float kTrophyNews = 4.5f;
  bool trophies_on() const { return !settings.trophy_user.empty() && !settings.trophy_key.empty(); }
  static Icon trophy_icon(const std::string& path) {
    Icon icon{path, false, true};
    icon.blank = "xmb/trophy";
    return icon;
  }
  void ask_trophies(TrophyAsk what, int game = 0) {
    platform.trophy_ask(what, game, settings.trophy_user, settings.trophy_key);
  }
  std::string trophy_trouble(const TrophyPage& page, bool due) const {
    if (due) return S("Загрузка списка…", "Loading the list…");
    if (page.state == TrophyPage::State::denied) {
      return S("RetroAchievements не принял имя или ключ. Проверьте их в настройках.",
               "RetroAchievements did not accept the name or the key. Check them in the settings.");
    }
    if (page.state == TrophyPage::State::failed) return S("Нет связи с retroachievements.org", "No connection to retroachievements.org");
    return S("Здесь появятся игры, в которые вы играли с RetroAchievements", "Games you played with RetroAchievements will be here");
  }
  std::string points_text(int points) const { return std::to_string(points) + S(" очк.", " pts"); }
  std::vector<Item> trophy_games() {
    std::vector<Item> out;
    for (const TrophyRow& game : trophies.games.rows) {
      Item item;
      item.key = "trophy-game:" + std::to_string(game.id);
      item.title = game.title;
      item.sub = game.text + "  ·  " + std::to_string(game.earned) + " / " + std::to_string(game.total);
      item.value = std::to_string(game.total > 0 ? game.earned * 100 / game.total : 0) + "%";
      item.icon = trophy_icon(game.icon);
      item.open = [this, id = game.id, name = game.title] {
        if (trophies.game.game != id) trophies.game = {};
        trophies.game.game = id;
        trophies.game_due = true;
        ask_trophies(TrophyAsk::game, id);
        Level level;
        level.id = "trophy-list";
        level.items = trophy_rows();
        level.rebuild = [this] { return trophy_rows(); };
        level.empty = trophy_trouble(trophies.game, true);
        return level;
      };
      out.push_back(std::move(item));
    }
    return out;
  }
  std::vector<Item> trophy_rows() {
    std::vector<Item> out;
    for (const TrophyRow& one : trophies.game.rows) {
      Item item;
      item.key = "trophy:" + std::to_string(one.id);
      item.title = one.title;
      item.sub = one.text;
      item.value = one.when.empty() ? points_text(one.points) : trophy_date(one.when);
      item.icon = trophy_icon(one.icon);
      item.act = [this, one] {
        Dialog box;
        box.icon = trophy_icon(one.icon);
        box.rows.emplace_back(S("Название", "Title"), one.title);
        std::string what = S("Условие", "Task");
        for (const std::string& line : wrap(kPanel, one.text, 900.0f)) box.rows.emplace_back(std::exchange(what, {}), line);
        box.rows.emplace_back(S("Очки", "Points"), std::to_string(one.points));
        box.rows.emplace_back(S("Получен", "Earned"), one.when.empty() ? S("Ещё нет", "Not yet") : trophy_date(one.when));
        box.buttons.push_back({S("ОК", "OK"), {}});
        open_dialog(std::move(box));
      };
      out.push_back(std::move(item));
    }
    return out;
  }
  // "2026-12-30 18:04:11", UTC.
  std::string trophy_date(const std::string& text) const {
    int year = 0, month = 0, day = 0, hour = 0, minute = 0;
    if (std::sscanf(text.c_str(), "%d-%d-%d%*c%d:%d", &year, &month, &day, &hour, &minute) != 5) return text;
    const std::chrono::sys_days days{std::chrono::year{year} / month / day};
    return date_text(static_cast<std::uint64_t>(days.time_since_epoch().count()) * 86400U + static_cast<std::uint64_t>(hour * 3600 + minute * 60));
  }
  void set_trophy_user(std::string Settings::*field, const std::string& title) {
    std::string text = settings.*field;
    if (!platform.keyboard(title, text)) return;
    std::erase_if(text, [](char c) { return static_cast<unsigned char>(c) <= ' '; });
    if (settings.*field == text) return;
    settings.*field = text;
    trophies.games = {};
    trophies.game = {};
    trophies.games_due = true;
    std::remove(kTrophySeen);
    settings_changed();
    if (!trophies_on()) return;
    trophies.ask_in = 0.0f;  // what is there already is not news
    trophies.tries = 0;
    trophies.check = true;
    ask_trophies(TrophyAsk::games);
    show_notice(S("Проверка имени и ключа…", "Checking the name and the key…"));
  }
  std::vector<Item> trophy_settings() {
    const Icon dot = sys("ps3/menu_drivers");
    std::vector<Item> out;
    Item user = action("trophy-user", S("Имя пользователя", "User name"),
                       S("Как на сайте retroachievements.org.", "As on retroachievements.org."), dot,
                       [this] { set_trophy_user(&Settings::trophy_user, S("Имя на RetroAchievements", "RetroAchievements user name")); });
    user.value = settings.trophy_user.empty() ? S("Не указано", "Not set") : settings.trophy_user;
    out.push_back(std::move(user));
    Item key = action("trophy-key", S("Ключ Web API", "Web API key"),
                      S("retroachievements.org → Settings → Keys. Пароль не нужен.",
                        "retroachievements.org → Settings → Keys. The password is not needed."), dot,
                      [this] { set_trophy_user(&Settings::trophy_key, S("Ключ Web API", "Web API key")); });
    key.value = settings.trophy_key.empty() ? S("Не указан", "Not set") : S("Указан", "Set");
    out.push_back(std::move(key));
    out.push_back(toggle("trophy-tab", S("Вкладка «Трофеи»", "Trophies tab"),
                         S("Ваши игры с RetroAchievements и их достижения.",
                           "Your games with RetroAchievements and their achievements."),
                         dot, &Settings::show_trophies));
    out.push_back(toggle("trophy-news", S("Новые трофеи", "New trophies"),
                         S("Показывает полученные трофеи, когда вы возвращаетесь из игры в меню.",
                           "Shows the trophies you earned when you come back from a game to the menu."),
                         dot, &Settings::trophy_news));
    return out;
  }
  void take_trophies(float dt) {
    if (trophies.ask_in >= 0.0f && trophies_on() && settings.trophy_news != 0 && !booting && !locked) {
      trophies.ask_in -= dt;
      if (trophies.ask_in < 0.0f) ask_trophies(TrophyAsk::recent);
    }
    // Asked for when the cursor comes to rest on the column.
    const bool here = trophies_on() && !booting && !locked && !columns.empty() && columns[static_cast<std::size_t>(category)].id == "trophies";
    const float before = trophies.seen_for;
    trophies.seen_for = here ? before + dt : 0.0f;
    if (before < 0.3f && trophies.seen_for >= 0.3f) ask_trophies(TrophyAsk::games);
    TrophyPage page;
    while (platform.trophy_page(page)) {
      if (page.ask == TrophyAsk::recent) {
        take_trophy_news(page);
        continue;
      }
      const bool all = page.ask == TrophyAsk::games;
      if (!all && page.game != trophies.game.game) continue;  // another one is open by now
      TrophyPage& mine = all ? trophies.games : trophies.game;
      (all ? trophies.games_due : trophies.game_due) = false;
      if (all && std::exchange(trophies.check, false)) {
        if (page.state == TrophyPage::State::ready) show_notice(S("RetroAchievements подключён", "RetroAchievements is connected"));
        else message("RetroAchievements", trophy_trouble(page, false));
      }
      if (page.state == TrophyPage::State::ready || mine.rows.empty()) mine = std::move(page);
      for (Level& level : stack) {
        if (!all && level.id == "trophy-list") level.empty = trophy_trouble(mine, false);
      }
      refresh();
    }
    int id = 0;
    std::string path;
    bool came = false;
    while (platform.trophy_icon(id, path)) {
      for (std::vector<TrophyRow>* rows : {&trophies.games.rows, &trophies.game.rows, &trophies.news}) {
        for (TrophyRow& row : *rows) {
          if (row.id == id && row.icon.empty()) row.icon = path;
        }
      }
      came = true;
    }
    if (came && (here || (!stack.empty() && stack.back().id == "trophy-list"))) refresh();
    if (trophies.news.empty() || booting || locked) return;
    if (trophies.news_time == 0.0f) platform.play(Sound::trophy);
    trophies.news_time += dt;
    if (trophies.news_time < kTrophyNews) return;
    trophies.news.erase(trophies.news.begin());
    trophies.news_time = 0.0f;
  }
  void take_trophy_news(TrophyPage& page) {
    if (page.state == TrophyPage::State::failed && ++trophies.tries < 3) trophies.ask_in = 10.0f;  // Wi-Fi may still be on its way
    if (page.state != TrophyPage::State::ready) return;
    std::string seen;
    if (std::ifstream file(kTrophySeen); file) std::getline(file, seen);
    std::string newest = seen;
    for (TrophyRow& row : page.rows) {
      newest = std::max(newest, row.when);
      if (!seen.empty() && row.when > seen && trophies.news.size() < 5) trophies.news.push_back(std::move(row));
    }
    if (newest.empty()) newest = "-";  // known from now on, and older than any date
    if (newest == seen) return;
    mkdir(XMB_DATA_DIR "/cache", 0777);
    std::ofstream(kTrophySeen) << newest << '\n';
  }

  // ---------------------------------------------------------------- apps
  std::vector<std::pair<int, std::string>> app_sort_values() const {
    return {{0, S("По последнему запуску", "Last started")},
            {1, S("По названию", "Title")},
            {2, S("По автору", "Author")},
            {3, S("Сначала новые файлы", "Newest files")}};
  }
  Options app_sort_options() {
    Options out;
    for (const auto& [value, label] : app_sort_values()) {
      Option option;
      option.label = label;
      option.checked = settings.app_sort == value;
      option.act = [this, value = value] {
        settings.app_sort = value;
        settings_changed();
        if (columns.empty() || !stack.empty()) return;
        active().selected = 0;
        active().position = 0.0f;
      };
      out.push_back(std::move(option));
    }
    return out;
  }
  void sort_apps() {
    const auto started = [this](const HomebrewInfo& app) {
      const auto found = app_starts.find(app.path);
      return found != app_starts.end() ? found->second : std::int64_t{0};
    };
    std::stable_sort(homebrew.begin(), homebrew.end(), [&](const HomebrewInfo& a, const HomebrewInfo& b) {
      if (settings.app_sort == 0 && started(a) != started(b)) return started(a) > started(b);
      if (settings.app_sort == 3 && a.changed != b.changed) return a.changed > b.changed;
      if (settings.app_sort == 2) {
        if (a.author.empty() != b.author.empty()) return b.author.empty();  // the unknown ones last
        if (const int order = compare_names(a.author, b.author); order != 0) return order < 0;
      }
      const int order = compare_names(a.name, b.name);
      return order != 0 ? order < 0 : a.path < b.path;
    });
  }
  // When each app was started: lines "seconds path".
  static constexpr const char* kAppStarts = XMB_DATA_DIR "/app_starts.txt";
  void read_app_starts() {
    std::FILE* file = std::fopen(kAppStarts, "r");
    if (file == nullptr) return;
    char line[1024];
    while (std::fgets(line, sizeof(line), file) != nullptr) {
      char* path = nullptr;
      const std::int64_t when = std::strtoll(line, &path, 10);
      std::string name = *path == ' ' ? path + 1 : "";
      while (!name.empty() && (name.back() == '\n' || name.back() == '\r')) name.pop_back();
      if (when > 0 && !name.empty()) app_starts[name] = when;
    }
    std::fclose(file);
  }
  void app_started(const std::string& path) {
    app_starts[path] = static_cast<std::int64_t>(std::time(nullptr));
    std::FILE* file = std::fopen(kAppStarts, "w");
    if (file == nullptr) return;
    for (const auto& [name, when] : app_starts) {
      std::fprintf(file, "%lld %s\n", static_cast<long long>(when), name.c_str());
    }
    std::fclose(file);
  }

  Item app_item(const HomebrewInfo& app) {
    Item item;
    item.key = "app:" + app.path;
    item.title = app.name;
    item.sub = app.author;
    if (!app.version.empty()) item.sub += (item.sub.empty() ? "" : "  ·  ") + app.version;
    const bool here = running_app() == app.path;
    item.running = here;
    if (here) item.sub = S("Приостановлено", "Suspended") + (item.sub.empty() ? "" : "  ·  " + item.sub);
    item.icon = app.icon.empty() ? sys("xmb/apps") : Icon{app.icon, false, true};
    item.act = [this, path = app.path] { launch_homebrew(path); };
    item.options = [this, app] {
      Options options;
      const bool here = running_app() == app.path;
      options.push_back({here ? S("Продолжить", "Resume") : S("Запустить", "Start"), [this, path = app.path] {
        launch_homebrew(path);
      }});
      if (here) {
        options.push_back({S("Закрыть", "Close"), [this] { close_running(); }});
      } else if (homebrew_host() != 0) {
        options.push_back({S("Запустить с малой памятью", "Start with little memory"), [this, path = app.path] {
          launch_small(path);
        }});
      }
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
      options.push_back(tab_option("app:" + app.path));
      Option sort;
      sort.label = S("Упорядочить", "Sort by");
      sort.more = [this] { return app_sort_options(); };
      options.push_back(std::move(sort));
      return options;
    };
    return item;
  }
  std::vector<Item> app_items() {
    std::vector<Item> out;
    sort_apps();
    for (const HomebrewInfo& app : homebrew) out.push_back(app_item(app));
    return out;
  }

  // ------------------------------------------------ games of older consoles
  static Icon rom_icon(int system) {
    return sys((std::string("roms/") + rom_systems()[static_cast<std::size_t>(system)].id).c_str());
  }
  Icon rom_cover(const Rom& rom) const {
    const auto own = own_icons.find(rom.id);
    const std::string& path = own != own_icons.end() ? own->second : rom.cover;
    return path.empty() ? rom_icon(rom.system) : Icon{path, false, true};
  }

  // Settings that are lists: "nes,psp" and "snes=snes9x,gba=mgba.nro".
  static std::vector<std::string> listed(const std::string& text) {
    std::vector<std::string> out;
    for (std::size_t at = 0; at < text.size();) {
      const std::size_t end = std::min(text.find(',', at), text.size());
      if (end > at) out.push_back(text.substr(at, end - at));
      at = end + 1;
    }
    return out;
  }
  static std::string joined(const std::vector<std::string>& parts) {
    std::string out;
    for (const std::string& part : parts) out += (out.empty() ? "" : ",") + part;
    return out;
  }
  bool rom_off(int system) const {
    const std::vector<std::string> off = listed(settings.rom_off);
    return std::find(off.begin(), off.end(), rom_systems()[static_cast<std::size_t>(system)].id) != off.end();
  }
  void set_rom_off(int system, bool value) {
    std::vector<std::string> off = listed(settings.rom_off);
    std::erase(off, std::string(rom_systems()[static_cast<std::size_t>(system)].id));
    if (value) off.emplace_back(rom_systems()[static_cast<std::size_t>(system)].id);
    settings.rom_off = joined(off);
    settings_changed();
  }

  // An emulator that is on the card.
  struct Emulator {
    std::string name;   // for the settings
    std::string label;
    std::string path;
    bool bare = false;  // see RomEmulator
  };
  std::vector<Emulator> emulators(int system) const {
    std::vector<Emulator> out;
    for (const RomEmulator& one : rom_systems()[static_cast<std::size_t>(system)].emulators) {
      if (one.core) {
        if (!rom_scan.cores.contains(one.id)) continue;
        out.push_back({one.id, std::string("RetroArch · ") + one.label,
                       std::string(kRetroArchDir) + "/cores/" + one.id + "_libretro_libnx.nro"});
        continue;
      }
      const std::string file = std::string(one.id) + ".nro";
      for (const HomebrewInfo& app : homebrew) {
        std::string name = app.path.substr(app.path.rfind('/') + 1);
        for (char& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (!name.starts_with(one.id)) continue;
        out.push_back({file, one.label, app.path, one.bare});
        break;
      }
    }
    for (const TicoModule& one : rom_scan.tico) {
      if (std::find(one.systems.begin(), one.systems.end(), system) == one.systems.end()) continue;
      out.push_back({"tico-" + one.id, "tico · " + one.name, one.path});
    }
    // The chosen one first.
    const std::string key = std::string(rom_systems()[static_cast<std::size_t>(system)].id) + "=";
    for (const std::string& choice : listed(settings.rom_emulators)) {
      if (!choice.starts_with(key)) continue;
      const auto at = std::find_if(out.begin(), out.end(), [&](const Emulator& one) { return key + one.name == choice; });
      if (at != out.end()) std::rotate(out.begin(), at, at + 1);
    }
    return out;
  }
  void set_emulator(int system, const std::string& name) {
    const std::string key = std::string(rom_systems()[static_cast<std::size_t>(system)].id) + "=";
    std::vector<std::string> all = listed(settings.rom_emulators);
    std::erase_if(all, [&](const std::string& one) { return one.starts_with(key); });
    all.push_back(key + name);
    settings.rom_emulators = joined(all);
    settings_changed();
  }

  std::vector<Item> rom_items(int system) {
    std::vector<Item> out;
    std::vector<Item> rest;
    const std::vector<Emulator> able = emulators(system);
    const std::string with = able.empty() ? S("Нет эмулятора", "No emulator") : able.front().label;
    for (const Rom& rom : rom_scan.roms) {
      if (rom.system != system || library.hidden(rom.id)) continue;
      Item item = rom_item(rom, with);
      (item.star ? out : rest).push_back(std::move(item));
    }
    std::move(rest.begin(), rest.end(), std::back_inserter(out));
    return out;
  }
  Item rom_item(const Rom& rom, const std::string& with) {
    Item item;
    item.key = rom_key(rom.id);
    item.title = rom.name;
    item.running = item.key == running_row();
    item.sub = item.running ? S("Приостановлена", "Suspended") + "  ·  " + with : with;
    item.icon = rom_cover(rom);
    item.title_id = rom.id;
    item.star = library.favorite(rom.id);
    item.act = [this, id = rom.id] { launch_rom(id); };
    item.options = [this, id = rom.id] { return rom_options(id); };
    return item;
  }

  void launch_rom(std::uint64_t id) {
    const Rom* rom = find_rom(id);
    if (rom == nullptr) return;
    if (rom_key(id) == running_row()) return resume_title();
    const std::vector<Emulator> able = emulators(rom->system);
    if (!able.empty()) return launch_homebrew(able.front().path, able.front().bare ? rom->path.substr(rom->path.find('/')) : rom->path);
    message(S("Нет эмулятора", "No emulator"), emulators_for(rom->system));
  }
  std::string emulators_for(int system) const {
    std::string known;
    for (const RomEmulator& one : rom_systems()[static_cast<std::size_t>(system)].emulators) {
      known += (known.empty() ? "" : ", ") + std::string(one.core ? "RetroArch · " : "") + one.label;
    }
    if (tico_plays(system)) known += std::string(known.empty() ? "" : ", ") + "tico";
    return S("SwitchXMB открывает игру в эмуляторе, который вы установили сами. Для этой консоли подойдёт: ",
             "SwitchXMB opens the game in an emulator you installed yourself. For this console it can be: ") + known;
  }

  Options rom_options(std::uint64_t id) {
    Options out;
    const Rom* rom = find_rom(id);
    if (rom == nullptr) return out;
    if (rom_key(id) == running_row()) {
      out.push_back({S("Продолжить", "Resume"), [this] { resume_title(); }});
      out.push_back({S("Закрыть игру", "Close the game"), [this] { close_running(); }});
    } else {
      out.push_back({S("Запустить", "Start"), [this, id] { launch_rom(id); }});
    }
    out.push_back({library.favorite(id) ? S("Открепить", "Unpin") : S("Закрепить", "Pin"), [this, id] {
      library.set_favorite(id, !library.favorite(id));
      library_changed();
    }});
    out.push_back(tab_option(rom_key(id)));
    const std::vector<Emulator> able = emulators(rom->system);
    if (able.size() > 1) {
      Option choice;
      choice.label = S("Эмулятор", "Emulator");
      choice.more = [this, able, system = rom->system] {
        Options rows;
        for (std::size_t n = 0; n < able.size(); ++n) {
          Option row{able[n].label, [this, system, name = able[n].name] { set_emulator(system, name); }};
          row.checked = n == 0;
          rows.push_back(std::move(row));
        }
        return rows;
      };
      out.push_back(std::move(choice));
    }
    out.push_back(artwork_option(id));
    if (!find_video(id).empty()) {
      out.push_back({S("Смотреть видео", "Watch the video"), [this, id] { open_cinema(id); }});
    }
    out.push_back({library.hidden(id) ? S("Вернуть в список", "Show") : S("Скрыть", "Hide"), [this, id] {
      const bool hide = !library.hidden(id);
      library.set_hidden(id, hide);
      library_changed();
      if (hide) show_notice(S("Скрыто. Вернуть: Настройки → Настройки игр", "Hidden. Restore it in Settings → Game Settings"));
    }});
    out.push_back({S("Информация", "Information"), [this, id] {
      if (const Rom* one = find_rom(id)) show_rom_info(*one);
    }});
    return out;
  }

  void show_rom_info(const Rom& rom) {
    char text[24];
    std::snprintf(text, sizeof(text), "%016llX", static_cast<unsigned long long>(rom.id));
    const std::vector<Emulator> able = emulators(rom.system);
    auto started = app_starts.find(rom.path);
    if (started == app_starts.end()) started = app_starts.find(rom.path.substr(rom.path.find('/')));
    Dialog box;
    box.icon = rom_cover(rom);
    box.rows = {{S("Название", "Title"), rom.name},
                {S("Консоль", "Console"), rom_systems()[static_cast<std::size_t>(rom.system)].name},
                {S("Эмулятор", "Emulator"), able.empty() ? S("Нет эмулятора", "No emulator") : able.front().label},
                {S("Последний запуск", "Last played"), date_text(started != app_starts.end() ? static_cast<std::uint64_t>(started->second) : 0)},
                {S("Файл", "File"), rom.path},
                {"ID", text}};
    open_dialog(std::move(box));
  }

  // Every console with its folder, the types of files and what opens them.
  std::vector<Item> rom_folders() {
    std::vector<Item> out;
    for (int n = 0; n < static_cast<int>(rom_systems().size()); ++n) {
      const RomSystem& one = rom_systems()[static_cast<std::size_t>(n)];
      const std::string all = one.folders;
      std::string sub = "/roms/" + all.substr(0, all.find('|')) + "  · ";
      for (const char* c = one.extensions; c[1] != '\0'; ++c) sub += *c == '|' ? std::string(" .") : std::string(1, *c);
      const std::vector<Emulator> able = emulators(n);
      Item item = action((std::string("folder-") + one.id).c_str(), one.name, std::move(sub), rom_icon(n),
                         [this, n] { message(rom_systems()[static_cast<std::size_t>(n)].name, emulators_for(n)); });
      item.value = able.empty() ? S("Нет эмулятора", "No emulator") : able.front().label;
      out.push_back(std::move(item));
    }
    return out;
  }

  std::vector<Item> rom_settings() {
    const Icon dot = sys("ps3/menu_drivers");
    std::vector<Item> out;
    out.push_back(toggle("rom-tabs", S("Вкладки консолей", "Console tabs"),
                         S("Каждая консоль, для которой есть игры, получает свою вкладку.",
                           "Every console you have games for gets a tab of its own."),
                         dot, &Settings::rom_tabs));
    if (settings.rom_tabs == 0) return out;
    out.push_back(folder("rom-folders", S("Куда класть игры", "Where the games go"),
                         S("В папку /roms на SD-карте, для каждой консоли своя.", "Into /roms on the SD card, a folder for each console."),
                         sys("icon_files_folder"), &Impl::rom_folders));
    Item covers = action("rom-covers", S("Скачивать обложки", "Download covers"),
                         S("Для игр без обложки. Название файла отправляется на steamgriddb.com (нужен ключ) и thumbnails.libretro.com.",
                           "For games without one. The name of the file is sent to steamgriddb.com (needs a key) and thumbnails.libretro.com."),
                         dot, [this] {
      settings.rom_covers = settings.rom_covers == 0 ? 1 : 0;
      settings_changed();
      settings.rom_covers != 0 ? ask_covers() : platform.cover_request({});
    });
    covers.value = settings.rom_covers != 0 ? S("Вкл.", "On") : S("Выкл.", "Off");
    out.push_back(std::move(covers));
    if (!roms_ready || !rom_scan.complete) {
      out.push_back(action("rom-wait", S("Поиск игр…", "Looking for games…"),
                           S("Первый раз лаунчер просматривает всю карту.", "The first time the whole card is searched."), sys("xmb/info"), {}));
      return out;
    }
    out.push_back(action("rom-again", S("Обновить список", "Look again"),
                         S("Заново просматривает всю карту памяти.", "Searches the whole card again."),
                         sys("xmb/restart"), [this] {
      roms_started = roms_ready = false;
      start_roms(true);
      refresh();
    }));
    if (rom_scan.archives > 0) {
      Item packed = action("rom-packed", S("Архивы", "Archives"),
                           S("Распакуйте их: эмулятор откроет только саму игру, например .nds, .iso или .cso.",
                             "Unpack them: the emulator opens only the game itself, such as .nds, .iso or .cso."),
                           sys("xmb/info"), {});
      packed.value = std::to_string(rom_scan.archives);
      out.push_back(std::move(packed));
    }
    if (rom_scan.roms.empty()) {
      out.push_back(action("rom-none", S("Игр не найдено", "No games found"),
                           S("Архивы и образы .chd, .cue, .pbp должны лежать в папке с названием консоли, например /roms/psp.",
                             "Archives and .chd, .cue, .pbp images must be in a folder named after the console, such as /roms/psp."),
                           sys("xmb/info"), {}));
      out.back().value = fit(kSub, rom_scan.other, 420.0f);
    }
    for (int n = 0; n < static_cast<int>(rom_systems().size()); ++n) {
      const auto count = std::count_if(rom_scan.roms.begin(), rom_scan.roms.end(), [n](const Rom& one) { return one.system == n; });
      if (count == 0) continue;
      const bool off = rom_off(n);
      const std::vector<Emulator> able = emulators(n);
      Item item = action(rom_column(n).c_str(), rom_systems()[static_cast<std::size_t>(n)].name,
                         count_text(static_cast<std::size_t>(count)) + "  ·  " + (able.empty() ? S("Нет эмулятора", "No emulator") : able.front().label),
                         rom_icon(n), [this, n, off] { set_rom_off(n, !off); });
      item.value = off ? S("Выкл.", "Off") : S("Вкл.", "On");
      out.push_back(std::move(item));
    }
    return out;
  }

  std::vector<Item> network_items() {
    std::vector<Item> out;
    out = internet_items();
    out.push_back(folder("bluetooth", "Bluetooth",
                         S("Беспроводные наушники, колонки и контроллеры.",
                           "Wireless headphones, speakers and controllers."),
                         badge("xmb/globe"), &Impl::bluetooth_items));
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

  static Icon photo_icon(const Photo& photo) {
    Icon icon{photo.path, false, true, 16.0f / 9.0f};
    icon.blank = photo.video ? "ps3/movies" : "ps3/images";
    icon.film = photo.video;
    return icon;
  }

  // `list` is one for the whole grid: a copy in every shot would take 85 MB for
  // 500 of them, more than the menu has.
  using Shots = std::shared_ptr<const std::vector<Photo>>;
  Item photo_item(const Shots& list, int index) {
    Item item;
    const Photo& photo = (*list)[static_cast<std::size_t>(index)];
    item.key = photo.path;
    item.title = photo_title(photo.path);
    item.icon = photo_icon(photo);
    item.act = [this, list, index] { open_viewer(*list, index); };
    if (photo.video) return item;
    item.options = [this, path = photo.path] {
      Options rows;
      rows.push_back({S("Поставить на фон меню", "Use as menu background"),
                      [this, path] { use_wallpaper(path); }});
      return rows;
    };
    return item;
  }

  // A grid of shots, opened from a row of the album.
  Item shots_row(const std::string& key, std::string title, std::vector<Photo> found) {
    const auto list = std::make_shared<const std::vector<Photo>>(std::move(found));
    Item item;
    item.key = key;
    item.title = std::move(title);
    const auto films = std::count_if(list->begin(), list->end(), [](const Photo& one) { return one.video; });
    const auto shots = static_cast<std::ptrdiff_t>(list->size()) - films;
    if (shots > 0) item.sub = S("Снимков: ", "Pictures: ") + std::to_string(shots);
    if (films > 0) {
      item.sub += (shots > 0 ? "  ·  " : "") + S("Видео: ", "Videos: ") + std::to_string(films);
    }
    item.icon = photo_icon(list->front());
    item.open = [this, list, key] {
      Level level;
      level.id = key;
      level.mode = Mode::grid;
      level.cell_aspect = 16.0f / 9.0f;
      level.items.reserve(list->size());
      for (std::size_t i = 0; i < list->size(); ++i) {
        level.items.push_back(photo_item(list, static_cast<int>(i)));
      }
      return level;
    };
    return item;
  }

  std::vector<Item> photo_items() {
    std::vector<Item> out;
    out.push_back(action("album", S("Открыть системный альбом", "Open the system album"),
                         S("Альбом консоли: отправка на телефон, обрезка видео, удаление.",
                           "The console's album: send to a phone, trim videos, delete.") + " " +
                             S("R + A: меню homebrew.", "R + A: the Homebrew Menu."),
                         sys("ps3/images"), [this] { run_action(SystemAction::album); }));
    if (photos.empty()) {
      out.push_back(action("album-empty",
                           photos_ready ? S("Снимков и видео пока нет", "No pictures or videos yet")
                                        : S("Чтение альбома…", "Reading the album…"),
                           photos_ready ? S("Кнопка «Снимок» в игре: нажать — фото, удерживать — видео.",
                                            "The Capture button in a game: press for a picture, hold for a video.")
                                        : std::string{},
                           sys("xmb/info"), {}));
      return out;
    }
    std::map<std::string, std::vector<Photo>, std::greater<>> days;
    std::vector<Photo> films;
    std::vector<Photo> shots;
    for (const Photo& photo : photos) {
      days[photo.day].push_back(photo);
      (photo.video ? films : shots).push_back(photo);
    }
    if (!shots.empty() && days.size() > 1) out.push_back(shots_row("pictures", S("Все снимки", "All pictures"), shots));
    if (!films.empty() && days.size() > 1) out.push_back(shots_row("videos", S("Все видео", "All videos"), films));
    for (const auto& [day, list] : days) {
      out.push_back(shots_row("day:" + day, day.substr(8) + "." + day.substr(5, 2) + "." + day.substr(0, 4), list));
    }
    return out;
  }

  // ---- photos and videos over the whole screen
  bool watching() const {
    return viewer_open && viewer[static_cast<std::size_t>(viewer_index)].video;
  }
  // The grid keeps small copies under the plain path.
  static std::string full_size(const std::string& path) { return path + std::string(TextureStore::kFull); }

  void open_viewer(std::vector<Photo> list, int index) {
    if (list.empty()) return;
    viewer = std::move(list);
    viewer_index = index;
    viewer_open = true;
    viewer_idle = 0.0f;
    viewer_file.reset();
  }

  void close_viewer() {
    const Photo& photo = viewer[static_cast<std::size_t>(viewer_index)];
    const std::string& path = photo.key.empty() ? photo.path : photo.key;
    Level& level = active();
    const auto same = std::find_if(level.items.begin(), level.items.end(),
                                   [&](const Item& item) { return item.key == path; });
    if (same != level.items.end()) level.selected = static_cast<int>(same - level.items.begin());
    video_path.clear();
    viewer_open = false;
    platform.play(Sound::cancel);
  }

  void pause_film() {
    if (video.ended()) {
      video.pause(false);
      video.seek(0.0);
    } else {
      video.pause(!video.paused());
    }
    platform.play(Sound::ok);
  }

  // -------------------------------------------------------------- player
  const Song* song_now() const {
    return playing.empty() || order.empty()
               ? nullptr
               : &queue[static_cast<std::size_t>(order[static_cast<std::size_t>(order_at)])];
  }

  void start_song() {
    const Song& song = queue[static_cast<std::size_t>(order[static_cast<std::size_t>(order_at)])];
    playing = song.path;
    paused = false;
    player_song = song;
    player_line = song.artist;
    player_album = song.album;
    if (!song.year.empty()) player_album += (player_album.empty() ? "" : "  ·  ") + song.year;
    player_blank = cover_icon({}, song.album + song.artist);
    update_places();
    platform.music_stop();
    audio.play(playing, [this] { platform.prepare_worker(); });
    audio.pause(held);
    refresh();
  }

  static std::string song_line(const Song& song) {
    return song.artist.empty() ? song.title : song.title + " — " + song.artist;
  }

  // `first` is played first, -1 = any song.
  void shuffle_order(int first) {
    std::shuffle(order.begin(), order.end(), dice);
    const auto found = std::find(order.begin(), order.end(), first);
    if (found != order.end()) std::swap(*found, order.front());
    order_at = 0;
  }

  void play_songs(std::vector<Song> songs, int start) {
    if (songs.empty()) return;
    queue = std::move(songs);
    order.resize(queue.size());
    std::iota(order.begin(), order.end(), 0);
    order_at = std::clamp(start, 0, static_cast<int>(queue.size()) - 1);
    if (settings.music_shuffle != 0) shuffle_order(order_at);
    failures = 0;
    start_song();
  }
  void shuffle_songs(std::vector<Song> songs) {
    if (songs.empty()) return;
    settings.music_shuffle = 1;
    keep_settings();
    const int first = static_cast<int>(dice() % songs.size());
    play_songs(std::move(songs), first);
    player_open = true;
  }

  void set_shuffle(bool on) {
    settings.music_shuffle = on ? 1 : 0;
    keep_settings();
    if (order.empty()) return;
    const int now = order[static_cast<std::size_t>(order_at)];
    std::iota(order.begin(), order.end(), 0);
    order_at = now;
    if (on) shuffle_order(now);
    update_places();
  }
  void set_repeat(int mode) {
    settings.music_repeat = mode;
    keep_settings();
    update_places();
  }
  // "3 / 12" and the next song, after the order changed.
  void update_places() {
    if (order.empty()) return;
    player_place = std::to_string(order_at + 1) + " / " + std::to_string(order.size());
    player_next.clear();
    if (order.size() > 1 && (settings.music_repeat == 1 || order_at + 1 < static_cast<int>(order.size()))) {
      const std::size_t next = static_cast<std::size_t>(order_at + 1) % order.size();
      player_next = song_line(queue[static_cast<std::size_t>(order[next])]);
    }
  }

  // After the current song, or at the end of the queue.
  void enqueue(std::vector<Song> songs, bool next) {
    if (songs.empty()) return;
    if (playing.empty()) return play_songs(std::move(songs), 0);
    std::size_t at = next ? static_cast<std::size_t>(order_at) + 1 : order.size();
    const std::size_t count = songs.size();
    for (Song& song : songs) {
      order.insert(order.begin() + static_cast<std::ptrdiff_t>(at++), static_cast<int>(queue.size()));
      queue.push_back(std::move(song));
    }
    update_places();
    show_notice(S("Добавлено в очередь: ", "Added to the queue: ") + std::to_string(count));
  }

  // `asked`: by the user, not because the song is over.
  void skip(int by, bool asked) {
    if (order.empty()) return;
    const int count = static_cast<int>(order.size());
    if (asked || settings.music_repeat != 2) {
      order_at += by;
      if (order_at >= count && !asked && settings.music_repeat == 0) return stop_player();
      order_at = (order_at + count) % count;
    }
    start_song();
  }
  void previous() { audio.position() > 3.0 ? audio.seek(0.0) : skip(-1, true); }

  void toggle_pause() {
    paused = !paused;
    audio.pause(paused || held);
  }

  // ------------------------------------ the player while the menu is away
  static constexpr const char* kMusicFile = XMB_DATA_DIR "/system/music.txt";
  static constexpr std::array<float, 4> kLoud{0.0f, 0.27f, 0.58f, 1.0f};

  void leave_music() {
    if (playing.empty() || !serves()) return;
    home::Playlist list;
    for (const int i : order) list.songs.push_back(queue[static_cast<std::size_t>(i)].path);
    list.at = order_at;
    list.position = audio.position();
    list.volume = kLoud[static_cast<std::size_t>(settings.music_volume)];
    list.repeat = settings.music_repeat;
    list.paused = paused || settings.music_in_games == 0;  // silent, but not forgotten
    audio.stop();
    if (!home::save_playlist(kMusicFile, list)) log_line("[music] could not be left to the service");
  }

  // The names come from the library, so wait for it, but not for ever.
  void take_music(const HomeMenu& now) {
    if (music_taken || !interactive()) return;
    if (locked && lock_resumes) return;  // it goes on into the game without a break
    if (now.music == home::Music::playing) {
      if (music_asked || (!music_ready && time < 6.0)) return;
      music_asked = true;
      platform.take_music_back();
    } else if (now.music == home::Music::handed_over) {
      music_taken = true;
      home::Playlist list;
      const bool good = home::load_playlist(kMusicFile, list);
      std::remove(kMusicFile);
      if (!good || !playing.empty()) return;
      queue.clear();
      for (const std::string& path : list.songs) {
        const auto known = song_at.find(path);
        if (known != song_at.end()) {
          queue.push_back(music.songs[static_cast<std::size_t>(known->second)]);
          continue;
        }
        Song song;
        song.path = path;
        song.title = path.substr(path.rfind('/') + 1);
        song.title = song.title.substr(0, song.title.rfind('.'));
        queue.push_back(std::move(song));
      }
      order.resize(queue.size());
      std::iota(order.begin(), order.end(), 0);
      order_at = list.at;
      failures = 0;
      start_song();
      audio.seek(list.position);
      paused = list.paused;
      audio.pause(paused || held);
    }
  }

  // ---------------------------------------------------------- lock screen
  // Called when the console goes to sleep: the screen is black from now on, what
  // is behind it shows after waking up.
  void lock() {
    dark_t = 1.0f;
    if (show.home) show = {};
    if (dark) light_up();  // the console sleeps now, its own way
    if (settings.lock_screen == 0) return;
    locked = true;
    lock_t = 1.0f;
    lock_in = 0.0f;
    idle = 0.0f;
    close_panels();
    // Only the background waits behind it: nothing of a game is loaded or shown.
    if (watching()) viewer_open = false;
    cinema = false;
    cinema_t = 0.0f;
    stop_video();
  }
  void unlock() {
    if (!locked) return;
    locked = false;
    platform.play(Sound::ok);
    if (lock_resumes) {  // woke up in a game: back to it
      leave_music();
      platform.resume_title();
      launched = true;
      launched_time = 0.0f;
      launch_t = 1.0f;
    }
    lock_resumes = false;
  }
  // Games and the standard menu are sent to sleep by the system. On the console
  // it left this menu on for a whole night, so the menu keeps the time itself.
  static constexpr float kLockIdle = 30.0f;
  void update_idle(float dt) {
    if (!platform.home().active || exit || launched || dark) return;
    if (kept_awake && !locked && !music_stays()) idle = 0.0f;
    idle += dt;
    if (idle < kLockIdle) return;
    if (!locked) {
      if (idle < idle_check) return;
      idle_check = idle + 5.0f;
      const int after = platform.sleep_after();
      // A moment later than the system, which knows more: downloads, for one.
      if (after <= 0 || idle < static_cast<float>(after) + 10.0f) return;
    }
    log_line("[xmb] nobody here for %.0f s%s: sleep", static_cast<double>(idle), locked ? ", locked" : "");
    touched();
    if (music_stays()) return go_dark(false);
    platform.run(SystemAction::sleep, {});
  }
  // ---- music with the screen off. Nothing is drawn then and the main loop
  // rests; the processor only decodes the song.
  bool music_plays() const { return !playing.empty() && !paused && !held; }
  // The power button turns only the screen off. Outside of the HOME menu's
  // place that button belongs to the system.
  bool music_stays() const {
    const HomeMenu& home = platform.home();
    return settings.music_dark != 0 && music_plays() && home.active && !home.old_service && !lock_resumes;
  }
  void go_dark(bool by_hand) {
    if (dark) return;
    log_line("[xmb] screen off, the music plays on");
    lock();
    dark = true;
    dark_by_hand = by_hand;
    dark_ends = false;
    dark_for = dark_silent = 0.0f;
    platform.backlight(false);
  }
  void light_up() {
    if (!dark) return;
    log_line("[xmb] screen on after %.0f s", static_cast<double>(dark_for));
    dark = dark_by_hand = false;
    dark_t = 1.0f;
    platform.backlight(true);
    touched();
  }
  void update_dark(float dt) {
    if (const std::uint32_t keys = platform.home().power_keys; keys != power_keys) {
      power_keys = keys;
      if (dark) {
        light_up();
      } else if (music_stays()) {
        go_dark(false);
      } else {
        platform.run(SystemAction::sleep, {});  // the song ended at this very moment
      }
    }
    if (!dark) return;
    dark_for += dt;
    dark_silent = music_plays() ? 0.0f : dark_silent + dt;
    static constexpr std::array<float, 5> kLongest{3600.0f, 1800.0f, 3600.0f, 10800.0f, 1.0e9f};
    const bool empty = device.battery >= 0 && device.battery <= 10 && !device.charging;
    if (dark_ends || (dark_silent < 20.0f && dark_for < kLongest[static_cast<std::size_t>(settings.music_dark)] && !empty)) return;
    dark_ends = true;
    log_line("[xmb] music with the screen off ends after %.0f s: %s", static_cast<double>(dark_for),
             empty ? "the battery is low" : dark_silent > 0.0f ? "it is over" : "long enough");
    if (!paused && !playing.empty()) toggle_pause();
    if (platform.home().active) {
      platform.run(SystemAction::sleep, {});
    } else {
      light_up();  // the system sends the console to sleep by itself
    }
  }
  void touched() {
    idle = 0.0f;
    idle_check = 0.0f;
  }
  void update_lock(float dt) {
    const HomeOptions wanted{settings.lock_screen == 2, dark || music_stays(), dark};
    if (platform.home().active && home_told != wanted) {
      home_told = wanted;
      platform.home_options(wanted);
    }
    approach(dark_t, 0.0f, dt, 5.0f);
    if (locked) {
      lock_in = std::min(1.0f, lock_in + dt / 0.6f);
    } else {
      approach(lock_t, 0.0f, dt, 7.0f);
    }
  }
  // Part `index` of the lock screen: how visible it is and how far from its place.
  struct LockPart {
    float alpha;
    float shift;
  };
  LockPart lock_part(int index) const {
    const float in = smooth(std::clamp((lock_in - 0.12f * static_cast<float>(index)) / 0.55f, 0.0f, 1.0f));
    const float out = smooth(lock_t);
    return {in * out, 34.0f * (1.0f - in) - 90.0f * (1.0f - out)};
  }
  // "Thursday, 18 December", or without the day of the week. Valid until the next call.
  std::array<char, 96> long_date_text{};
  const char* long_date(bool weekday) {
    static constexpr std::array<std::pair<const char*, const char*>, 12> kMonths{{
        {"января", "January"}, {"февраля", "February"}, {"марта", "March"}, {"апреля", "April"},
        {"мая", "May"}, {"июня", "June"}, {"июля", "July"}, {"августа", "August"},
        {"сентября", "September"}, {"октября", "October"}, {"ноября", "November"}, {"декабря", "December"}}};
    static constexpr std::array<std::pair<const char*, const char*>, 7> kDays{{
        {"Воскресенье", "Sunday"}, {"Понедельник", "Monday"}, {"Вторник", "Tuesday"}, {"Среда", "Wednesday"},
        {"Четверг", "Thursday"}, {"Пятница", "Friday"}, {"Суббота", "Saturday"}}};
    const auto& month = kMonths[static_cast<std::size_t>(std::clamp(clock.tm_mon, 0, 11))];
    const auto& day = kDays[static_cast<std::size_t>(std::clamp(clock.tm_wday, 0, 6))];
    auto& date = long_date_text;
    // Every language puts the parts in its own order.
    std::size_t end = 0;
    const auto add = [&](std::string_view part) {
      const std::size_t length = std::min(part.size(), date.size() - 1 - end);
      std::memcpy(date.data() + end, part.data(), length);
      end += length;
    };
    char number[8];
    std::snprintf(number, sizeof(number), "%d", clock.tm_mday);
    for (std::string_view order = L("{day}, {date} {month}", "{day}, {month} {date}"); !order.empty();) {
      const std::size_t close = order[0] == '{' ? order.find('}') : std::string_view::npos;
      if (close == std::string_view::npos) {
        add(order.substr(0, 1));
        order.remove_prefix(1);
        continue;
      }
      const std::string_view part = order.substr(1, close - 1);
      if (part != "day" || weekday) add(part == "day" ? L(day.first, day.second) : part == "month" ? L(month.first, month.second) : number);
      order.remove_prefix(close + 1);
    }
    std::size_t first = 0;
    const auto idle = [&](std::size_t at) { return std::strchr(" ,()", date[at]) != nullptr; };
    if (!weekday) {  // what stood between it and the date
      while (first < end && idle(first)) ++first;
      while (end > first && idle(end - 1)) --end;
    }
    date[end] = '\0';
    return date.data() + first;
  }

  void draw_lock() {
    const float a = smooth(lock_t);
    if (a <= 0.004f) return;
    const rect screen{0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height)};
    if (scene.valid()) gfx->draw_target(scene, screen, blend_mode::alpha, a);
    // Darker towards the bottom, where the words are; the waves stay bright.
    const color clear{0.0f, 0.0f, 0.0f, 0.0f};
    const color dark{0.0f, 0.0f, 0.0f, 0.62f * a};
    const std::array<vertex, 6> shade{corner(0.0f, 420.0f * s, clear), corner(0.0f, 1080.0f * s, dark),
                                      corner(1920.0f * s, 420.0f * s, clear), corner(1920.0f * s, 420.0f * s, clear),
                                      corner(0.0f, 1080.0f * s, dark), corner(1920.0f * s, 1080.0f * s, dark)};
    gfx->draw_mesh(shade);

    constexpr float kLeft = 140.0f;
    constexpr float kRight = 1780.0f;
    char text[32];
    const int hour = settings.clock_24h != 0 ? clock.tm_hour : clock.tm_hour % 12 == 0 ? 12 : clock.tm_hour % 12;
    std::snprintf(text, sizeof(text), "%d:%02d", hour, clock.tm_min);
    const LockPart time_part = lock_part(0);
    draw_text(kLockClock, text, kLeft - 8.0f, 800.0f + time_part.shift, time_part.alpha);
    if (settings.clock_24h == 0) {
      draw_text(kBig, clock.tm_hour < 12 ? "AM" : "PM", kLeft + text_width(kLockClock, text) + 20.0f,
                800.0f + time_part.shift, 0.8f * time_part.alpha);
    }

    // A thin line fills up once a minute.
    const LockPart line = lock_part(1);
    const float y = 850.0f + line.shift;
    const float whole = kRight - kLeft;
    fill(kLeft, y, whole, 2.0f, color{1.0f, 1.0f, 1.0f, 0.20f * line.alpha});
    const float done = whole * std::min(1.0f, (static_cast<float>(clock.tm_sec) + 1.0f - std::clamp(status_timer, 0.0f, 1.0f)) / 60.0f);
    horizontal_gradient(kLeft, kLeft + done, y, y + 2.0f, color{1.0f, 1.0f, 1.0f, 0.25f * line.alpha},
                        color{1.0f, 1.0f, 1.0f, 0.95f * line.alpha});

    const LockPart under = lock_part(2);
    draw_text(kTitle, long_date(true), kLeft, 910.0f + under.shift, under.alpha);
    if (device.battery >= 0) {
      char date[96];
      std::snprintf(date, sizeof(date), device.charging ? L("Заряд %d%%, заряжается", "Battery %d%%, charging")
                                                        : L("Заряд %d%%", "Battery %d%%"), device.battery);
      draw_text(kPanel, date, kRight, 910.0f + under.shift, 0.85f * under.alpha, Align::right);
    }

    // What waits behind: the suspended game, else the song that plays.
    const LockPart side = lock_part(1);
    const bool game = running() != 0;
    if (!playing.empty()) {
      draw_lock_music(side.alpha, side.shift);
    } else if (game) {
      Icon icon;
      if (running_app().empty()) {
        icon = title_icon(running());
      } else if (const Rom* rom = running_rom()) {
        icon = rom_cover(*rom);
      } else {
        icon = sys("xmb/apps");
      }
      constexpr float kSize = 150.0f;
      const float top = 660.0f + side.shift;
      draw_icon(icon, kRight - kSize * 0.5f, top + kSize * 0.5f, kSize, side.alpha);
      const float right = kRight - kSize - 34.0f;
      draw_text(kSub, S("Приостановлено", "Suspended"), right, top + 62.0f, 0.75f * side.alpha, Align::right);
      draw_text(kTitle, fit(kTitle, running_name(), 620.0f), right, top + 104.0f, side.alpha, Align::right);
    }
    draw_text(kSub, L("Нажмите любую кнопку", "Press any button"), kLeft, 984.0f + lock_part(3).shift,
              lock_part(3).alpha * (0.62f + 0.22f * std::sin(static_cast<float>(time) * 2.2f)));
  }

  // A small window in the corner: cover, song, how far it is.
  void draw_lock_music(float alpha, float shift) {
    if (alpha <= 0.004f) return;
    constexpr float kW = 620.0f;
    constexpr float kH = 168.0f;
    constexpr float kX = 1780.0f - kW;
    const float y = 640.0f + shift;
    if (glass()) {
      pane(kX, y, kW, kH, 26.0f, alpha, 0.30f);
    } else {
      xmb::render::rounded_rect_style frame;
      frame.corner_radius = 36.0f * s;
      frame.border_width = 2.0f * s;
      frame.border_color = color{1.0f, 1.0f, 1.0f, 0.30f * alpha};
      gfx->draw_rounded_rect(box(kX, y, kW, kH), color{0.0f, 0.0f, 0.0f, 0.35f * alpha}, frame);
    }
    draw_icon(player_song.cover.empty() ? player_blank : Icon{player_song.cover, false, true}, kX + 84.0f, y + kH * 0.5f,
              124.0f, alpha);
    const float x = kX + 168.0f;
    const float end = kX + kW - 34.0f;
    draw_text(kPanel, fit(kPanel, player_song.title, end - x), x, y + 50.0f, alpha);
    const std::string& who = player_song.artist.empty() ? player_song.album : player_song.artist;
    draw_text(kSub, fit(kSub, paused ? S("Пауза", "Paused") : who, end - x), x, y + 84.0f, 0.75f * alpha);
    const double length = audio.duration();
    const float part = length > 0.0 ? clamp01(static_cast<float>(audio.position() / length)) : 0.0f;
    fill(x, y + 108.0f, end - x, 4.0f, color{1.0f, 1.0f, 1.0f, 0.22f * alpha});
    fill(x, y + 108.0f, (end - x) * part, 4.0f, color{1.0f, 1.0f, 1.0f, 0.92f * alpha});
    draw_text(kSmall, S("L / R  песня    Y  пауза", "L / R  song    Y  pause"), x, y + 144.0f, 0.62f * alpha);
  }

  void stop_player() {
    audio.stop();
    playing.clear();
    queue.clear();
    order.clear();
    order_at = 0;
    paused = false;
    player_open = false;
    focus_done = false;  // the music of the focused game may play again
    refresh();
  }

  void update_player(float dt) {
    audio.set_volume(kLoud[static_cast<std::size_t>(settings.music_volume)]);
    const bool film = watching() || (cinema && settings.video_sound != 0);
    if (film != held) {
      held = film;
      audio.pause(paused || held);
    }
    if (!playing.empty() && audio.failed()) {
      show_notice(S("Не удалось открыть: ", "Cannot play: ") + player_song.title);
      if (++failures >= static_cast<int>(order.size()) || settings.music_repeat == 2) {
        stop_player();
      } else {
        skip(1, false);
      }
    } else if (!playing.empty() && audio.ended()) {
      failures = 0;
      skip(1, false);
    }
    approach(player_t, player_open ? 1.0f : 0.0f, dt, 11.0f);
    const bool awake = (watching() && !video.paused() && !video.ended()) || cinema ||
                       (player_open && !paused) || music_stays() || (dark && !dark_ends);
    if (awake != kept_awake) {
      kept_awake = awake;
      platform.keep_awake(awake);
    }
  }

  void press_player(Button button, int repeat) {
    if (button == Button::left || button == Button::right) {
      const double by = repeat > 12 ? 15.0 : 5.0;
      audio.seek(audio.position() + (button == Button::right ? by : -by));
      return;
    }
    if (repeat != 0) return;
    switch (button) {
      case Button::a: toggle_pause(); break;
      case Button::b:
        player_open = false;
        platform.play(Sound::cancel);
        break;
      case Button::l: previous(); break;
      case Button::r: skip(1, true); break;
      case Button::y:
        set_shuffle(settings.music_shuffle == 0);
        show_notice(settings.music_shuffle != 0 ? S("Песни вперемешку", "Shuffle is on")
                                                : S("Песни по порядку", "Shuffle is off"));
        break;
      case Button::minus:
        set_repeat((settings.music_repeat + 1) % 3);
        show_notice(S("Повтор: ", "Repeat: ") + repeat_name(settings.music_repeat));
        break;
      case Button::up: toggle_favourite(playing); break;
      case Button::down: {
        Panel panel;
        panel.title = S("Очередь", "Queue");
        panel.options = queue_options();
        panel.selected = order_at;
        open_panel(std::move(panel));
        break;
      }
      case Button::x:
      case Button::plus: {
        Panel panel;
        panel.title = player_song.title;
        panel.options = player_options();
        open_panel(std::move(panel));
        break;
      }
      default: break;
    }
  }

  // Where the controls of the player are, 1920x1080 units.
  static constexpr float kPlayerX = 880.0f;
  static constexpr float kPlayerEnd = 1780.0f;
  static constexpr float kTimelineY = 560.0f;
  static constexpr float kControlsY = 690.0f;
  static constexpr std::array<float, 5> kControls{-320.0f, -165.0f, 0.0f, 165.0f, 320.0f};

  void tap_player(float x, float y) {
    if (std::abs(y - kTimelineY) < 45.0f && x > kPlayerX - 20.0f && x < kPlayerEnd + 20.0f) {
      audio.seek(audio.duration() * clamp01((x - kPlayerX) / (kPlayerEnd - kPlayerX)));
      return;
    }
    if (x < 150.0f && y > 900.0f) return press_player(Button::b, 0);
    if (std::abs(y - kControlsY) > 75.0f) return;
    static constexpr std::array kActions{Button::y, Button::l, Button::a, Button::r, Button::minus};
    for (std::size_t i = 0; i < kControls.size(); ++i) {
      if (std::abs(x - (kPlayerX + kPlayerEnd) * 0.5f - kControls[i]) < 75.0f) press_player(kActions[i], 0);
    }
  }

  std::string repeat_name(int mode) const {
    return mode == 0 ? S("выкл.", "off") : mode == 1 ? S("вся очередь", "whole queue") : S("одна песня", "one song");
  }

  Options queue_options() {
    Options rows;
    rows.reserve(order.size());
    for (std::size_t i = 0; i < order.size(); ++i) {
      Option row;
      row.label = song_line(queue[static_cast<std::size_t>(order[i])]);
      row.checked = static_cast<int>(i) == order_at;
      row.act = [this, i] {
        if (i >= order.size()) return;
        order_at = static_cast<int>(i);
        start_song();
      };
      rows.push_back(std::move(row));
    }
    return rows;
  }

  Options player_options() {
    Options rows;
    if (song_now() == nullptr) return rows;
    rows.push_back({S("Очередь", "Queue"), {}, [this] { return queue_options(); }});
    rows.push_back({S("Повтор", "Repeat"), {}, [this] {
      Options modes;
      for (int mode = 0; mode < 3; ++mode) {
        Option row;
        row.label = mode == 0   ? S("Выкл.", "Off")
                    : mode == 1 ? S("Вся очередь", "Whole queue")
                                : S("Одна песня", "One song");
        row.checked = settings.music_repeat == mode;
        row.act = [this, mode] { set_repeat(mode); };
        modes.push_back(std::move(row));
      }
      return modes;
    }});
    Option shuffle{S("Вперемешку", "Shuffle"), [this] { set_shuffle(settings.music_shuffle == 0); }};
    shuffle.checked = settings.music_shuffle != 0;
    rows.push_back(std::move(shuffle));
    for (Option& row : song_options(player_song, {}, false)) rows.push_back(std::move(row));
    if (music_plays()) rows.push_back({S("Погасить экран", "Turn the screen off"), [this] { go_dark(true); }});
    rows.push_back({S("Выключить музыку", "Stop the music"), [this] { stop_player(); }});
    return rows;
  }

  // ---- playlists
  static std::string favourites_file() { return playlist_file("Favourites"); }
  std::string playlist_name(const Playlist& list) const {
    return list.file == favourites_file() ? S("Избранное", "Favourites") : list.name;
  }
  Playlist* find_playlist(const std::string& file) {
    const auto found = std::find_if(playlists.begin(), playlists.end(),
                                    [&](const Playlist& list) { return list.file == file; });
    return found != playlists.end() ? &*found : nullptr;
  }
  Playlist& make_playlist(const std::string& name) {
    const std::string file = playlist_file(name);
    if (Playlist* list = find_playlist(file)) return *list;
    const auto own = std::find_if(playlists.begin(), playlists.end(), [&](const Playlist& list) {
      return !list.own || compare_names(list.name, name) > 0;
    });
    return *playlists.insert(own, Playlist{file, name, {}, true});
  }
  void store_playlist(const Playlist& list) {
    if (!save_playlist(list)) {
      show_notice(S("Не удалось записать на SD-карту", "Could not write to the SD card"));
    }
    refresh();
  }
  void find_favourites() {
    favourites.clear();
    if (const Playlist* list = find_playlist(favourites_file())) {
      favourites.insert(list->songs.begin(), list->songs.end());
    }
  }
  void toggle_favourite(const std::string& path) {
    if (path.empty()) return;
    Playlist& list = make_playlist("Favourites");
    const bool remove = favourites.contains(path);
    if (remove) {
      std::erase(list.songs, path);
    } else {
      list.songs.push_back(path);
    }
    find_favourites();
    show_notice(remove ? S("Убрано из избранного", "Removed from favourites")
                       : S("Добавлено в избранное", "Added to favourites"));
    store_playlist(list);
  }

  std::string ask_playlist_name(const std::string& initial) {
    std::string text = initial;
    if (!platform.keyboard(S("Название плейлиста", "Playlist name"), text)) return {};
    text = Library::clean_folder_name(text);
    if (!text.empty() && find_playlist(playlist_file(text)) != nullptr) {
      show_notice(S("Такой плейлист уже есть", "This playlist already exists"));
      return {};
    }
    return text;
  }

  Option add_to_playlist(const std::vector<Song>& songs) {
    return {S("Добавить в плейлист", "Add to a playlist"), {}, [this, songs] {
      const auto put = [this, songs](const std::string& name) {
        Playlist& list = make_playlist(name);
        for (const Song& song : songs) {
          if (std::find(list.songs.begin(), list.songs.end(), song.path) == list.songs.end()) {
            list.songs.push_back(song.path);
          }
        }
        find_favourites();
        show_notice(S("Добавлено в «", "Added to “") + playlist_name(list) + S("»", "”"));
        store_playlist(list);
      };
      Options rows;
      for (const Playlist& list : playlists) {
        if (list.own) rows.push_back({playlist_name(list), [put, name = list.name] { put(name); }});
      }
      rows.push_back({S("Новый плейлист…", "New playlist…"), [this, put] {
        const std::string name = ask_playlist_name({});
        if (!name.empty()) put(name);
      }});
      return rows;
    }};
  }

  // ---- lists of songs
  std::vector<Song> pick(const std::vector<int>& list) const {
    std::vector<Song> out;
    out.reserve(list.size());
    for (const int n : list) out.push_back(music.songs[static_cast<std::size_t>(n)]);
    return out;
  }

  // A picture, or a coloured tile with a note.
  static Icon cover_icon(const std::string& path, const std::string& name) {
    Icon icon{path, false, true};
    icon.blank = "ps3/music";
    if (!path.empty()) return icon;
    unsigned hash = 2166136261u;
    for (const char c : name) hash = (hash ^ static_cast<unsigned char>(c)) * 16777619u;
    const float hue = static_cast<float>(hash % 360u) / 60.0f;
    const auto tone = [&](float shift, float bright) {
      const float at = std::fmod(hue + shift, 6.0f);
      return (0.45f + 0.55f * clamp01(std::abs(at - 3.0f) - 1.0f)) * bright;
    };
    icon.colors = std::array<Rgb, 2>{Rgb{tone(0.0f, 0.62f), tone(4.0f, 0.62f), tone(2.0f, 0.62f)},
                                     Rgb{tone(0.0f, 0.30f), tone(4.0f, 0.30f), tone(2.0f, 0.30f)}};
    icon.samples = {icon_path("ps3/music")};
    icon.white = true;
    return icon;
  }

  static std::string clock_text(double seconds) {
    const int all = std::max(0, static_cast<int>(seconds));
    char text[24];
    if (all >= 3600) {
      std::snprintf(text, sizeof(text), "%d:%02d:%02d", all / 3600, all / 60 % 60, all % 60);
    } else {
      std::snprintf(text, sizeof(text), "%d:%02d", all / 60, all % 60);
    }
    return text;
  }
  static std::string joined(const std::string& a, const std::string& b) {
    return a.empty() ? b : b.empty() ? a : a + "  ·  " + b;
  }
  std::string song_count(std::size_t count) const { return S("Песен: ", "Songs: ") + std::to_string(count); }
  std::string artist_name(const std::string& name) const {
    return name.empty() ? S("Неизвестный исполнитель", "Unknown artist") : name;
  }

  Options song_options(const Song& song, const std::string& playlist, bool queueing = true) {
    Options rows;
    if (queueing) {
      rows.push_back({S("Играть следующей", "Play next"), [this, song] { enqueue({song}, true); }});
      rows.push_back({S("Добавить в очередь", "Add to the queue"), [this, song] { enqueue({song}, false); }});
    }
    rows.push_back({favourites.contains(song.path) ? S("Убрать из избранного", "Remove from favourites")
                                                   : S("В избранное", "Add to favourites"),
                    [this, path = song.path] { toggle_favourite(path); }});
    rows.push_back(add_to_playlist({song}));
    const Playlist* list = find_playlist(playlist);
    if (list != nullptr && list->own && playlist != favourites_file()) {
      rows.push_back({S("Убрать из плейлиста", "Remove from the playlist"), [this, playlist, path = song.path] {
        Playlist* from = find_playlist(playlist);
        if (from == nullptr) return;
        std::erase(from->songs, path);
        store_playlist(*from);
      }});
    }
    const std::string key = album_key(song);
    if (find_album(key) != nullptr) {
      rows.push_back({S("Перейти к альбому", "Go to the album"), [this, key] {
        if (find_album(key) == nullptr) return;
        player_open = false;
        open_level(album_level(key));
      }});
    }
    if (!song.artist.empty() && find_group(false, song.artist) != nullptr) {
      rows.push_back({S("Перейти к исполнителю", "Go to the artist"), [this, name = song.artist] {
        if (find_group(false, name) == nullptr) return;
        player_open = false;
        open_level(group_level(false, name));
      }});
    }
    return rows;
  }

  Options songs_options(const std::vector<int>& list) {
    const std::vector<Song> songs = pick(list);
    Options rows;
    if (songs.empty()) return rows;
    rows.push_back({S("Слушать", "Play"), [this, songs] {
      play_songs(songs, 0);
      player_open = true;
    }});
    rows.push_back({S("Слушать вперемешку", "Shuffle play"), [this, songs] { shuffle_songs(songs); }});
    rows.push_back({S("Играть следующими", "Play next"), [this, songs] { enqueue(songs, true); }});
    rows.push_back({S("Добавить в очередь", "Add to the queue"), [this, songs] { enqueue(songs, false); }});
    rows.push_back(add_to_playlist(songs));
    return rows;
  }

  // Rows of one list. An album shows its cover once, on the right.
  std::vector<Item> song_rows(std::vector<int> list, const Album* album, const std::string& playlist) {
    std::vector<Item> out;
    const auto shared = std::make_shared<const std::vector<int>>(std::move(list));
    const std::string cover = album != nullptr ? album->cover : std::string{};
    if (shared->size() > 1) {
      Item item;
      item.key = "shuffle";
      item.title = S("Слушать вперемешку", "Shuffle play");
      int seconds = 0;
      for (const int n : *shared) seconds += music.songs[static_cast<std::size_t>(n)].seconds;
      item.sub = joined(song_count(shared->size()), clock_text(seconds));
      item.icon = sys("player/shuffle");
      item.cover = cover;
      item.act = [this, shared] { shuffle_songs(pick(*shared)); };
      out.push_back(std::move(item));
    }
    for (std::size_t i = 0; i < shared->size(); ++i) {
      const Song& song = music.songs[static_cast<std::size_t>((*shared)[i])];
      Item item;
      item.key = song.path;
      item.title = song.title;
      if (album != nullptr) {
        if (song.track > 0) item.title = std::to_string(song.track) + ".  " + item.title;
        if (song.artist != album->artist) item.sub = song.artist;
        item.icon = sys("ps3/music");
        item.cover = cover;
      } else {
        item.sub = joined(song.artist, song.album);
        item.icon = cover_icon(song.cover, song.album + song.artist);
      }
      item.value = song.seconds > 0 ? clock_text(song.seconds) : std::string{};
      item.live = playing == song.path;
      item.star = favourites.contains(song.path);
      item.act = [this, shared, i, path = song.path] {
        if (playing != path) play_songs(pick(*shared), static_cast<int>(i));
        player_open = true;
      };
      item.options = [this, song, playlist] { return song_options(song, playlist); };
      out.push_back(std::move(item));
    }
    return out;
  }

  Level songs_level(std::string id, std::function<std::vector<Item>()> build, std::string empty = {}) {
    Level level;
    level.id = std::move(id);
    level.empty = std::move(empty);
    level.items = build();
    level.rebuild = std::move(build);
    for (std::size_t i = 0; i < level.items.size(); ++i) {  // the song that plays, else the first one
      if (level.items[i].live) level.selected = static_cast<int>(i);
    }
    if (level.selected == 0 && level.items.size() > 1) level.selected = 1;
    return level;
  }

  const Album* find_album(const std::string& key) const {
    const auto found = std::find_if(music.albums.begin(), music.albums.end(),
                                    [&](const Album& album) { return album.key == key; });
    return found != music.albums.end() ? &*found : nullptr;
  }
  const MusicGroup* find_group(bool genres, const std::string& name) const {
    const std::vector<MusicGroup>& list = genres ? music.genres : music.artists;
    const auto found = std::find_if(list.begin(), list.end(),
                                    [&](const MusicGroup& group) { return group.name == name; });
    return found != list.end() ? &*found : nullptr;
  }

  Level album_level(const std::string& key) {
    return songs_level("music-album", [this, key] {
      const Album* album = find_album(key);
      return album != nullptr ? song_rows(album->songs, album, {}) : std::vector<Item>{};
    });
  }

  Item album_item(const Album& album, bool row) {
    Item item;
    item.key = "album:" + album.key;
    item.title = album.name;
    item.sub = joined(album.artist.empty() ? S("Разные исполнители", "Various artists") : album.artist, album.year);
    if (row) item.sub = joined(item.sub, song_count(album.songs.size()));
    item.icon = cover_icon(album.cover, album.name + album.artist);
    item.open = [this, key = album.key] { return album_level(key); };
    item.options = [this, key = album.key] {
      const Album* now = find_album(key);
      return now != nullptr ? songs_options(now->songs) : Options{};
    };
    return item;
  }

  std::vector<Item> album_items() {
    std::vector<Item> out;
    for (const Album& album : music.albums) out.push_back(album_item(album, false));
    return out;
  }

  // All albums of an artist or a genre.
  std::vector<Item> group_rows(bool genres, const std::string& name) {
    const MusicGroup* group = find_group(genres, name);
    if (group == nullptr) return {};
    if (group->albums.empty()) return song_rows(group->songs, nullptr, {});
    std::vector<Item> out;
    Item all;
    all.key = "all";
    all.title = S("Все песни", "All songs");
    all.sub = song_count(group->songs.size());
    all.icon = sys("ps3/music");
    all.open = [this, genres, name] {
      return songs_level("music-songs", [this, genres, name] {
        const MusicGroup* now = find_group(genres, name);
        return now != nullptr ? song_rows(now->songs, nullptr, {}) : std::vector<Item>{};
      });
    };
    all.options = [this, songs = group->songs] { return songs_options(songs); };
    out.push_back(std::move(all));
    for (const int n : group->albums) {
      out.push_back(album_item(music.albums[static_cast<std::size_t>(n)], true));
    }
    return out;
  }
  Level group_level(bool genres, const std::string& name) {
    return songs_level(genres ? "music-genre" : "music-artist",
                       [this, genres, name] { return group_rows(genres, name); });
  }

  std::vector<Item> group_items(bool genres) {
    std::vector<Item> out;
    for (const MusicGroup& group : genres ? music.genres : music.artists) {
      Item item;
      item.key = "group:" + group.name;
      item.title = genres ? group.name : artist_name(group.name);
      item.sub = song_count(group.songs.size());
      if (!group.albums.empty()) {
        item.sub = joined(S("Альбомов: ", "Albums: ") + std::to_string(group.albums.size()), item.sub);
      }
      std::string cover;
      for (const int n : group.albums) {
        if (cover.empty()) cover = music.albums[static_cast<std::size_t>(n)].cover;
      }
      item.icon = cover_icon(cover, group.name);
      item.open = [this, genres, name = group.name] { return group_level(genres, name); };
      item.options = [this, genres, name = group.name] {
        const MusicGroup* now = find_group(genres, name);
        return now != nullptr ? songs_options(now->songs) : Options{};
      };
      out.push_back(std::move(item));
    }
    return out;
  }
  std::vector<Item> artist_items() { return group_items(false); }
  std::vector<Item> genre_items() { return group_items(true); }

  std::vector<Item> all_song_items() {
    std::vector<int> all(music.songs.size());
    std::iota(all.begin(), all.end(), 0);
    return song_rows(std::move(all), nullptr, {});
  }

  std::vector<int> playlist_songs(const Playlist& list) const {
    std::vector<int> out;
    for (const std::string& path : list.songs) {
      const auto found = song_at.find(path);
      if (found != song_at.end()) out.push_back(found->second);
    }
    return out;
  }

  std::vector<Item> playlist_items() {
    std::vector<Item> out;
    out.push_back(action("new-playlist", S("Создать плейлист", "Create a playlist"),
                         S("Песни добавляются кнопкой X на песне, альбоме или исполнителе.",
                           "Add songs with X on a song, an album or an artist."),
                         sys("ps3/add"), [this] {
      const std::string name = ask_playlist_name({});
      if (!name.empty()) store_playlist(make_playlist(name));
    }));
    for (const Playlist& list : playlists) {
      const std::vector<int> songs = playlist_songs(list);
      if (songs.empty() && list.file == favourites_file()) continue;
      Item item;
      item.key = list.file;
      item.title = playlist_name(list);
      item.sub = song_count(songs.size());
      std::string cover;
      for (const int n : songs) {
        if (cover.empty()) cover = music.songs[static_cast<std::size_t>(n)].cover;
      }
      item.icon = cover_icon(cover, list.name);
      item.star = list.file == favourites_file();
      item.open = [this, file = list.file] {
        return songs_level("music-playlist", [this, file] {
          const Playlist* now = find_playlist(file);
          return now != nullptr ? song_rows(playlist_songs(*now), nullptr, file) : std::vector<Item>{};
        }, S("Здесь пока нет песен", "No songs here yet"));
      };
      item.options = [this, file = list.file] {
        const Playlist* now = find_playlist(file);
        if (now == nullptr) return Options{};
        Options rows = songs_options(playlist_songs(*now));
        if (!now->own || file == favourites_file()) return rows;
        rows.push_back({S("Переименовать", "Rename"), [this, file] {
          Playlist* old = find_playlist(file);
          const std::string name = old != nullptr ? ask_playlist_name(old->name) : std::string{};
          if (name.empty()) return;
          Playlist renamed = *old;
          renamed.name = name;
          renamed.file = playlist_file(name);
          if (!save_playlist(renamed)) {
            show_notice(S("Не удалось записать на SD-карту", "Could not write to the SD card"));
            return;
          }
          std::remove(file.c_str());
          *old = std::move(renamed);
          refresh();
        }});
        rows.push_back({S("Удалить плейлист", "Delete the playlist"), [this, file, name = now->name] {
          confirm(S("Удалить плейлист «", "Delete the playlist “") + name + S("»? Сами песни останутся.", "”? The songs stay."),
                  S("Удалить", "Delete"), [this, file] {
            std::remove(file.c_str());
            std::erase_if(playlists, [&](const Playlist& one) { return one.file == file; });
            refresh();
          });
        }});
        return rows;
      };
      out.push_back(std::move(item));
    }
    return out;
  }

  std::vector<Item> music_items() {
    std::vector<Item> out;
    if (song_now() != nullptr) {
      Item item;
      item.key = "now-playing";
      item.title = player_song.title;
      item.sub = joined(player_song.artist, player_song.album);
      item.value = S("Сейчас играет", "Now playing");
      item.icon = cover_icon(player_song.cover, player_song.album + player_song.artist);
      item.live = true;
      item.act = [this] { player_open = true; };
      item.options = [this] { return player_options(); };
      out.push_back(std::move(item));
    }
    if (music.songs.empty()) return out;
    const auto add = [&](const char* key, std::string title, std::string sub, const char* icon,
                         std::vector<Item> (Impl::*build)()) {
      Item item = folder(key, std::move(title), std::move(sub), sys(icon), build);
      item.setting = false;
      out.push_back(std::move(item));
    };
    Item shuffle = action("shuffle-all", S("Слушать всё вперемешку", "Shuffle everything"),
                          song_count(music.songs.size()), sys("player/shuffle"),
                          [this] { shuffle_songs(music.songs); });
    out.push_back(std::move(shuffle));
    if (!music.albums.empty()) {
      add("albums", S("Альбомы", "Albums"), S("Альбомов: ", "Albums: ") + std::to_string(music.albums.size()),
          "player/album", &Impl::album_items);
      out.back().open = [this, plain = out.back().open] {
        Level level = plain();
        level.mode = Mode::grid;
        return level;
      };
    }
    add("artists", S("Исполнители", "Artists"),
        S("Исполнителей: ", "Artists: ") + std::to_string(music.artists.size()), "player/artist",
        &Impl::artist_items);
    add("songs", S("Песни", "Songs"), song_count(music.songs.size()), "ps3/music", &Impl::all_song_items);
    if (!music.genres.empty()) {
      add("genres", S("Жанры", "Genres"), S("Жанров: ", "Genres: ") + std::to_string(music.genres.size()),
          "player/genre", &Impl::genre_items);
    }
    add("playlists", S("Плейлисты", "Playlists"),
        S("Избранное, свои списки и файлы .m3u", "Favourites, own lists and .m3u files"), "player/playlist",
        &Impl::playlist_items);
    out.push_back(action("search-music", S("Поиск", "Search"),
                         S("По названию, исполнителю и альбому", "By title, artist and album"),
                         sys("player/search"), [this] {
      std::string text = music_query;
      if (!platform.keyboard(S("Название, исполнитель или альбом", "Title, artist or album"), text) ||
          text.empty()) {
        return;
      }
      music_query = text;
      open_level(songs_level("music-search", [this, text] {
        std::vector<int> found;
        for (std::size_t i = 0; i < music.songs.size(); ++i) {
          const Song& song = music.songs[i];
          if (name_contains(song.title, text) || name_contains(song.artist, text) ||
              name_contains(song.album, text)) {
            found.push_back(static_cast<int>(i));
          }
        }
        return song_rows(std::move(found), nullptr, {});
      }, S("Ничего не найдено", "Nothing found")));
    }));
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
    } else if (entry.kind == maxmb::item_kind::video) {
      item.icon = photo_icon({entry.file, {}, true});
    } else {
      item.icon = sys(entry.kind == maxmb::item_kind::music ? "ps3/music" : "categories/icon_category_game");
    }
    if (entry.kind == maxmb::item_kind::photo || entry.kind == maxmb::item_kind::video) {
      item.act = [this, shot = Photo{entry.file, {}, entry.kind == maxmb::item_kind::video}] {
        open_viewer(std::vector<Photo>(1, shot), 0);
      };
    } else if (entry.kind == maxmb::item_kind::music) {
      item.act = [this, file = entry.file, title = entry.title, cover = entry.assets.icon] {
        if (playing != file) {
          const auto known = song_at.find(file);
          Song song;
          song.path = file;
          song.title = title;
          song.cover = cover;
          play_songs({known != song_at.end() ? music.songs[static_cast<std::size_t>(known->second)] : song}, 0);
        }
        player_open = true;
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

  // On the row of the system album R waits until it is let go: with A it opens hbmenu, as the
  // album does on a console with Atmosphere.
  bool r_down = false;
  bool r_waits = false;
  void hold_r(bool down) {
    if (down == r_down) return;
    r_down = down;
    if (!down && std::exchange(r_waits, false)) press(Button::r, 0);
  }
  bool on_album() {
    const Item* item = focused();
    return stack.empty() && item != nullptr && item->key == "album";
  }
  void open_hbmenu() {
    if (closing) return start_after_close([this] { open_hbmenu(); });
    const std::string path = "sdmc:/hbmenu.nro";
    if (std::ranges::any_of(homebrew, [&](const HomebrewInfo& app) { return app.path == path; })) return launch_small(path);
    message(S("Меню homebrew не найдено", "The Homebrew Menu was not found"),
            S("В корне карты должен лежать файл hbmenu.nro.", "The file hbmenu.nro has to be in the root of the card."));
  }

  void press(Button button, int repeat) {
    if (button != Button::r) r_waits = false;
    if (dark) {
      if (dark_by_hand && repeat == 0) light_up();
      return;
    }
    touched();
    if (locked) {
      if (repeat != 0) return;
      if (!playing.empty() && button == Button::l) return previous();
      if (!playing.empty() && button == Button::r) return skip(1, true);
      if (!playing.empty() && button == Button::y) return toggle_pause();
      unlock();
      return;
    }
    if (booting) {
      if (repeat == 0 && (button == Button::a || button == Button::b || button == Button::plus)) {
        booting = false;
      }
      return;
    }
    if (!interactive()) return;
    show_hurries = true;
    steered = true;
    if (cinema) {
      if (repeat == 0 && (button == Button::a || button == Button::b || button == Button::y)) close_cinema();
      return;
    }
    if (viewer_open) return press_viewer(button, repeat);
    if (dialog_open) return press_dialog(button);
    if (!panels.empty()) return press_panel(button, repeat);
    if (player_open) return press_player(button, repeat);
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

  void forget_viewed() {
    if (viewer_file && !viewer_file->empty()) textures.forget(full_size(*viewer_file));
    viewer_file.reset();
  }
  void press_viewer(Button button, int repeat) {
    viewer_idle = 0.0f;
    const bool film = watching();
    const bool back = button == Button::left;
    if (film && (back || button == Button::right)) {
      const double by = repeat > 12 ? 10.0 : 5.0;
      if (!video.failed()) video.seek(video.position() + (back ? -by : by));
      return;
    }
    const int by = back || button == Button::l ? -1 : button == Button::right || button == Button::r ? 1 : 0;
    const int next = std::clamp(viewer_index + by, 0, static_cast<int>(viewer.size()) - 1);
    if (next != viewer_index) {
      forget_viewed();
      viewer_index = next;
      platform.play(Sound::cursor);
    }
    if (repeat != 0) return;
    if (button == Button::a && film && !video.failed()) return pause_film();
    if (button != Button::b && button != Button::a) return;
    const bool pick = button == Button::a && !viewer[static_cast<std::size_t>(viewer_index)].pick.empty();
    close_viewer();
    if (!pick) return;
    platform.play(Sound::ok);
    if (const Item* item = focused(); item != nullptr && item->act) {
      const std::function<void()> act = item->act;
      act();
    }
  }

  void press_dialog(Button button) {
    if (calibrating && button != Button::b) return;  // only leaving it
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
    if (item == nullptr || picker->id == 0 || item->title_id != picker->id || !item->options) return;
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
    const bool cover = wide_mode(level);  // left and right walk along
    const int across = level.across;
    const int count = static_cast<int>(level.items.size());
    // A held direction speeds up in long lists.
    const int step = repeat > 40 && count > 60 ? 4 : repeat > 20 && count > 30 ? 2 : 1;
    switch (button) {
      case Button::up:
        if (cover) return;
        if (grid && level.selected < across) return;
        return select(level.selected - (grid ? across : step));
      case Button::down:
        if (cover) return;
        if (grid) {
          const int row = level.selected / across;
          if (row >= (count - 1) / across) return;
          return select(level.selected + across);
        }
        return select(level.selected + step);
      case Button::left:
        if (cover) return select(level.selected - step);
        if (grid && level.selected % across != 0) return select(level.selected - 1);
        if (!stack.empty()) {
          // Easily pressed once too often while leafing: only B leaves the catalogue.
          if (repeat == 0 && level.id != "catalogue") go_back();
          return;
        }
        return go_category(category - 1);
      case Button::right:
        if (cover) return select(level.selected + step);
        if (grid) {
          if (level.selected % across != across - 1) select(level.selected + 1);
          return;
        }
        return go_category(category + 1);
      case Button::l:
        if (stack.empty()) return go_category(category - 1);
        return select(level.selected - (grid ? across * 2 : 8));
      case Button::r:
        if (r_down && on_album()) {
          if (repeat == 0) r_waits = true;
          return;
        }
        if (stack.empty()) return go_category(category + 1);
        return select(level.selected + (grid ? across * 2 : 8));
      case Button::zl:
        return select(level.selected - 8);
      case Button::zr:
        return select(level.selected + 8);
      case Button::a:
        if (repeat == 0 && r_down && on_album()) return open_hbmenu();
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
        if (repeat == 0 && (level.id == "themes" || level.id == "catalogue")) return look_at_themes();
        const bool app = item != nullptr && item->key.starts_with("app:") && stack.empty();
        if (repeat != 0 || item == nullptr || (item->title_id == 0 && !app)) return;
        if (find_rom(item->title_id) != nullptr && !film_ready()) return;
        if (!app && film_ready()) return open_cinema(item->title_id);
        Panel panel;
        panel.title = S("Упорядочить", "Sort by");
        panel.options = app ? app_sort_options() : sort_options();
        for (std::size_t i = 0; i < panel.options.size(); ++i) {
          if (panel.options[i].checked) panel.selected = static_cast<int>(i);
        }
        return open_panel(std::move(panel));
      }
      case Button::minus: {
        const Item* item = focused();
        if (repeat == 0 && item != nullptr && item->title_id != 0) {
          platform.play(Sound::option);
          if (const Rom* rom = find_rom(item->title_id)) return show_rom_info(*rom);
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
    if (dark) return;  // in a pocket
    touched();
    if (locked) {
      if (phase == Touch::down) lock_touched = true;
      if (phase == Touch::up && std::exchange(lock_touched, false)) unlock();
      return;
    }
    if (phase == Touch::down) {
      show_hurries = true;
      steered = true;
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
    if (viewer_open && watching() && std::abs(y - 950.0f) < 45.0f && interactive()) {
      viewer_idle = 0.0f;
      video.seek(video.duration() * clamp01((x - 122.0f) / 1676.0f));
      return;
    }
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
      if (x < panel_left() - 20.0f) return press(Button::b, 0);
      y = panel_lens().top(y);
      Panel& panel = panels.back();
      const int hit = static_cast<int>(
          std::floor((y - panel_top(panel) + kPanelRow * 0.5f) / kPanelRow + panel_scroll));
      if (hit < 0 || hit >= static_cast<int>(panel.options.size())) return;
      panel.selected = hit;
      return press(Button::a, 0);
    }
    if (player_open) return tap_player(x, y);
    const Lens cross = cross_lens();
    if (stack.empty() && cross.top(y) > 215.0f && cross.top(y) < 365.0f) {
      const int hit = category + static_cast<int>(std::lround((cross.left(x) - kSpineX) / 203.0f));
      if (hit >= 0 && hit < static_cast<int>(columns.size())) go_category(hit);
      return;
    }
    if (!stack.empty() && cross.left(x) < 440.0f && !wide_mode(active()) && active().id != "catalogue") {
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
        const GridShape shape = grid_shape(level);
        reach_x = shape.step * 0.5f;
        reach_y = shape.row * 0.5f;
      } else if (level.mode == Mode::cover) {
        const float d = static_cast<float>(i) - level.position;
        cx = flow_spot(d).x + (std::abs(d) < 0.5f ? 0.0f : d > 0.0f ? 30.0f : -30.0f);  // the part that is seen
        cy = 480.0f;
        reach_x = std::abs(d) < 0.5f ? 220.0f : 160.0f;
        reach_y = 240.0f;
      } else if (level.mode == Mode::shelf) {
        const ShelfSpot spot = shelf_spot(static_cast<float>(i) - level.position);
        cx = spot.x;
        cy = kShelfFloor - spot.size * 0.5f;
        reach_x = spot.size * 0.5f;
        reach_y = spot.size * 0.5f;
      } else {
        cy = cross.down(row_y(static_cast<float>(i) - level.position, stack.empty(), pitch(level)));
        reach_y = 60.0f * cross.scale;
      }
      const float dx = std::abs(cx - x);
      const float dy = std::abs(cy - y);
      if (dx > reach_x || dy > reach_y) continue;
      const float d = wide_mode(level) ? dx : dx + dy;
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
  // -------------------------------------------------------------- updates
  static constexpr const char* kServiceUpdate = "service-" XMB_VERSION;
  bool put_off(const std::string& what) const { return settings.update_later.find(what + ";") != std::string::npos; }
  void put_off_update(const std::string& what) {
    if (put_off(what)) return;
    if (settings.update_later.size() > 120) settings.update_later.clear();
    settings.update_later += what + ";";
    settings_changed();
  }
  // A newer SwitchXMB among the programs is not a program to start.
  void find_update() {
    update_found.reset();
    for (const HomebrewInfo& app : homebrew) {
      if (app.name != "SwitchXMB" || app.author != "rainhoop") continue;
      if (home::newer_version(app.version, update_found ? update_found->version : std::string(kVersion))) update_found = app;
    }
    if (update_found) std::erase_if(homebrew, [this](const HomebrewInfo& app) { return app.path == update_found->path; });
  }
  // Of the card or of the internet, "" = this one is the newest.
  std::string newest_version() const {
    std::string best = update_found ? update_found->version : std::string{};
    if (home::newer_version(settings.update_known, best.empty() ? std::string(kVersion) : best)) best = settings.update_known;
    return best;
  }

  std::vector<Item> update_items() {
    using State = UpdateStatus::State;
    const UpdateStatus now = platform.update_status();
    std::vector<Item> out;
    if (update_found) {
      Item card = action("update-card", S("Обновить с SD-карты", "Update from the SD card"),
                         S("Файл новой версии уже на карте.", "The file of the new version is on the card."),
                         sys("xmb/restart"), [this] { ask_update(); });
      card.value = update_found->version;
      out.push_back(std::move(card));
    }
    std::string title = S("Проверить обновления", "Check for updates");
    std::string line = S("Спрашивает GitHub, вышла ли новая версия.", "Asks GitHub whether there is a new version.");
    std::string value = kVersion;
    std::function<void()> act = [this] { check_release(); };
    const std::string megabytes = std::to_string((now.size + (1u << 19)) >> 20) + S(" МБ", " MB");
    switch (now.state) {
      case State::asking:
        value = S("Проверка…", "Checking…");
        act = {};
        break;
      case State::newest: line = S("Установлена последняя версия.", "This is the latest version."); break;
      case State::failed:
        line = S("GitHub не ответил. Проверьте подключение к интернету.",
                 "GitHub did not answer. Check the internet connection.");
        break;
      case State::found:
      case State::broken:
        title = S("Скачать и обновить", "Download and update");
        line = now.state == State::broken
                   ? S("Скачать не удалось. Можно попробовать ещё раз.", "The download failed. You can try again.")
                   : S("Меню закроется и откроется снова, настройки останутся. Размер: ",
                       "The menu closes and opens again, the settings stay. Size: ") + megabytes;
        value = now.version;
        act = [this] { fetch_release(); };
        break;
      case State::ready:
        title = S("Установить", "Install");
        line = S("Новая версия скачана.", "The new version has been downloaded.");
        value = now.version;
        act = [this, version = now.version] { install_release(version); };
        break;
      case State::loading:
        title = S("Остановить загрузку", "Stop the download");
        line = S("Скачивается версия ", "Downloading version ") + now.version + ", " + megabytes;
        value = std::to_string(now.percent) + "%";
        act = [this] {
          release_wanted = false;
          platform.update_stop();
          refresh();
        };
        break;
      case State::idle: break;
    }
    Item main = action("update-check", std::move(title), std::move(line), sys("xmb/globe"), std::move(act));
    main.value = std::move(value);
    out.push_back(std::move(main));
    if (!now.notes.empty()) {
      out.push_back(action("update-notes", S("Что нового", "What is new"), S("Версия ", "Version ") + now.version,
                           sys("xmb/info"), [this, now] { message("SwitchXMB " + now.version, now.notes); }));
    }
    out.push_back(toggle("update-auto", S("Проверять раз в день", "Check once a day"),
                         S("Только сообщает о новой версии, сама она не ставится.",
                           "Only tells about a new version, it is not installed by itself."),
                         sys("xmb/clock"), &Settings::update_auto));
    if (!update_found) {
      out.push_back(action("update-help", S("Обновление с SD-карты", "Update from the SD card"),
                           S("Как поставить новую версию без интернета.", "How to install a new version without the internet."),
                           sys("xmb/info"), [this] { ask_update(); }));
    }
    return out;
  }

  void check_release() {
    if (device.network == 0) {
      return message(S("Нет подключения к интернету", "No internet connection"),
                     S("Подключитесь к сети и повторите проверку.", "Connect to a network and check again."));
    }
    platform.update_check();
    release_shown = {};
    refresh();
  }
  void fetch_release() {
    release_wanted = true;
    platform.update_fetch(std::string(kDataDir) + "/SwitchXMB-" + platform.update_status().version + ".nro");
    refresh();
  }
  void install_release(const std::string& version) {
    const std::string error = platform.apply_update(std::string(kDataDir) + "/SwitchXMB-" + version + ".nro");
    if (!error.empty()) return message(S("Не удалось обновить", "Could not update"), error);
    exit = true;
  }
  // Quiet: a notice and a word in the settings, nothing to answer.
  void update_release() {
    using State = UpdateStatus::State;
    if (time < release_look) return;
    release_look = time + 0.25;
    const int today = static_cast<int>(std::time(nullptr) / 86400);
    const UpdateStatus now = platform.update_status();
    if (!release_asked && settings.update_auto != 0 && homebrew_ready && interactive() && !locked && time > 8.0 &&
        device.network != 0) {
      release_asked = true;
      if (settings.update_day != today && now.state == State::idle) platform.update_check();
    }
    if (now.state == State::ready && release_wanted && interactive() && !locked) {
      release_wanted = false;
      return install_release(now.version);
    }
    if (now.state == release_shown.state && now.percent == release_shown.percent) return;
    const State before = std::exchange(release_shown, now).state;
    if (before != now.state && (now.state == State::found || now.state == State::newest)) {
      const std::string known = now.state == State::found ? now.version : std::string{};
      const bool news = !known.empty() && known != settings.update_known;
      settings.update_day = today;
      settings.update_known = known;
      settings_changed();
      if (news && !in_level("update")) {
        show_notice(S("Вышел SwitchXMB ", "SwitchXMB ") + known + S(". Настройки → Обновление", " is out. Settings → Update"));
      }
    }
    if (in_level("update") || in_level("settings")) refresh();
  }

  void ask_update() {
    if (!update_found) {
      return message(S("Установлена версия ", "Installed version ") + kVersion,
                     S("Скопируйте новый SwitchXMB.nro на SD-карту: в корень, в папку switch или switch/SwitchXMB, под любым "
                       "именем, начинающимся с SwitchXMB. Затем откройте SwitchXMB снова, и он предложит обновиться.",
                       "Copy the new SwitchXMB.nro to the SD card: its root, the folder switch or switch/SwitchXMB, under any "
                       "name that begins with SwitchXMB. Open SwitchXMB again and it offers the update."));
    }
    Dialog box;
    box.text = S("На карте есть SwitchXMB ", "There is SwitchXMB ") + update_found->version +
               S(", сейчас стоит ", " on the card, this one is ") + kVersion +
               S(". Обновить? Меню закроется и откроется снова, настройки останутся.",
                 ". Update? The menu closes and opens again, the settings stay.");
    box.buttons.push_back({S("Обновить", "Update"), [this] {
      const std::string error = platform.apply_update(update_found->path);
      if (!error.empty()) return message(S("Не удалось обновить", "Could not update"), error);
      exit = true;
    }});
    box.buttons.push_back({S("Позже", "Later"), [this] { put_off_update(update_found->version); }});
    open_dialog(std::move(box));
  }
  void offer_update() {
    if (!interactive() || locked || dialog_open) return;
    if (updated && !update_told) {
      update_told = true;
      show_notice(S("SwitchXMB обновлён до ", "SwitchXMB updated to ") + kVersion);
    }
    if (update_asked || !homebrew_ready || viewer_open || player_open || !panels.empty()) return;
    update_asked = true;
    if (update_found && !put_off(update_found->version)) ask_update();
  }

  void update_home() {
    if (save_failed.exchange(false)) {
      show_notice(S("Не удалось записать на SD-карту", "Could not write to the SD card"));
    }
    const HomeMenu& now = platform.home();
    if (!now.active) return;
    if (running() != running_shown || running_app() != app_shown) {
      running_shown = running();
      app_shown = running_app();
      refresh();
    }
    if (!home_checked && interactive()) {
      home_checked = true;
      if (!now.error.empty()) {
        message(S("Не удалось выполнить действие", "The action failed"),
                S("Код ошибки: ", "Error code: ") + now.error);
      } else if (updated && now.old_service) {
        install_home();
      } else if (now.old_service && !put_off(kServiceUpdate)) {
        Dialog box;
        box.text = S("Служба меню HOME осталась от прошлой версии. Без обновления приложения получают "
                     "мало памяти, а музыка не играет в играх. Обновить? Потом понадобится перезапуск.",
                     "The HOME menu service is from the previous version. Until it is updated, apps get little "
                     "memory and music stops in games. Update it? A restart is needed afterwards.");
        box.buttons.push_back({S("Обновить", "Update"), [this] { install_home(); }});
        box.buttons.push_back({S("Позже", "Later"), [this] { put_off_update(kServiceUpdate); }});
        open_dialog(std::move(box));
      }
    }
    take_music(now);
  }

  // Which part of update() and of render() took the longest since the log last asked.
  struct Slow {
    const char* name = "";
    double ms = 0.0;
  } slow, slow_draw;
  double letters_ms = 0.0;          // for the texts that are new, in this frame
  double letters_longest = 0.0;     // of a frame, since the last line of the log
  template <typename Act>
  void timed(const char* name, Act act) { timed(slow, name, act); }
  template <typename Act>
  static void timed(Slow& longest, const char* name, Act act) {
    const auto from = std::chrono::steady_clock::now();
    act();
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
    if (ms > longest.ms) longest = {name, ms};
  }

  void update(double dt64) {
    const float dt = static_cast<float>(std::clamp(dt64, 0.0, 0.1));
    time += dt;
    timed("lists", [&] { collect(); });
    timed("pictures", [&] { textures.pump(dt); });

    status_timer -= dt;
    if (status_timer <= 0.0f) {
      status_timer = 1.0f;
      clock = platform.local_time();
      timed("status", [&] { device = platform.status(); });
    }
    timed("home", [&] { update_home(); });
    offer_update();
    update_release();
    update_closing(dt);
    update_dark(dt);
    update_lock(dt);
    update_idle(dt);
    update_lists(dt);
    timed("theme", [&] { update_theme(dt); });
    wave_clock += static_cast<double>(dt) * settings.wave_speed / 100.0;

    if (booting) {
      boot += dt;
      if (!film_boot && boot >= (settings.startup == 2 ? 10.0f : 3.4f)) booting = false;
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
      approach(level.row, static_cast<float>(level.selected / level.across), dt, 13.0f);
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
    update_calibration(dt);
    approach(dialog_t, dialog_open ? 1.0f : 0.0f, dt, 13.0f);
    if (!dialog_open && dialog_t < 0.01f) dialog.reset();
    approach(viewer_t, viewer_open ? 1.0f : 0.0f, dt, 12.0f);
    update_viewer(dt);
    // While the look of the background is being chosen it stays sharp.
    const bool choosing = !stack.empty() && (stack.front().id == "theme" ||
                                             stack.back().id == "art-background");
    // A frosted menu shows the blur itself; the rest of the picture stays sharp.
    const bool blurred = dialog_open || player_open || (!choosing && !stack.empty());
    approach(blur_t, blurred ? 1.0f : 0.0f, dt, 8.0f);
    const bool cover = !stack.empty() && wide_mode(stack.back());
    approach(cover_t, cover ? 1.0f : 0.0f, dt, 11.0f);
    notice_time = std::max(0.0f, notice_time - dt);

    update_show(dt);
    if (pending_launch) {
      if (!show.on()) {
        approach(launch_t, 1.0f, dt, 9.0f);
      } else if ((show.t += dt) >= show.length()) {
        launch_t = 1.0f;
        show = {};
      }
      if (launch_t > 0.985f) {
        stop_video();
        leave_music();
        if (!playing.empty()) stop_player();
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
    timed("unpacking", [&] { update_unpacking(); });
    timed("wallpaper", [&] { update_fitting(); });
    timed("artwork", [&] { update_artwork(); });
    timed("catalogue", [&] { update_catalogue(); });
    update_player(dt);
    timed("game", [&] { update_focus(dt); });
    timed("background film", [&] { update_wall(dt); });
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

  void update_viewer(float dt) {
    if (!viewer_open) {
      if (viewer_t < 0.01f && !viewer.empty()) {
        forget_viewed();
        viewer.clear();
        viewer_named = -1;
      }
      return;
    }
    viewer_idle += dt;
    if (!viewer_file) viewer_file = viewer_picture(viewer[static_cast<std::size_t>(viewer_index)]);
    const std::string& path = viewer[static_cast<std::size_t>(viewer_index)].path;
    if (viewer_named != viewer_index) {
      viewer_named = viewer_index;
      const std::string& title = viewer[static_cast<std::size_t>(viewer_index)].title;
      viewer_title = title.empty() ? photo_title(path) : title;
      viewer_place = std::to_string(viewer_index + 1) + " / " + std::to_string(viewer.size());
    }
    if (!watching()) {
      video_path.clear();
    } else if (video_path != path) {
      video_path = path;
    }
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
    if (update_startup_film()) return;
    if (locked) {  // begins afresh once the screen is free
      focus_id = 0;
      focus_time = 0.0f;
      focus_done = false;
      art_path.clear();
      art_shown.clear();
      art_t = 0.0f;
      spot_t = 0.0f;
      big_path.clear();
      big_t = 0.0f;
      return;
    }
    focus_time += dt;
    const Item* item = focused();
    const bool calm = interactive() && panels.empty();
    const std::uint64_t id = item != nullptr ? item->title_id : 0;
    if (id != focus_id) {
      focus_id = id;
      focus_done = false;
      ++focus_ticket;  // what is asked for is not wanted any more
      art_path.clear();
      video_path.clear();
    }
    if (picker && picker->kind == ArtKind::background && item != nullptr && focus_time > 0.35f) {
      art_path = item->icon.art ? item->icon.path : std::string{};
    }
    if (interactive() && id != 0 && focus_time > 0.55f && !focus_done) {
      focus_done = true;
      chores.add([this, id, ticket = ++focus_ticket, art = settings.game_art != 0,
                  film = settings.game_video != 0, tune = settings.game_music != 0] {
        Found now;
        now.ticket = ticket;
        now.art_known = art;
        if (art) now.art = find_background(id);
        if (art && now.art.empty()) now.art = cached_art(id);
        if (film) now.film = find_video(id);
        if (tune) now.music = find_media(id, {"music.ogg", "music.mp3", "music.flac", "music.wav"});
        const std::lock_guard lock(found_mutex);
        found = std::move(now);
      });
    }
    take_found(id, item);
    if (calm && id == 0 && focus_time > 0.55f && !focus_done) {
      focus_done = true;
      if (playing.empty()) platform.music_stop();
    }
    take_covers();
    take_trophies(dt);
    const std::uint64_t arrived = platform.art_poll();
    if (arrived != 0 && arrived == focus_id && settings.game_art != 0) art_path = cached_art(arrived);

    update_video(dt, calm);

    // Cross-fade through the wave: the old picture leaves before the new one.
    const bool ready = !art_path.empty() && textures.get(art_next_key.of(art_path), 1920) != nullptr;
    if (art_shown == art_path) {
      approach(art_t, ready ? 1.0f : 0.0f, dt, 5.0f);
    } else {
      approach(art_t, 0.0f, dt, 9.0f);
      if (art_t < 0.02f) {
        art_t = 0.0f;
        art_shown = art_path;
      }
    }

  }

  // The answer of the card, unless the cursor has moved on.
  void take_found(std::uint64_t id, const Item* item) {
    std::optional<Found> now;
    {
      const std::unique_lock lock(found_mutex, std::try_to_lock);
      if (lock.owns_lock()) now = std::exchange(found, std::nullopt);
    }
    if (!now || now->ticket != focus_ticket || !focus_done || id == 0 || item == nullptr) return;
    if (now->art_known && settings.game_art != 0) {
      art_path = now->art;
      const bool can_ask = settings.auto_art == 2 ||
                           (settings.auto_art == 1 && !settings.steamgriddb_key.empty());
      if (art_path.empty() && can_ask) {
        platform.art_request(id, item->title, art_stem(id), settings.auto_art == 2);
      }
    }
    if (settings.game_video != 0) video_path = now->film;
    if (playing.empty() && !film_speaks() && settings.game_music != 0) {
      now->music.empty() ? platform.music_stop() : platform.music_play(now->music, true);
    }
  }

  bool film_speaks() const {
    if (watching()) return true;
    return settings.video_sound != 0 && !video_path.empty() && (playing.empty() || cinema);
  }

  // False while the film of the previous game still fades out.
  bool film_fits() const { return !video_path.empty() && video.path() == video_path && !video.leaving(); }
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
    const bool wanted = !video_path.empty() && interactive() &&
                        (watching() || (calm && (cinema || focus_time > 1.2f)));
    if (wanted && video.path().empty()) {
      video_ready = false;
      video.play(video_path, [this] { platform.prepare_worker(); }, !watching());
    }
    const bool same = video.path() == video_path && !video.leaving();
    approach(video_t, video_ready && same ? 1.0f : 0.0f, dt, same ? 3.5f : 9.0f);
    const bool speaks = same && film_speaks() && interactive();
    if (speaks && video.has_sound() && platform.music_playing()) platform.music_stop();
    static constexpr std::array<float, 4> kLoud{0.0f, 0.30f, 0.60f, 1.0f};
    const float loud = watching() ? 1.0f : kLoud[static_cast<std::size_t>(settings.video_sound)];
    video.set_volume(speaks ? loud * video_t : 0.0f);
    if (!same && video_t < 0.02f && !video.path().empty()) {
      video_ready = false;
      video_t = 0.0f;
      (void)video.leave();  // in its own time, the menu goes on
    }
  }

  void update_cover(float dt) {
    const Item* item = focused();
    const bool wanted = settings.big_cover != 0 && item != nullptr && item->title_id != 0 && item->icon.art &&
                        active().mode == Mode::list && panels.empty();
    const bool song = item != nullptr && !item->cover.empty() && panels.empty() && !player_open;
    const std::string path = wanted ? item->icon.path : song ? item->cover : std::string{};
    if (path != big_path) {
      approach(big_t, 0.0f, dt, 16.0f);
      if (big_t < 0.03f) big_path = path;
      return;
    }
    const bool ready = !path.empty() && (focus_time > 0.22f || big_t > 0.5f) && textures.get(path, 512) != nullptr;
    approach(big_t, ready ? 1.0f : 0.0f, dt, 8.0f);
  }

  // ================================================================ text
  int style_id(Style style) const {
    return style_ids[static_cast<std::size_t>(style_set)][static_cast<std::size_t>(style)];
  }

  // Glyphs are rasterized at the exact pixel size of the current screen, so
  // handheld text is as sharp as docked text.
  void select_styles() {
    const int first = lens.scale != 1.0f ? 2 : 0;
    for (int set = first; set < first + 2; ++set) {
      if (style_heights[static_cast<std::size_t>(set)] == height) {
        style_set = set;
        return;
      }
    }
    const int set = style_heights[static_cast<std::size_t>(first)] == 0 ? first : first + 1;
    if (style_heights[static_cast<std::size_t>(set)] != 0) {  // a third size reuses the second
      style_set = set;
      return;
    }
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
    const auto from = std::chrono::steady_clock::now();
    const int id = gfx->prepare_text(style_id(style), text);
    letters_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
    text_ids.emplace(std::move(key), id);
    return id;
  }

  // Width in 1080p units.
  float text_width(Style style, const std::string& text) {
    const int id = text_id(style, text);
    return id < 0 ? 0.0f : gfx->text_width(id) / s;
  }

  // As the console keeps it: up to 10 characters and 31 bytes, no spaces around.
  static std::string nickname(std::string text) {
    std::erase_if(text, [](char c) { return static_cast<unsigned char>(c) < 0x20; });
    text.erase(0, std::min(text.find_first_not_of(' '), text.size()));
    std::size_t end = 0;
    for (int i = 0; i < 10 && end < text.size(); ++i) {
      std::size_t next = end + 1;
      while (next < text.size() && (static_cast<unsigned char>(text[next]) & 0xC0) == 0x80) ++next;
      if (next > 31) break;
      end = next;
    }
    text.resize(end);
    text.resize(text.find_last_not_of(' ') + 1);
    return text;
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
    bool gap = false;  // a space stands before the word
    const auto flush_word = [&] {
      if (word.empty()) return;
      const float w = text_width(style, word);
      if (!line.empty() && line_width + (gap ? space : 0.0f) + w > max_width) {
        lines.push_back(std::move(line));
        line.clear();
        line_width = 0.0f;
      }
      if (!line.empty() && gap) {
        line += ' ';
        line_width += space;
      }
      line += word;
      line_width += w;
      word.clear();
      gap = false;
    };
    // Japanese and Chinese have no spaces: a line may end after any character,
    // but must not begin with a closing mark or end with an opening one.
    const auto ideograph = [](std::string_view c) { return c >= "\u2E80" && c < "\uAC00"; };
    const auto closing = [](std::string_view c) {
      return std::string_view("、。，．・：；？！ー」』）】〉》ぁぃぅぇぉっゃゅょァィゥェォッャュョ").find(c) != std::string_view::npos ||
             (c >= "\uFF00" && c < "\uFF60" && c != "（");
    };
    std::string_view last;
    for (std::size_t at = 0; at < text.size();) {
      std::size_t next = at + 1;
      while (next < text.size() && (static_cast<unsigned char>(text[next]) & 0xC0u) == 0x80u) ++next;
      const std::string_view c(text.data() + at, next - at);
      at = next;
      if (c == " " || c == "\n") {
        flush_word();
        gap = c == " ";
        if (c == "\n") {
          lines.push_back(std::move(line));
          line.clear();
          line_width = 0.0f;
        }
      } else {
        const bool wide = ideograph(c) || ideograph(last) || (last.size() == 3 && closing(last));
        if (wide && !(c.size() == 3 && closing(c)) && last != "「" && last != "（") flush_word();
        word += c;
      }
      last = c;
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
    if (glass() && size >= 30.0f) {
      // The glass has a breath of the colour of the theme, at full brightness.
      const float most = std::max({bottom[0], bottom[1], bottom[2], 0.01f});
      const auto cast = [&](std::size_t i) { return mix(theme.ink[i], std::min(1.0f, bottom[i] / most), 0.22f); };
      gfx->draw_glass_icon(image, rect{x0, y0, x1 - x0, y1 - y0}, color{cast(0), cast(1), cast(2), alpha},
                           std::clamp(size * 0.05f, 2.2f, 5.0f) * s);
      return;
    }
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
  // What runs behind the menu: a frame that breathes slowly and a sign in the
  // corner. `frame` 0 leaves the sign alone.
  void draw_running(float cx, float cy, float size, float alpha, float frame = 1.0f) {
    if (alpha <= 0.004f) return;
    const color mint{0.56f, 0.93f, 0.72f, 1.0f};
    xmb::render::rounded_rect_style style;
    if (frame > 0.004f) {
      const float breath = 0.5f - 0.5f * std::cos(static_cast<float>(time) * 1.6f);
      const float side = size + 6.0f;
      style.corner_radius = 9.0f * s;
      style.border_width = std::clamp(size * 0.014f, 3.0f, 5.0f) * s;
      style.border_color = color{mint.r, mint.g, mint.b, alpha * frame * mix(0.55f, 1.0f, breath)};
      gfx->draw_rounded_rect(box(cx - side * 0.5f, cy - side * 0.5f, side, side), color{0.0f, 0.0f, 0.0f, 0.0f}, style);
    }
    running_sign(cx + size * 0.5f - 2.0f, cy + size * 0.5f - 2.0f, std::clamp(size * 0.27f, 26.0f, 64.0f), alpha);
  }
  void running_sign(float cx, float cy, float size, float alpha) {
    xmb::render::rounded_rect_style style;
    style.corner_radius = size * 0.5f * s;
    style.border_width = 2.0f * s;
    style.border_color = color{0.56f, 0.93f, 0.72f, alpha};
    gfx->draw_rounded_rect(box(cx - size * 0.5f, cy - size * 0.5f, size, size), color{0.05f, 0.13f, 0.09f, 0.92f * alpha}, style);
    const color ink{0.72f, 0.98f, 0.84f, alpha};
    const float r = size * 0.22f * s, x = (cx + size * 0.03f) * s, y = cy * s;
    const std::array<vertex, 3> arrow{corner(x - r * 0.8f, y - r, ink), corner(x - r * 0.8f, y + r, ink), corner(x + r, y, ink)};
    gfx->draw_mesh(arrow);
  }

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
          const float middle = static_cast<float>(icon.samples.size() - 1) * 0.5f;
          const float at = cx + (static_cast<float>(n) - middle) * h * 0.57f;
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
          draw_glyph(icon_path(icon.blank), cx, cy, h * 0.6f, alpha * 0.6f);
        }
      }
      if (entry != nullptr) {
        // A picture of another shape stands inside the tile, never stretched.
        const float iw = static_cast<float>(entry->texture.width());
        const float ih = static_cast<float>(entry->texture.height());
        const float k = std::min(w / iw, h / ih);
        const bool fits = icon.fill || std::abs(iw / ih * h / w - 1.0f) < 0.04f;
        const float tw = fits ? w : iw * k;
        const float th = fits ? h : ih * k;
        gfx->draw_rounded_image(entry->texture, box(cx - tw * 0.5f, cy - th * 0.5f, tw, th),
                                color{light, light, light, alpha * shown}, 7.0f * s, icon.fill);
        if (icon.film) draw_glyph(icon_path("player/play"), cx, cy, h * 0.46f, alpha * shown * 0.95f);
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
  // Smooth waves take six pictures of their size: 22 MB at 1280x720, 50 MB at
  // 1920x1080. In place of the HOME menu there is only room for the former.
  bool sync_targets() {
    if (!scene.valid() && time < scene_wait) return false;
    const bool narrow = platform.small_memory() && width > 1280 && (waves_move() || scene_msaa.valid() || stage.wanted());
    const float scale = (narrow ? 1280.0f / static_cast<float>(width) : 1.0f) *
        (settings.render_scale == 0 ? auto_scale : static_cast<float>(settings.render_scale) / 100.0f);
    const int w = std::max(16, static_cast<int>(std::lround(static_cast<float>(width) * scale)));
    const int h = std::max(16, static_cast<int>(std::lround(static_cast<float>(height) * scale)));
    const bool aa = settings.antialias != 0 && gfx->max_samples() >= 4;
    if (scene.valid() && scene.width() == w && scene.height() == h && scene_aa == aa) {
      if (aa) smooth_targets(w, h);
      return true;
    }
    release_targets();
    smooth_tries = 0;
    smooth_wait = 0.0;
    if (!gfx->create_render_target(w, h, scene)) {
      textures.let_go();
      scene_wait = time + 0.5;
      return false;
    }
    if (aa) smooth_targets(w, h);
    const int bw = std::max(8, width / 4);
    const int bh = std::max(8, height / 4);
    (void)gfx->create_render_target(bw, bh, blur_a);
    (void)gfx->create_render_target(bw, bh, blur_b);
    scene_aa = aa;
    scene_scale = scale;
    return true;
  }

  // Only waves need them, and they take 18 MB: a menu that opens with a still
  // theme does without. Once made they stay.
  double scene_wait = 0.0;  // no memory for the background: the time of the next attempt
  void smooth_targets(int w, int h) {
    if ((scene_msaa.valid() && scene_raw.valid()) || !waves_move() || time < smooth_wait) return;
    if (stage.hungry() && settings.waves_over == 0) return;  // the scene hides the waves
    if (smooth_tries == 1 || smooth_tries == 2) {  // later others may have made room
      textures.let_go();
      release_front();
    }
    // Samples of the whole picture are 15 MB in one piece. The waves drawn in
    // strips look the same and need a quarter of it.
    const int strip = (h + kStrips - 1) / kStrips;
    if (!scene_msaa.valid() && !gfx->create_multisample_target(w, h, 4, scene_msaa)) {
      if (gfx->create_multisample_target(w, strip, 4, scene_msaa) && gfx->create_render_target(w, strip, scene_band)) {
        log_line("[xmb] memory is short, the waves are drawn in strips");
      } else {
        gfx->destroy_render_target(scene_msaa);
        gfx->destroy_render_target(scene_band);
      }
    }
    if (!scene_raw.valid()) (void)gfx->create_render_target(w, h, scene_raw);
    if (scene_msaa.valid() && scene_raw.valid()) {
      smooth_tries = 0;
      return;
    }
    smooth_wait = time + (++smooth_tries < 4 ? 0.5 : 5.0);
    log_line("[xmb] no memory for smooth edges yet");
  }
  static constexpr int kStrips = 4;
  bool waves_move() const { return kWaveLooks[static_cast<std::size_t>(settings.waves)].sheets > 0; }

  // The 3D scene of the theme was refused memory.
  void room_for_stage() {
    textures.let_go();
    release_front();
    front_wait = time + 5.0;
    if (settings.waves_over != 0) return;
    gfx->destroy_render_target(scene_msaa);
    gfx->destroy_render_target(scene_band);
    gfx->destroy_render_target(scene_raw);
  }

  void release_targets() {
    gfx->destroy_render_target(scene);
    gfx->destroy_render_target(scene_band);
    gfx->destroy_render_target(scene_raw);
    gfx->destroy_render_target(scene_msaa);
    gfx->destroy_render_target(blur_a);
    gfx->destroy_render_target(blur_b);
    release_front();
  }

  // The card is asked only after a change: while it is busy with other files
  // an answer can take a third of a second, and the picture would stand still.
  void find_wallpaper() {
    if (wallpaper_choice == settings.picture && wallpaper_asked == settings.wallpaper) return;
    wallpaper_choice = settings.picture;
    wallpaper_asked = settings.wallpaper;
    wallpaper_now = wallpaper();
    textures.first(wallpaper_key.of(wallpaper_now));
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

  // A pane of liquid glass; `tint` is how much of the theme colour is in it.
  void pane(float x, float y, float w, float h, float edge, float alpha, float tint) {
    if (alpha <= 0.004f) return;
    const auto tone = [&](std::size_t n) { return mix(top[n], bottom[n], 0.35f) * 0.40f; };
    glass_look look;
    look.unit = s;
    look.radius = 0.0f;  // straight corners, as the windows of the PS3
    look.lens = edge * s;
    look.thickness = edge * 0.9f * s;
    look.frost = 0.94f;
    look.shadow = 26.0f * s;
    gfx->draw_glass(box(x, y, w, h), color{tone(0), tone(1), tone(2), alpha}, tint, look);
  }

  // What is on the screen by now, with its blurred copy, for the windows that
  // open over the menu: icons and labels bend at their edges too.
  void look_through() {
    if (!glass()) return;
    if (!front.valid() && time >= front_wait) {
      const bool made = gfx->create_render_target(width, height, front) &&
                        gfx->create_render_target(blur_a.width(), blur_a.height(), front_a) &&
                        gfx->create_render_target(blur_a.width(), blur_a.height(), front_b);
      if (!made) {
        release_front();
        front_wait = time + 5.0;  // the background alone will do
      }
    }
    if (!front.valid() || !gfx->copy_screen(front)) return;
    gfx->end_frame();
    blur(front, front_a, front_b);
    gfx->set_default_target();
    gfx->begin_frame(width, height, false);
    gfx->set_glass_source(front, front_a);
  }
  void release_front() {
    gfx->destroy_render_target(front);
    gfx->destroy_render_target(front_a);
    gfx->destroy_render_target(front_b);
  }
  void blur(const render_target& from, render_target& a, render_target& b) {
    gfx->set_target(&a);
    gfx->begin_frame(a.width(), a.height(), false);
    gfx->draw_target(from, rect{0.0f, 0.0f, static_cast<float>(a.width()), static_cast<float>(a.height())});
    gfx->end_frame();
    const int radius = std::max(2, static_cast<int>(std::lround(9.0f * s)));
    gfx->draw_blur(a, b, 0, radius);
    gfx->draw_blur(b, a, 1, radius);
  }

  // A hairline that fades out at both ends.
  void hairline(float x0, float x1, float y, float alpha) {
    const float mid = (x0 + x1) * 0.5f;
    const color on{1.0f, 1.0f, 1.0f, alpha};
    const color off{1.0f, 1.0f, 1.0f, 0.0f};
    horizontal_gradient(x0, mid, y, y + 2.0f, off, on);
    horizontal_gradient(mid, x1, y, y + 2.0f, on, off);
  }

  void take_film() {
    if (!video.take(video_frame) || video.leaving() || video.path() != (film_boot ? startup_film : video_path)) return;
    const xmb::render::video_frame planes{
        video_frame.width, video_frame.height,
        {video_frame.planes[0].data(), video_frame.planes[1].data(), video_frame.planes[2].data()}};
    video_ready = gfx->upload_video(planes);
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
    find_wallpaper();
    const bool own = !wallpaper_now.empty() && wallpaper_now == theme.picture;
    rest_moving(own);
    const bool hidden = art_t * ui_t > 0.995f || cinema_t > 0.995f;
    const float blend = own && !hidden ? update_moving() : -1.0f;
    const float staged = own && !hidden ? stage.update(*gfx, time - stage_time, scene.width(), scene.height(), [this] { room_for_stage(); }) : 0.0f;
    stage_time = time;
    const bool film = settings.game_video == 2 && video_t > 0.004f && video_frame.width > 0;
    // Pictures stay as they are; only the bare waves need their edges smoothed.
    const bool bare = wallpaper_now.empty() && art_shown.empty() && !film;
    const float art = art_t * ui_t;
    const float shown = bare ? 0.0f
                             : std::max({wall_t, textures.get(wallpaper_key.of(wallpaper_now), 1920) != nullptr ? 1.0f : 0.0f,
                                         art, film ? video_t * ui_t : 0.0f});
    // Behind a picture that hides the waves there is nothing to smooth.
    const bool waves = waves_move() && (bare || settings.waves_over != 0 || shown < 0.996f);
    const bool msaa = scene_msaa.valid() && waves;
    const bool strips = msaa && scene_msaa.height() < scene.height();
    const bool soften = waves && bare && scene_aa && scene_raw.valid();
    render_target& target = scene;
    render_target& flat = soften ? scene_raw : scene;  // without samples yet
    const background_params asked = params;
    for (int from = 0; from < scene.height(); from += strips ? scene_msaa.height() : scene.height()) {
    params = asked;
    if (strips) {
      gfx->begin_band(scene_msaa, scene.height(), from);
    } else {
      gfx->set_target(msaa ? &scene_msaa : &flat);
      gfx->begin_frame(target.width(), target.height(), true, color{0.0f, 0.0f, 0.0f, 1.0f});
    }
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
    const auto cover = [&](ScreenKey& name, const std::string& path, float alpha, float dark = 0.36f) {
      if (path.empty() || alpha <= 0.004f) return;
      const TextureStore::Entry* entry = textures.get(name.of(path), 1920);
      if (entry == nullptr) return;
      gfx->draw_image(entry->texture,
                      fill_screen(static_cast<float>(entry->texture.width()),
                                  static_cast<float>(entry->texture.height())),
                      color{1.0f, 1.0f, 1.0f, alpha});
      veil(alpha, dark);
    };
    if (bare) {
      gfx->draw_background(params);
    } else {
      const wave_look look = params.look;
      params.look = {};
      gfx->draw_background(params);
      if (blend >= 0.0f) {
        const rect at = fill_screen(static_cast<float>(moving.picture().width),
                                    static_cast<float>(moving.picture().height));
        gfx->draw_image(moving_now, at, color{1.0f, 1.0f, 1.0f, 1.0f});
        if (blend > 0.004f) gfx->draw_image(moving_next, at, color{1.0f, 1.0f, 1.0f, blend});
        veil(1.0f, 0.18f);
      } else {
        if (staged < 0.996f && wall_t < 0.996f) cover(wallpaper_key, wallpaper_now, 1.0f, theme.ps3 && own ? 0.10f : 0.36f);
        if (wall_t > 0.004f && wall_width > 0.0f) {
          gfx->draw_video(fill_screen(wall_width, wall_height),
                          color{1.0f, 1.0f, 1.0f, wall_t}, 0.0f, true);
          veil(wall_t);
        }
        if (staged > 0.004f) {
          gfx->draw_target(stage.picture(), whole, blend_mode::alpha, staged);
          veil(staged, 0.10f);
        }
      }
      cover(art_key, art_shown, art);
      if (film) {
        gfx->draw_video(fill_screen(static_cast<float>(video_frame.width),
                                    static_cast<float>(video_frame.height)),
                        color{1.0f, 1.0f, 1.0f, video_t * ui_t});
        veil(video_t * ui_t);
      }
      params.look = look;
      params.backdrop = false;
      params.brightness *= settings.waves_over != 0 ? mix(1.0f, 0.55f, shown) : 1.0f - shown;
      if (waves || (params.sparks > 0.0f && params.brightness > 0.004f)) gfx->draw_background(params);
    }
    // Here and not over the scene: glass shows it too.
    if (show.on()) gfx->draw_rect(whole, color{0.0f, 0.0f, 0.0f, show.ground()});
    gfx->end_frame();
    if (strips) {
      gfx->resolve_band(scene_msaa, scene_band, flat, from);
    } else if (msaa) {
      gfx->resolve_target(scene_msaa, flat);
    }
    }
    if (soften) gfx->draw_smooth(scene_raw, scene);

    own_t = std::max(art_t, film ? video_t : 0.0f);
    if ((blur_t > 0.004f || spot_t > 0.004f || glass()) && blur_a.valid() && blur_b.valid()) {
      blur(scene, blur_a, blur_b);
    }
  }

  // ================================================= on the way to a game
  // Moves what is drawn next, a part of the menu with its middle at x, y.
  // False when nothing of it can be seen. put_back() after the last one.
  bool part(const flight::Spot& spot, float x, float y) {
    if (!show.on()) return true;
    flight::Way way = show.of(spot, lens.over(x), lens.down(y));
    if (spot.part == flight::Part::chosen && show.kind == flight::kTrains) way.alpha = 1.0f - show.centre();
    return part(way, x, y);
  }
  bool part(const flight::Way& way, float x, float y) {
    // On the way back even the unseen is drawn: its pictures load meanwhile.
    if (way.alpha <= 0.004f && !show.home) return false;
    const float unit = s / lens.scale;
    x = lens.over(x);
    y = lens.down(y);
    gfx->set_motion({way.scale, (x + way.x - (x - lens.x) * way.scale) * unit, (y + way.y - (y - lens.y) * way.scale) * unit, way.alpha});
    return true;
  }
  void put_back() {
    if (show.on()) rest();
  }
  // The chosen game goes to the middle by itself, its words stay behind.
  bool goes_to_centre() const { return show.kind == flight::kTrains && show_centred; }
  static constexpr float kCentreY = 438.0f, kCentreSize = 285.0f;
  bool part_to_centre(float x, float y, float size) {
    const float c = show.centre();
    return part(flight::Way{mix(1.0f, kCentreSize / std::max(size * lens.scale, 1.0f), c), (960.0f - lens.over(x)) * c,
                            (kCentreY - lens.down(y)) * c, 1.0f}, x, y);
  }
  bool part_aside() {
    const float c = show.centre();
    return part(flight::Way{1.0f, 300.0f * c, 0.0f, 1.0f - smooth(c / 0.4f)}, 0.0f, 0.0f);
  }
  int chosen_row(const Level& level) const {
    if (show.on() && show.home && show_centred && show_id != 0) {
      for (std::size_t i = 0; i < level.items.size(); ++i) {
        if (level.items[i].title_id == show_id) return static_cast<int>(i);
      }
    }
    return level.selected;
  }
  // The line the parts gather in and the name of the game.
  void draw_show() {
    if (!show.on()) return;
    if (show.kind == flight::kLine) {
      for (int i = 0; i < flight::kLineParts; ++i) {
        const float k = smooth((show.gathered(i) - 0.8f) / 0.2f);
        const float w = flight::kLineStep * k;
        const float middle = flight::kLineX + (static_cast<float>(i) + 0.5f) * flight::kLineStep;
        fill(middle - w * 0.5f, flight::kLineY - 1.1f, w + 0.5f, 2.2f, ink(0.7f * k));
      }
    }
    if (show.kind == flight::kTrains && !show_centred && show_id != 0) {
      draw_icon(show_icon, 960.0f, kCentreY, kCentreSize, smooth(show.centre()));
    }
    const float name = show.title();
    if (name > 0.004f) {
      draw_text(kBig, fit(kBig, show_name, 1500.0f), 960.0f, show.kind == flight::kLine ? 536.0f : 669.0f, name, Align::center);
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

  // Icons of games in lists can be smaller or larger.
  float art_scale() const {
    static constexpr std::array<float, 3> kScales{0.76f, 1.0f, 1.28f};
    return kScales[static_cast<std::size_t>(settings.icon_size)];
  }
  float pitch(const Level& level) const {
    if (level.compact) return 62.0f;
    for (const Item& item : level.items) {
      if (item.icon.art) return std::max(82.0f, 98.0f * art_scale());
    }
    return 82.0f;
  }

  // Left and right walk along one row, the cross steps aside for it.
  static bool wide_mode(const Level& level) { return level.mode == Mode::cover || level.mode == Mode::shelf; }

  // Rows dissolve at the screen edges instead of being cut.
  static float edge(float y) {
    return smooth((y + 20.0f) / 70.0f) * smooth((1085.0f - y) / 130.0f);
  }

  struct GridShape {
    float left, step, row, size, chosen;
  };
  static GridShape grid_shape(const Level& level) {
    if (level.across == 3) return {800.0f, 356.0f, 344.0f, 292.0f, 318.0f};
    if (level.across == 8) return {654.0f, 152.0f, 152.0f, 122.0f, 140.0f};
    if (level.cell_aspect > 1.2f) return {700.0f, 243.0f, 170.0f, 172.0f, 190.0f};
    return {700.0f, 243.0f, 240.0f, 196.0f, 222.0f};
  }
  static void grid_cell(const Level& level, int index, float& x, float& y) {
    const GridShape shape = grid_shape(level);
    x = shape.left + shape.step * static_cast<float>(index % level.across);
    const float middle = level.across == 3 ? 400.0f : kRowY;  // two large rows above the name
    y = middle + (static_cast<float>(index / level.across) - level.row) * shape.row;
  }

  // A row of covers on one floor, the chosen one large at its start.
  static constexpr float kShelfFloor = 720.0f;
  struct ShelfSpot {
    float x, size;
  };
  static ShelfSpot shelf_spot(float d) {
    constexpr float kFirst = 372.0f, kLarge = 400.0f, kSmall = 236.0f, kStep = 264.0f;
    constexpr float kNext = kFirst + (kLarge + kSmall) * 0.5f + 34.0f;
    const float near = clamp01(std::abs(d));
    const float far = std::max(0.0f, std::abs(d) - 1.0f);
    const float along = (kNext - kFirst) * near + kStep * far;
    return {kFirst + (d < 0.0f ? -along : along), mix(kLarge, kSmall, near)};
  }

  void draw_list(Level& level, float relative, bool root, float shift, float alpha) {
    const bool front = &level == &active();
    if (alpha <= 0.004f) return;
    const Magnify larger(*this, cross_lens());
    const float end = std::min(1830.0f, lens.left(1872.0f));          // of the longest lines
    const float value_x = std::min(kValueX, lens.left(1310.0f));
    const float cover_left = lens.left(kCoverLeft - 40.0f);
    const float back = clamp01(-relative);   // 1 = fully an ancestor
    const float spine = kSpineX + shift +
                        (relative < 0.0f ? (kSpineX - kAnchorX) * relative : 170.0f * relative);
    const float live = clamp01(1.0f - std::abs(relative));
    const float text_live = smooth(live * 1.6f - 0.6f);
    const float dim = 1.0f - 0.5f * panel_t;  // everything steps back for the panel
    if (level.items.empty()) {
      draw_text(kPanel, fit(kPanel, level.empty, std::min(1200.0f, end - spine + 60.0f)), spine - 60.0f, kRowY + 10.0f,
                0.75f * alpha * live);
      return;
    }
    const float step = pitch(level);
    const bool small = !root;
    const int chosen = chosen_row(level);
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
        float shown = edge(lens.down(y)) * alpha;
        if (front) shown *= 1.0f - (settings.focus_blur == 2 ? 0.86f : 0.30f) * smooth(spot_t) * (1.0f - focus);
        // Root rows pass behind the category icons on their way up.
        if (root && d < 0.0f && d > -1.0f) shown *= 1.0f - 0.9f * smooth(1.0f - std::abs(d + 0.5f) * 2.4f);
        const float ghost = mix(0.22f, 0.85f, focus);
        const float far = clamp01(relative + 2.0f);  // grandparents disappear
        const float icon_alpha = shown * far * mix(1.0f, ghost, back) * clamp01(1.0f - std::max(0.0f, relative));
        const float icon_light = item.running ? 1.0f : mix(mix(0.66f, 1.0f, focus), 1.0f, back);
        float size = 0.0f;
        if (item.icon.art) {
          const float scale = item.title_id != 0 ? art_scale() : 1.0f;
          size = mix(82.0f * scale, mix(std::min(176.0f * scale, 216.0f), 216.0f, panel_t), focus);
        } else if (small && !item.icon.badge) {
          size = mix(44.0f, 72.0f, focus);
        } else {
          size = mix(84.0f, 132.0f, focus);

        }
        size *= mix(1.0f, mix(0.72f, item.icon.art ? 0.62f : 1.0f, focus), back);
        const float x = spine + 140.0f * back * (1.0f - focus);
        const bool own = front && i == chosen && goes_to_centre();
        const bool seen = own ? part_to_centre(x, y, size)
                              : part(flight::row(i != chosen ? i - chosen : front ? 0 : -1), x, y);
        if (!seen) continue;
        if (!level.compact) draw_icon(item.icon, x, y, size, icon_alpha, icon_light * mix(1.0f - 0.3f * panel_t, 1.0f, focus));
        if (item.running && level.compact) running_sign(x, y, 30.0f, icon_alpha);
        if (item.running && !level.compact) draw_running(x, y, size, icon_alpha * (1.0f - back), item.icon.art ? 1.0f : 0.0f);
        if (own && !part_aside()) continue;

        const float label = shown * text_live * mix(0.74f, 1.0f, focus) * dim;
        if (label <= 0.004f) continue;
        const float text_x = spine + (small && !item.icon.art ? 66.0f : kTextX);
        const bool has_value = !item.value.empty();
        const bool beside_status = lens.down(y) > 50.0f && lens.down(y) < 170.0f;  // rows above the categories
        const float right = panel_t > 0.5f ? lens.left(panel_left() - 30.0f)
                            : item.live    ? value_x - 64.0f
                            : has_value    ? value_x - 30.0f
                            : beside_status ? lens.left(settings.status_style == 1 ? 1230.0f : 1316.0f)
                            : !item.cover.empty() ? cover_left
                            : item.title_id != 0 && (settings.big_cover != 0 || settings.game_video == 1)
                                ? cover_left
                                            : end;
        const float room = std::max(80.0f, right - text_x - (item.star ? 44.0f : 0.0f));
        const std::vector<std::string>* lines = nullptr;
        const bool described = !item.sub.empty();
        if (described && item.setting) lines = &wrap(kSub, item.sub, end - text_x);
        const float baseline = y + 12.0f - (described ? 13.0f * focus : 0.0f);
        draw_label(kTitle, item.title, text_x, baseline, room, label,
                   i == level.selected && panel_t < 0.5f ? focus : 0.0f);
        if (item.star) {
          const float w = std::min(room, text_width(kTitle, item.title));
          draw_glyph(icon_path("xmb/star"), text_x + w + 28.0f, baseline - 11.0f, 38.0f, label);
        }
        if (has_value && panel_t < 0.99f) {
          draw_text(kSub, fit(kSub, item.value, end - value_x), value_x, baseline - 1.0f,
                    label * (1.0f - panel_t));
        }
        if (item.live) draw_bars(value_x - 44.0f, baseline, label * (1.0f - panel_t));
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
    if (back > 0.02f && relative > -1.5f && part(flight::row(-1), spine, kRowY)) {
      draw_glyph(icon_path("buttons/icon_button_default_left"), spine + 128.0f, kRowY, 30.0f,
                 0.9f * back * alpha * clamp01(relative + 2.0f) * dim);
    }
    put_back();
  }

  float notice_alpha() const {
    return smooth(notice_time / 0.4f) * smooth((2.6f - notice_time) / 0.25f);
  }

  // A new trophy, at the top right as on the PS3.
  void draw_trophy_news() {
    if (trophies.news.empty() || trophies.news_time <= 0.0f) return;
    const TrophyRow& one = trophies.news.front();
    const float a = ui_t * smooth(trophies.news_time / 0.35f) * smooth((kTrophyNews - trophies.news_time) / 0.35f);
    if (a <= 0.004f) return;
    const std::string head = S("Вы получили трофей", "You have earned a trophy");
    const std::string name = fit(kPanel, one.title, 560.0f);
    const float w = std::max(text_width(kSub, head), text_width(kPanel, name)) + 176.0f;
    const float x = 1856.0f - w + 60.0f * (1.0f - smooth(trophies.news_time / 0.35f));
    if (glass()) {
      look_through();
      pane(x, 150.0f, w, 124.0f, 20.0f, a, 0.45f);
    } else {
      fill(x, 150.0f, w, 124.0f, color{0.0f, 0.0f, 0.0f, 0.62f * a});
      hairline(x, x + w, 149.0f, 0.6f * a);
      hairline(x, x + w, 273.0f, 0.6f * a);
    }
    draw_icon(trophy_icon(one.icon), x + 74.0f, 212.0f, 84.0f, a);
    draw_text(kSub, head, x + 138.0f, 200.0f, 0.8f * a);
    draw_text(kPanel, name, x + 138.0f, 242.0f, a);
  }

  void draw_grid(Level& level, float relative, float alpha) {
    const float live = clamp01(1.0f - std::abs(relative)) * alpha;
    if (live <= 0.004f) return;
    const float shift = relative > 0.0f ? 170.0f * relative : 250.0f * relative;
    const float dim = 1.0f - 0.5f * panel_t;
    const bool wide = level.cell_aspect > 1.2f;
    const GridShape shape = grid_shape(level);
    const int chosen = chosen_row(level);
    const int first = std::max(0, (static_cast<int>(level.row) - 4) * level.across);
    const int last = std::min(static_cast<int>(level.items.size()) - 1,
                              (static_cast<int>(level.row) + 6) * level.across);
    for (int pass = 0; pass < 2; ++pass) {
      for (int i = first; i <= last; ++i) {
        const bool selected = i == level.selected;
        if (selected != (pass == 1)) continue;
        float x = 0.0f;
        float y = 0.0f;
        grid_cell(level, i, x, y);
        const float shown = live * smooth((y - 170.0f) / 90.0f) * smooth(((level.across == 8 ? 950.0f : 1000.0f) - y) / 110.0f);
        if (shown <= 0.004f) continue;
        Item& item = level.items[static_cast<std::size_t>(i)];
        const float size = selected ? shape.chosen : shape.size;
        const bool own = i == chosen;
        const bool seen = own && goes_to_centre() ? part_to_centre(x + shift, y, size)
                          : part(own ? flight::row(0) : flight::tile(i % level.across, i / level.across - chosen / level.across, level.across), x + shift, y);
        if (!seen) continue;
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
        draw_icon(item.icon, x + shift, y, size, shown, selected || item.running ? 1.0f : 0.82f * dim);
        if (selected && !wide) draw_film(x + shift, y, size, size, 7.0f, shown * film_of(item, false));
        if (item.running) draw_running(x + shift, y, size, shown);
        if (item.star) {
          const float star = std::min(40.0f, size * 0.24f);
          draw_glyph(icon_path("xmb/star"), x + shift + (size - star) * 0.5f, y - (size - star) * 0.5f,
                     star, shown);
        }
      }
    }
    put_back();
    if (level.items.empty() || !part(flight::kBar, 1186.0f + shift, 1006.0f)) return;
    const Item& item = level.items[static_cast<std::size_t>(level.selected)];
    draw_text(kPanel, level.status, 1186.0f + shift, 222.0f, live * dim, Align::center);
    const float free = 1.0f - notice_alpha();  // messages use the same place
    draw_text(kTitle, fit(kTitle, item.title, 1160.0f), 1186.0f + shift, 1006.0f, live * dim * free,
              Align::center, 1.0f - panel_t);
    draw_text(kSub, fit(kSub, item.sub, 1160.0f), 1186.0f + shift, 1042.0f, live * dim * 0.85f * free,
              Align::center);
    put_back();
  }

  // A cover that faces the screen, with its reflection. `light` darkens it; a
  // picture of another shape keeps its own. The reflection goes `from` .. `to` of
  // the width: what a nearer cover hides must not shine through.
  void draw_cover(const texture* image, float cx, float cy, float size, float light, float alpha, float from = 0.0f, float to = 1.0f) {
    float w = size;
    float h = size;
    if (image != nullptr && image->width() > 0 && image->height() > 0) {
      const float shape = static_cast<float>(image->width()) / static_cast<float>(image->height());
      (shape > 1.0f ? h : w) = shape > 1.0f ? size / shape : size * shape;
    }
    std::array<vertex, 12> mesh{};
    std::size_t at = 0;
    const float left = cx - w * 0.5f;
    const float bottom = cy + size * 0.5f;  // all stand on one floor
    const auto put = [&](float u, float y, float tex_v, float a) {
      vertex out;
      out.x = (left + u * w) * s;
      out.y = y * s;
      out.u = u;
      out.v = tex_v;
      out.r = out.g = out.b = light;
      out.a = a;
      mesh[at++] = out;
    };
    const auto strip = [&](float u0, float u1, float y0, float v0, float a0, float y1, float v1, float a1) {
      put(u0, y0, v0, a0); put(u0, y1, v1, a1); put(u1, y0, v0, a0);
      put(u1, y0, v0, a0); put(u0, y1, v1, a1); put(u1, y1, v1, a1);
    };
    strip(0.0f, 1.0f, bottom - h, 0.0f, alpha, bottom, 1.0f, alpha);
    if (to > from) strip(from, to, bottom + 5.0f, 1.0f, alpha * 0.26f, bottom + 5.0f + h * 0.32f, 0.68f, 0.0f);
    xmb::render::triangle_draw draw;
    draw.vertices = mesh;
    draw.image = image;
    draw.depth = false;
    gfx->draw_textured_triangles({&draw, 1});
  }

  // Where a cover of the carousel stands, `d` places from the chosen one.
  struct FlowSpot {
    float x, size, light;
  };
  static FlowSpot flow_spot(float d) {
    const float far = std::abs(d);
    const float one = std::min(far, 1.0f);
    const float more = std::max(far - 1.0f, 0.0f);
    const float away = 372.0f * one + 322.0f * more;
    return {960.0f + (d < 0.0f ? -away : away), std::max(440.0f - 42.0f * one - 38.0f * more, 200.0f),
            std::max(mix(1.0f, 0.62f, one) - 0.22f * more, 0.14f)};
  }

  void draw_coverflow(Level& level, float relative, float alpha) {
    const float live = clamp01(1.0f - std::abs(relative)) * alpha;
    if (live <= 0.004f || level.items.empty()) return;
    const float dim = 1.0f - 0.4f * panel_t;
    const int center = static_cast<int>(std::lround(level.position));
    const int chosen = chosen_row(level);
    const int last = static_cast<int>(level.items.size()) - 1;
    for (int ring = 4; ring >= 0; --ring) {
      for (const int side : {-1, 1}) {
        if (ring == 0 && side == 1) continue;
        const int i = center + side * ring;
        if (i < 0 || i > last) continue;
        const float d = static_cast<float>(i) - level.position;
        const auto [x, size, lit] = flow_spot(d);
        const float light = lit * dim;  // darker behind a menu, never see-through
        const float middle = smooth(1.0f - std::abs(d) * 2.0f);
        const float shown = live * clamp01(4.0f - std::abs(d));
        const Item& item = level.items[static_cast<std::size_t>(i)];
        const TextureStore::Entry* entry = textures.get(item.icon.path, 512);
        const float y = 700.0f - size * 0.5f;
        if (!(i == chosen && goes_to_centre() ? part_to_centre(x, y, size) : part(flight::beside(i - chosen), x, y))) continue;
        if (entry == nullptr) {  // loading, or a game without an icon
          draw_cover(nullptr, x, y, size, light * 0.3f, shown, 0.0f, 0.0f);
          entry = textures.get(icon_path("categories/icon_category_game"));
          if (entry != nullptr) draw_glyph(icon_path("categories/icon_category_game"), x, y, size * 0.5f, shown * light * 0.6f);
          continue;
        }
        const float shape = static_cast<float>(entry->texture.width()) / static_cast<float>(std::max(entry->texture.height(), 1));
        const float w = shape > 1.0f ? size : size * shape;
        const float h = shape > 1.0f ? size / shape : size;
        soft_shadow(x, y + (size - h) * 0.5f, w, h, shown * entry->fade);
        if (middle > 0.0f) {  // a thin light edge around the chosen one
          gfx->draw_rounded_rect(box(x - w * 0.5f - 3.0f, y + size * 0.5f - h - 3.0f, w + 6.0f, h + 6.0f),
                                 color{1.0f, 1.0f, 1.0f, 0.85f * middle * dim * shown * entry->fade}, {});
        }
        const FlowSpot nearer = flow_spot(d > 0.0f ? d - 1.0f : d + 1.0f);
        const float hidden = std::abs(d) < 0.5f ? 0.0f : std::clamp((nearer.size * 0.5f + w * 0.5f - std::abs(x - nearer.x)) / w, 0.0f, 1.0f);
        draw_cover(&entry->texture, x, y, size, light, shown * entry->fade, d > 0.0f ? hidden : 0.0f, d > 0.0f ? 1.0f : 1.0f - hidden);
        if (i == level.selected) {
          draw_film(x, y, size, size, 0.0f, shown * film_of(item, false) * smooth(1.0f - std::abs(d) * 8.0f));
        }
        if (item.running) draw_running(x, y, size, shown * light);
      }
    }
    const Item& item = level.items[static_cast<std::size_t>(level.selected)];
    put_back();
    if (!part(flight::kBar, 960.0f, 900.0f)) return;
    fill(60.0f, 846.0f, 1800.0f, 2.0f, color{1.0f, 1.0f, 1.0f, 0.38f * live * dim});
    draw_text(kBig, fit(kBig, item.title, 1500.0f), 960.0f, 912.0f, live * dim, Align::center,
              0.8f * (1.0f - panel_t));
    draw_text(kSub, fit(kSub, item.sub, 1300.0f), 960.0f, 956.0f, live * dim * 0.85f, Align::center);
    put_back();
  }

  void draw_shelf(Level& level, float relative, float alpha) {
    const float live = clamp01(1.0f - std::abs(relative)) * alpha;
    if (live <= 0.004f || level.items.empty()) return;
    const float shift = 120.0f * relative;
    const float dim = 1.0f - 0.45f * panel_t;
    const int chosen = chosen_row(level);
    const int first = std::max(0, static_cast<int>(level.position) - 2);
    const int last = std::min(static_cast<int>(level.items.size()) - 1, static_cast<int>(level.position) + 7);
    for (int i = first; i <= last; ++i) {
      const ShelfSpot spot = shelf_spot(static_cast<float>(i) - level.position);
      const bool selected = i == level.selected;
      const float x = spot.x + shift;
      const float y = kShelfFloor - spot.size * 0.5f;
      const float shown = live * smooth((x + 60.0f) / 160.0f);
      if (shown <= 0.004f || x - spot.size * 0.5f > 1920.0f) continue;
      if (!(i == chosen && goes_to_centre() ? part_to_centre(x, y, spot.size) : part(flight::beside(i - chosen), x, y))) continue;
      const Item& item = level.items[static_cast<std::size_t>(i)];
      draw_icon(item.icon, x, y, spot.size, shown, selected || item.running ? 1.0f : 0.80f * dim);
      if (selected) {
        const float near = 1.0f - clamp01(std::abs(static_cast<float>(i) - level.position) * 4.0f);
        draw_film(x, y, spot.size, spot.size, 8.0f, shown * near * film_of(item, false));
        hairline(x - spot.size * 0.5f, x + spot.size * 0.5f, kShelfFloor + 16.0f, shown * near * (goes_to_centre() ? 1.0f - clamp01(show.centre() * 3.0f) : 1.0f));
      }
      if (item.running) draw_running(x, y, spot.size, shown);
      if (item.star) {
        draw_glyph(icon_path("xmb/star"), x + spot.size * 0.5f - 22.0f, y - spot.size * 0.5f + 22.0f, 38.0f, shown);
      }
    }
    // The name stands over the smaller covers, next to the large one.
    const Item& item = level.items[static_cast<std::size_t>(level.selected)];
    put_back();
    if (!part(flight::kBar, 960.0f, 420.0f)) return;
    const float left = 606.0f + shift;
    const float room = panel_t > 0.5f ? panel_left() - 30.0f - left : 1840.0f - left;
    draw_label(kBig, item.title, left, 396.0f, room, live * dim, panel_t < 0.5f ? 1.0f : 0.0f);
    draw_text(kSub, fit(kSub, item.sub, room), left, 442.0f, live * dim * 0.85f);
    draw_text(kSub, std::to_string(level.selected + 1) + " / " + std::to_string(level.items.size()), 372.0f + shift,
              776.0f, live * dim * 0.6f, Align::center);
    put_back();
  }

  void draw_level(std::size_t index, Level& level, float alpha) {
    const float relative = static_cast<float>(index) - depth;
    if (level.mode == Mode::grid) return draw_grid(level, relative, alpha);
    if (level.mode == Mode::cover) return draw_coverflow(level, relative, alpha);
    if (level.mode == Mode::shelf) return draw_shelf(level, relative, alpha);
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
    const Magnify larger(*this, cross_lens());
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
      if (!part(flight::icon(i - category), x, mix(kCatY, 281.0f, focus))) continue;
      draw_icon(column.icon, x, mix(kCatY, 281.0f, focus), mix(94.0f, 150.0f, focus), shown);
      draw_text(kCategory, column.label, x, 362.0f,
                alpha * hide * smooth(focus * 2.0f - 1.0f) * (1.0f - drilled) * dim *
                    (1.0f - 0.72f * smooth(spot_t)),
                Align::center);
    }
    put_back();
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
      const float k = (settings.big_cover == 2 ? 290.0f : 420.0f) / std::max(iw, ih) * mix(0.94f, 1.0f, big_t);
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
  color charge_color(float alpha) const {
    return device.charging        ? color{0.55f, 1.0f, 0.6f, alpha}
           : device.battery <= 15 ? color{1.0f, 0.42f, 0.36f, alpha}
                                  : ink(alpha);
  }
  // Both end at `x` on the right.
  void battery_sign(float x, float y, float alpha) {
    xmb::render::rounded_rect_style shell;
    shell.corner_radius = 4.0f * s;
    shell.border_width = 2.0f * s;
    shell.border_color = ink(alpha);
    gfx->draw_rounded_rect(box(x - 40.0f, y - 10.0f, 36.0f, 20.0f), color{0, 0, 0, 0}, shell);
    fill(x - 4.0f, y - 4.0f, 3.0f, 8.0f, ink(alpha));
    fill(x - 36.5f, y - 6.5f, 29.0f * clamp01(static_cast<float>(device.battery) / 100.0f), 13.0f, charge_color(alpha));
  }
  void signal_sign(float x, float y, float alpha) {
    for (int i = 0; i < 3; ++i) {
      const float h = 8.0f + 6.0f * static_cast<float>(i);
      fill(x - 22.0f + 9.0f * static_cast<float>(i), y + 10.0f - h, 6.0f, h,
           ink(alpha * (i < device.signal ? 1.0f : 0.3f)));
    }
  }

  // A line along `at`, 0..1, with soft edges: this mesh has no smoothing of its own.
  template <int kSteps, typename At>
  void soft_line(float w, color tone, At at) {
    std::array<vertex, static_cast<std::size_t>(kSteps) * 18> mesh;
    std::size_t n = 0;
    const float edge = 0.8f / s;
    const std::array<float, 4> across{-w * 0.5f - edge, -w * 0.5f + edge * 0.4f, w * 0.5f - edge * 0.4f, w * 0.5f + edge};
    const auto put = [&](int step, std::size_t side) {
      float x = 0.0f, y = 0.0f, nx = 0.0f, ny = 0.0f;
      at(static_cast<float>(step) / static_cast<float>(kSteps), x, y, nx, ny);
      color c = tone;
      if (side == 0 || side == 3) c.a = 0.0f;
      mesh[n++] = corner((x + nx * across[side]) * s, (y + ny * across[side]) * s, c);
    };
    for (int i = 0; i < kSteps; ++i) {
      for (std::size_t side = 0; side < 3; ++side) {
        put(i, side); put(i, side + 1); put(i + 1, side);
        put(i + 1, side); put(i, side + 1); put(i + 1, side + 1);
      }
    }
    gfx->draw_mesh(mesh);
  }
  // Turns are counted from the top, clockwise.
  template <int kSteps>
  void arc(float cx, float cy, float r, float w, float from, float to, color tone) {
    soft_line<kSteps>(w, tone, [&](float t, float& x, float& y, float& nx, float& ny) {
      const float a = mix(from, to, t) * 6.2831853f;
      nx = std::sin(a);
      ny = -std::cos(a);
      x = cx + nx * r;
      y = cy + ny * r;
    });
  }
  void wifi_sign(float cx, float cy, float alpha) {
    const float low = cy + 9.0f;
    const auto lit = [&](int i) { return ink(alpha * (device.signal >= i ? 1.0f : 0.3f)); };
    arc<12>(cx, low, 1.6f, 3.2f, 0.0f, 1.0f, lit(1));
    arc<12>(cx, low, 11.0f, 3.0f, -0.125f, 0.125f, lit(2));
    arc<16>(cx, low, 19.5f, 3.0f, -0.125f, 0.125f, lit(3));
  }

  // Without a frame: a large clock, a ring or a line that shows the charge.
  void draw_open_status(int style, float alpha) {
    constexpr float kRight = 1856.0f;
    char text[24];
    if (settings.clock_24h != 0) {
      std::snprintf(text, sizeof(text), "%d:%02d", clock.tm_hour, clock.tm_min);
    } else {
      std::snprintf(text, sizeof(text), "%d:%02d %s", clock.tm_hour % 12 == 0 ? 12 : clock.tm_hour % 12, clock.tm_min,
                    clock.tm_hour < 12 ? "AM" : "PM");
    }
    const std::string date = settings.date_format != 2 ? long_date(style == 1) : "";
    const bool battery = device.battery >= 0, wifi = device.network == 1;
    const float charge = clamp01(static_cast<float>(device.battery) / 100.0f);
    if (style == 1) {
      draw_text(kTime, text, kRight, 104.0f, alpha, Align::right);
      constexpr float y = 140.0f;
      float x = kRight;
      if (battery) {
        if (settings.battery_percent != 0) {
          const std::string percent = std::to_string(device.battery) + "%";
          draw_text(kSub, percent, x, y + 9.0f, alpha, Align::right);
          x -= text_width(kSub, percent) + 10.0f;
        }
        battery_sign(x, y, alpha);
        x -= 60.0f;
      }
      if (wifi) {
        signal_sign(x, y, alpha);
        x -= 46.0f;
      }
      draw_text(kSub, date, x, y + 9.0f, alpha, Align::right);
      return;
    }
    if (style == 2) {
      constexpr float cx = 1816.0f, cy = 100.0f, r = 37.0f;
      if (battery) arc<72>(cx, cy, r, 6.0f, 0.0f, 1.0f, ink(alpha * 0.28f));
      if (battery && charge > 0.0f) arc<72>(cx, cy, r, 6.0f, 0.0f, charge, charge_color(alpha));
      const float minutes = static_cast<float>(clock.tm_min) / 60.0f;
      const auto hand = [&](float turn, float length, float w) {
        const float dx = std::sin(turn * 6.2831853f), dy = -std::cos(turn * 6.2831853f);
        soft_line<1>(w, ink(alpha), [&](float t, float& x, float& y, float& nx, float& ny) {
          x = cx + dx * mix(-2.5f, length, t);
          y = cy + dy * mix(-2.5f, length, t);
          nx = -dy;
          ny = dx;
        });
      };
      hand((static_cast<float>(clock.tm_hour % 12) + minutes) / 12.0f, 17.0f, 5.0f);
      hand(minutes, 26.0f, 3.6f);
      const float x = cx - r - 26.0f;
      draw_text(kTitle, text, x, date.empty() ? cy + 12.0f : 96.0f, alpha, Align::right);
      draw_text(kSub, date, x, 128.0f, alpha, Align::right);
      if (wifi) wifi_sign(x - std::max(text_width(kTitle, text), text_width(kSub, date)) - 42.0f, cy, alpha);
      return;
    }
    const float clock_w = text_width(kTitle, text), date_w = text_width(kSub, date);
    const float whole = std::max(330.0f, clock_w + (date.empty() ? 0.0f : date_w + 32.0f) + (wifi ? 64.0f : 0.0f));
    const float left = kRight - whole;
    draw_text(kTitle, text, left, 94.0f, alpha);
    // The date stands in the middle of what is free.
    const float free = whole - clock_w - date_w - (wifi ? 32.0f : 0.0f);
    draw_text(kSub, date, wifi ? left + clock_w + free * 0.5f : kRight - date_w, 93.0f, alpha);
    if (wifi) wifi_sign(kRight - 15.0f, 83.0f, alpha);
    if (!battery) return;
    xmb::render::rounded_rect_style round;
    round.corner_radius = 2.5f * s;
    gfx->draw_rounded_rect(box(left, 112.0f, whole, 5.0f), ink(alpha * 0.28f), round);
    gfx->draw_rounded_rect(box(left, 112.0f, std::max(5.0f, whole * charge), 5.0f), charge_color(alpha), round);
  }

  void draw_status(float alpha) {
    if (alpha <= 0.004f) return;
    if (settings.status_style != 0) return draw_open_status(settings.status_style, alpha);
    const float y = 111.0f;
    if (glass()) {
      pane(1336.0f, 79.0f, 640.0f, 64.0f, 20.0f, alpha, 0.20f);  // it has its own edges
    } else {
      xmb::render::rounded_rect_style frame;
      frame.corner_radius = 4.0f * s;
      frame.border_width = 2.0f * s;
      frame.border_color = color{1.0f, 1.0f, 1.0f, 0.42f * alpha};
      gfx->draw_rounded_rect(box(1336.0f, 83.0f, 640.0f, 56.0f),
                             color{1.0f, 1.0f, 1.0f, 0.05f * alpha}, frame);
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
      battery_sign(x, y, alpha);
      x -= 62.0f;
    }
    if (device.network == 1) signal_sign(x, y, alpha);
  }

  // ============================================================== panels
  float panel_top(const Panel& panel) const {
    const int rows = std::min(kPanelRows, static_cast<int>(panel.options.size()));
    // Short menus start beside the focused row, long ones grow upwards.
    const float beside = settings.menu_scale != 0 ? kLargePanel.top(520.0f) : kRowY - 20.0f;
    return std::min(beside, 960.0f - static_cast<float>(rows - 1) * kPanelRow);
  }

  void draw_panel() {
    if (panel_t <= 0.004f) return;
    const Panel* panel = !panels.empty() ? &panels.back() : closing_panel ? &*closing_panel : nullptr;
    if (panel == nullptr) return;
    const Magnify larger(*this, panel_lens());
    const float t = smooth(panel_t);
    const float x = kPanelX + (1.0f - t) * 260.0f;
    const color tint{std::min(1.0f, bottom[0] * 0.5f + 0.5f), std::min(1.0f, bottom[1] * 0.5f + 0.5f),
                     std::min(1.0f, bottom[2] * 0.5f + 0.5f), 1.0f};
    const auto veil = [&](float a) { return color{tint.r, tint.g, tint.b, a * t}; };
    const auto shade = [&](float a) { return color{0.0f, 0.0f, 0.0f, a * t}; };
    if (glass()) {
      look_through();
      pane(x - 16.0f, -80.0f, 2016.0f - x, 1240.0f, 40.0f, t, 0.42f);
    } else {
      // A sheet of light from the edge of the list to the edge of the screen:
      // brightest at its left side, gone after a third of the width.
      horizontal_gradient(x, 1920.0f, 0.0f, 1080.0f, shade(0.20f), shade(0.34f));
      horizontal_gradient(x, x + 250.0f, 0.0f, 1080.0f, veil(0.26f), veil(0.20f));
      horizontal_gradient(x + 250.0f, x + 420.0f, 0.0f, 1080.0f, veil(0.20f), veil(0.0f));
    }
    if (!glass()) {
      horizontal_gradient(x - 26.0f, x, 0.0f, 1080.0f, shade(0.0f), shade(0.16f));
      fill(x - 2.0f, 0.0f, 2.0f, 1080.0f, color{1.0f, 1.0f, 1.0f, 0.55f * t});
    }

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
    if (glass()) {
      look_through();
      pane(-80.0f, 190.0f, 2080.0f, 700.0f, 44.0f, t, 0.40f);
    } else {
      for (const float y : {198.0f, 879.0f}) fill(0.0f, y, 1920.0f, 2.0f, color{1.0f, 1.0f, 1.0f, 0.35f * t});
    }
    const Dialog& d = *dialog;
    if (!d.rows.empty()) {
      const bool art = d.icon.art;
      const float head = art ? 190.0f : 130.0f;
      const float row = std::min(48.0f, (600.0f - head) / static_cast<float>(d.rows.size()));  // many still fit the band
      const float total = static_cast<float>(d.rows.size()) * row;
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

  void vertical_gradient(float y0, float y1, color top_tone, color low_tone) {
    const std::array<vertex, 6> quad{
        corner(0.0f, y0 * s, top_tone),        corner(0.0f, y1 * s, low_tone),
        corner(1920.0f * s, y0 * s, top_tone), corner(1920.0f * s, y0 * s, top_tone),
        corner(0.0f, y1 * s, low_tone),        corner(1920.0f * s, y1 * s, low_tone)};
    gfx->draw_mesh(quad);
  }

  // Played part, a knob, and the times under both ends.
  void draw_timeline(float x0, float x1, float y, double at, double length, float alpha) {
    const float part = length > 0.0 ? clamp01(static_cast<float>(at / length)) : 0.0f;
    xmb::render::rounded_rect_style bar;
    bar.corner_radius = 3.0f * s;
    gfx->draw_rounded_rect(box(x0, y - 3.0f, x1 - x0, 6.0f), color{1.0f, 1.0f, 1.0f, 0.28f * alpha}, bar);
    const float x = mix(x0, x1, part);
    if (x - x0 > 6.0f) gfx->draw_rounded_rect(box(x0, y - 3.0f, x - x0, 6.0f), ink(alpha), bar);
    xmb::render::rounded_rect_style knob;
    knob.corner_radius = 9.0f * s;
    gfx->draw_rounded_rect(box(x - 9.0f, y - 9.0f, 18.0f, 18.0f), ink(alpha), knob);
    draw_text(kSub, clock_text(at), x0, y + 42.0f, 0.85f * alpha);
    if (length > 0.0) draw_text(kSub, clock_text(length), x1, y + 42.0f, 0.85f * alpha, Align::right);
  }

  // Button hints in one line from `x`; returns where the next one starts.
  float draw_key(const char* button, const std::string& label, float x, float y, float alpha) {
    if (*button == '\0') {
      draw_glyph(icon_path("buttons/icon_button_default_down"), x + 16.0f, y, 26.0f, alpha);
    } else {
      draw_button(button, x + 16.0f, y, alpha);
    }
    draw_text(kSub, label, x + 42.0f, y + 9.0f, alpha);
    return x + 42.0f + text_width(kSub, label) + 40.0f;
  }

  // Three bars beside the song that plays.
  void draw_bars(float x, float y, float alpha) {
    const float loud = paused || held ? 0.0f : clamp01(audio.level() * 1.6f);
    for (int i = 0; i < 3; ++i) {
      const float n = static_cast<float>(i);
      const float beat = 0.55f + 0.45f * std::sin(static_cast<float>(time) * (7.0f + 2.3f * n) + n * 2.1f);
      const float h = 5.0f + 19.0f * loud * beat;
      fill(x + 8.0f * n, y - h, 5.0f, h, ink(alpha));
    }
  }

  void draw_player() {
    if (player_t <= 0.004f) return;
    const float t = smooth(player_t) * ui_t * (1.0f - smooth(dialog_t)) * (1.0f - viewer_t);
    fill(0.0f, 0.0f, 1920.0f, 1080.0f, color{0.0f, 0.0f, 0.0f, 0.24f * t});
    // The cover
    constexpr float kSize = 540.0f;
    const float cx = 500.0f - 60.0f * (1.0f - t);
    constexpr float cy = 475.0f;
    const TextureStore::Entry* entry =
        player_song.cover.empty() ? nullptr : textures.get(player_song.cover, 512);
    if (entry != nullptr) {
      const float iw = static_cast<float>(entry->texture.width());
      const float ih = static_cast<float>(entry->texture.height());
      const float k = kSize / std::max(iw, ih);
      const float a = t * entry->fade;
      soft_shadow(cx, cy, iw * k, ih * k, a);
      if (std::abs(iw / ih - 1.0f) < 0.02f) {
        draw_cover(&entry->texture, cx, cy, kSize, 1.0f, a);
      } else {  // not square: as it is
        gfx->draw_rounded_image(entry->texture, box(cx - iw * k * 0.5f, cy - ih * k * 0.5f, iw * k, ih * k),
                                color{1.0f, 1.0f, 1.0f, a}, 4.0f * s);
      }
    } else if (player_song.cover.empty() || textures.failed(player_song.cover)) {
      draw_icon(player_blank, cx, cy, kSize, t);
    }
    // Everything else steps back for the menu on the right.
    const float a = t * (1.0f - panel_t);
    if (a <= 0.004f) return;
    const float room = kPlayerEnd - kPlayerX;
    draw_text(kSub, S("Сейчас играет", "Now playing"), kPlayerX, 268.0f, 0.75f * a);
    draw_text(kSub, player_place, kPlayerEnd, 268.0f, 0.75f * a, Align::right);
    horizontal_gradient(kPlayerX, kPlayerEnd, 286.0f, 288.0f, color{1, 1, 1, 0.45f * a}, color{1, 1, 1, 0.08f * a});
    const bool loved = favourites.contains(playing);
    draw_label(kBig, player_song.title, kPlayerX, 356.0f, room - (loved ? 60.0f : 0.0f), a, 1.0f);
    if (loved) draw_glyph(icon_path("xmb/star"), kPlayerEnd - 20.0f, 340.0f, 44.0f, a);
    draw_text(kTitle, fit(kTitle, player_line, room), kPlayerX, 412.0f, 0.95f * a);
    draw_text(kSub, fit(kSub, player_album, room), kPlayerX, 456.0f, 0.78f * a);
    const double length = audio.duration() > 0.0 ? audio.duration() : player_song.seconds;
    draw_timeline(kPlayerX, kPlayerEnd, kTimelineY, std::min(audio.position(), std::max(length, 1.0)), length, a);
    const float middle = (kPlayerX + kPlayerEnd) * 0.5f;
    const std::array<const char*, 5> icons{
        "player/shuffle", "player/previous", paused ? "player/play" : "player/pause", "player/next",
        settings.music_repeat == 2 ? "player/repeat_one" : "player/repeat"};
    for (std::size_t i = 0; i < icons.size(); ++i) {
      const bool on = i == 0 ? settings.music_shuffle != 0 : i != 4 || settings.music_repeat != 0;
      draw_glyph(icon_path(icons[i]), middle + kControls[i], kControlsY, i == 2 ? 104.0f : 66.0f,
                 a * (on ? 1.0f : 0.38f));
      if (on && (i == 0 || i == 4)) {
        xmb::render::rounded_rect_style dot;
        dot.corner_radius = 4.0f * s;
        gfx->draw_rounded_rect(box(middle + kControls[i] - 4.0f, kControlsY + 46.0f, 8.0f, 8.0f), ink(a), dot);
      }
    }
    if (!player_next.empty()) {
      draw_text(kSmall, S("Далее", "Next"), kPlayerX, 826.0f, 0.65f * a);
      draw_text(kSub, fit(kSub, player_next, room), kPlayerX, 860.0f, 0.85f * a);
    }
    if (settings.hints == 0) return;
    float x = 122.0f;
    const float h = 0.85f * a * (1.0f - notice_alpha());
    x = draw_key("B", S("К списку", "Back to list"), x, 1010.0f, h);
    x = draw_key("A", paused ? S("Играть", "Play") : S("Пауза", "Pause"), x, 1010.0f, h);
    x = draw_key("L", S("Назад", "Previous"), x, 1010.0f, h);
    x = draw_key("R", S("Вперёд", "Next"), x, 1010.0f, h);
    x = draw_key("Y", S("Вперемешку", "Shuffle"), x, 1010.0f, h);
    x = draw_key("–", S("Повтор", "Repeat"), x, 1010.0f, h);
    x = draw_key("", S("Очередь", "Queue"), x, 1010.0f, h);
    draw_key("X", S("Параметры", "Options"), x, 1010.0f, h);
  }

  void draw_viewer() {
    if (viewer.empty() || viewer_t <= 0.004f) return;
    fill(0.0f, 0.0f, 1920.0f, 1080.0f, color{0.0f, 0.0f, 0.0f, viewer_t});
    const Photo& photo = viewer[static_cast<std::size_t>(viewer_index)];
    const auto whole = [&](float iw, float ih) {
      const float k = std::min(1920.0f / iw, 1080.0f / ih);
      return box(960.0f - iw * k * 0.5f, 540.0f - ih * k * 0.5f, iw * k, ih * k);
    };
    const bool whole_size = !photo.video && viewer_file && !viewer_file->empty();
    const TextureStore::Entry* entry = whole_size ? textures.get(full_size(*viewer_file), 1920) : nullptr;
    const TextureStore::Entry* shown = entry != nullptr ? entry : textures.get(photo.path, 512);
    if (shown != nullptr) {
      gfx->draw_image(shown->texture,
                      whole(static_cast<float>(shown->texture.width()), static_cast<float>(shown->texture.height())),
                      color{1.0f, 1.0f, 1.0f, viewer_t});
    }
    if (photo.video && video_frame.width > 0 && video_t > 0.004f) {
      gfx->draw_video(whole(static_cast<float>(video_frame.width), static_cast<float>(video_frame.height)),
                      color{1.0f, 1.0f, 1.0f, video_t * viewer_t});
    }
    const bool still = photo.video && (video.paused() || video.ended() || video.failed());
    const float a = viewer_t * (still ? 1.0f : 1.0f - smooth((viewer_idle - 2.6f) / 0.5f));
    if (a <= 0.004f) return;
    const color clear{0.0f, 0.0f, 0.0f, 0.0f};
    const float from = photo.video ? 790.0f : 880.0f;
    vertical_gradient(from, 1080.0f, clear, color{0.0f, 0.0f, 0.0f, 0.72f * a});
    const float line = photo.video ? 910.0f : 1018.0f;
    draw_text(kTitle, viewer_title, 122.0f, line, a);
    draw_text(kSub, viewer_place, 1798.0f, line, 0.85f * a, Align::right);
    if (!photo.video) {
      if (settings.hints != 0) {
        float x = draw_key("L", S("Назад", "Previous"), photo.pick.empty() ? 700.0f : 860.0f, line - 9.0f, 0.85f * a);
        x = draw_key("R", S("Вперёд", "Next"), x, line - 9.0f, 0.85f * a);
        if (!photo.pick.empty()) draw_key("A", photo.pick, x, line - 9.0f, 0.85f * a);
      }
      return;
    }
    if (video.failed()) {
      draw_text(kTitle, S("Видео не открылось", "Cannot play the video"), 960.0f, 552.0f, a, Align::center);
      return;
    }
    if (still) draw_glyph(icon_path(video.ended() ? "player/repeat" : "player/play"), 960.0f, 540.0f, 150.0f, a);
    draw_timeline(122.0f, 1798.0f, 950.0f, video.position(), video.duration(), a);
    if (settings.hints == 0) return;
    const float y = 1028.0f;
    float x = draw_key("A", still ? S("Смотреть", "Play") : S("Пауза", "Pause"), 560.0f, y, 0.85f * a);
    x = draw_key("L", S("Назад", "Previous"), x, y, 0.85f * a);
    x = draw_key("R", S("Вперёд", "Next"), x, y, 0.85f * a);
    draw_key("B", S("Закрыть", "Close"), x, y, 0.85f * a);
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
    if (film_boot) {
      fill(0.0f, 0.0f, 1920.0f, 1080.0f, color{0.0f, 0.0f, 0.0f, out});
      if (!video_ready || video_frame.height <= 0) return;
      const float k = std::min(1920.0f / static_cast<float>(video_frame.width), 1080.0f / static_cast<float>(video_frame.height));
      const float w = static_cast<float>(video_frame.width) * k;
      const float h = static_cast<float>(video_frame.height) * k;
      gfx->draw_video(box(960.0f - w * 0.5f, 540.0f - h * 0.5f, w, h), color{1.0f, 1.0f, 1.0f, out}, 0.0f);
      return;
    }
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
    const bool font_changed = gfx->use_font(settings.system_font);
    if (font_changed || gfx->text_cache_full()) {
      gfx->reset_text_cache();
      text_ids.clear();
      fitted.clear();
      wrapped.clear();
    }
    gfx->begin_text();
    bool targets = false;
    timed(slow_draw, "size", [&] { targets = sync_targets(); });
    timed(slow_draw, "film", [&] { take_film(); });
    // Behind the startup film there is nothing to see: the chip has the film only.
    const bool only_film = film_boot && booting && settings.startup != 0 && lock_t <= 0.0f;
    if (targets && !only_film) timed(slow_draw, "background", [&] { draw_scene(); });

    const rect screen{0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height)};
    const float bar = ui_t * (1.0f - smooth(dialog_t));
    const float under = bar * (1.0f - smooth(player_t));
    timed(slow_draw, "begin", [&] {
      gfx->set_default_target();
      gfx->begin_frame(width, height, true, color{0.0f, 0.0f, 0.0f, 1.0f});
    });
    if (targets && !only_film) {
      gfx->set_glass_source(scene, blur_a);
      gfx->draw_target(scene, screen);
      // Art and films chosen for the game are there to be seen: they only darken.
      const float spot = smooth(spot_t) * (1.0f - cinema_t);
      // The gentle way leaves the background alone, the strong one takes it away.
      const float strong = settings.focus_blur == 2 ? spot : 0.0f;
      const float soft = std::max(blur_t, strong * (1.0f - own_t * ui_t));
      if (soft > 0.004f && blur_a.valid()) gfx->draw_target(blur_a, screen, blend_mode::alpha, soft);
      gfx->draw_rect(screen, color{0.0f, 0.0f, 0.0f, std::max(0.14f * blur_t, 0.26f * strong)});
    }
    const bool covered = lock_t > 0.999f;  // by the lock screen: nothing of the menu is drawn
    if (!covered) draw_menu(bar, under);
    timed(slow_draw, "lock screen", [&] { draw_lock(); });
    if (const float black = std::max({launch_t, dark_t, show.curtain()}); black > 0.004f) {
      fill(0.0f, 0.0f, 1920.0f, 1080.0f, color{0.0f, 0.0f, 0.0f, black});
    }
    timed(slow_draw, "end", [&] { gfx->end_frame(); });
    letters_longest = std::max(letters_longest, std::exchange(letters_ms, 0.0));
  }

  void draw_menu(float bar, float under) {
    timed(slow_draw, "rows", [&] { draw_cross(under); });
    if (part(flight::kCover, kCoverLeft + 210.0f, kMiddleY)) timed(slow_draw, "cover", [&] { draw_big_cover(under); });
    put_back();
    timed(slow_draw, "player", [&] { draw_player(); });
    if (part(flight::kBar, 1635.0f, 111.0f)) {
      timed(slow_draw, "status", [&] {
        draw_status(bar * (1.0f - panel_t) * (1.0f - (settings.focus_blur == 2 ? 0.8f : 0.0f) * smooth(spot_t)));
      });
    }
    put_back();
    draw_show();
    timed(slow_draw, "panel", [&] { draw_panel(); });
    if (part(flight::kBar, 1700.0f, 975.0f)) timed(slow_draw, "hint", [&] { draw_hint(under); });
    put_back();
    timed(slow_draw, "dialog", [&] { draw_dialog(); });
    draw_viewer();
    draw_cinema();
    if (notice_time > 0.0f) {
      const float a = ui_t * notice_alpha();
      const float w = text_width(kPanel, notice) + 80.0f;
      const float wide = w * 0.5f + 60.0f;
      const color dark{0.0f, 0.0f, 0.0f, 0.62f * a};
      const color clear{0.0f, 0.0f, 0.0f, 0.0f};
      if (glass()) {
        look_through();
        pane(960.0f - w * 0.5f, 983.0f, w, 68.0f, 20.0f, a, 0.45f);
      } else {
        horizontal_gradient(960.0f - wide, 960.0f - wide * 0.5f, 985.0f, 1051.0f, clear, dark);
        fill(960.0f - wide * 0.5f, 985.0f, wide, 66.0f, dark);
        horizontal_gradient(960.0f + wide * 0.5f, 960.0f + wide, 985.0f, 1051.0f, dark, clear);
        hairline(960.0f - wide, 960.0f + wide, 984.0f, 0.6f * a);
        hairline(960.0f - wide, 960.0f + wide, 1050.0f, 0.6f * a);
      }
      draw_text(kPanel, notice, 960.0f, 1028.0f, a, Align::center);
    }
    draw_trophy_news();
    draw_boot();
  }

  void set_size(int w, int h) {
    width = std::max(1, w);
    height = std::max(1, h);
    s = static_cast<float>(height) / 1080.0f;
    select_styles();
    textures.screen(width, height);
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
  d.read_app_starts();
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
  d.load_way();
  d.platform.set_mixer([video = &d.video, audio = &d.audio](std::int16_t* out, std::size_t frames) {
    video->mix(out, frames);
    audio->mix(out, frames);
  });
  d.platform.art_key(d.settings.steamgriddb_key);
  d.columns = d.build_columns();
  for (std::size_t i = 0; i < d.columns.size(); ++i) {
    if (d.columns[i].id == "game") d.category = static_cast<int>(i);
  }
  d.category_position = static_cast<float>(d.category);
  // Coming back from a game is not a start of the console.
  d.startup_film = find_startup();
  if (d.settings.startup != 0 && (!d.platform.home().active || d.platform.home().first)) d.begin_boot();
  d.running_shown = d.platform.home().running;
  d.app_shown = d.platform.home().app;
  d.power_keys = d.platform.home().power_keys;  // presses a menu before this one has answered
  if (d.platform.home().locked && d.platform.home().running != 0) {
    d.lock();
    d.lock_resumes = d.locked;
  }
  if (d.platform.home().active && !d.platform.home().first && !d.booting && !d.locked) d.come_back();
  d.updated = d.platform.just_updated();
  d.chores.set_prepare([&d] { d.platform.prepare_worker(); });
  d.start_loader();
  d.start_music();
  d.start_roms();
  return true;
}

void Launcher::shutdown() {
  if (!impl_ || impl_->gfx == nullptr) return;
  Impl& d = *impl_;
  d.leave_music();  // HOME returns to the game without asking us
  d.chores.finish();
  d.music_halt = true;
  if (d.loader.joinable()) d.loader.join();
  if (d.music_loader.joinable()) d.music_loader.join();
  d.roms_stop = true;
  if (d.rom_loader.joinable()) d.rom_loader.join();
  if (d.unpacker.joinable()) d.unpacker.join();
  if (d.fitter.joinable()) d.fitter.join();
  d.wall.stop();
  if (d.scanner.joinable()) d.scanner.join();
  if (d.asker.joinable()) d.asker.join();
  d.platform.set_mixer({});
  d.audio.stop();
  if (d.kept_awake) d.platform.keep_awake(false);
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
void Launcher::hold_r(bool down) { impl_->hold_r(down); }
void Launcher::touch(Touch phase, float x, float y) { impl_->touch(phase, x, y); }
void Launcher::lock() { impl_->lock(); }
bool Launcher::dark() const { return impl_->dark; }
void Launcher::update(double dt) { impl_->update(dt); }
void Launcher::render() { impl_->render(); }
bool Launcher::exit_requested() const { return impl_->exit; }

void Launcher::report_frame_time(double average_ms, double late, double gpu_ms) {
  Impl& d = *impl_;
  if (d.settings.render_scale != 0 || d.booting) return;
  // One long frame is a file being read. A GPU a little too slow misses every
  // third frame or so, which is already 45 fps.
  // A smaller background helps the GPU only, not a processor that reads the card.
  const bool slow = average_ms > 17.8 && late > 0.1 && (gpu_ms < 0.0 || gpu_ms > 8.0);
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

std::string Launcher::slowest_step(bool drawing) {
  const auto slow = std::exchange(drawing ? impl_->slow_draw : impl_->slow, {});
  std::string out = slow.ms < 5.0 ? std::string{} : ", " + std::string(slow.name) + " " + std::to_string(static_cast<int>(slow.ms));
  if (drawing) {
    if (const double letters = std::exchange(impl_->letters_longest, 0.0); letters >= 2.0) out += ", new texts " + std::to_string(static_cast<int>(letters));
  }
  return out;
}

void Launcher::low_memory() { impl_->textures.let_go(); }
std::string Launcher::film_speed(bool& slow) {
  Impl& d = *impl_;
  const VideoPlayer::Speed now = d.wall.speed();
  const bool plays = !d.wall.path().empty() && !d.wall.leaving() && !d.wall.paused();
  slow = plays && d.time - d.wall_since > 2.0 && now.pictures < 20;
  if (!plays) return {};
  char text[96];
  std::snprintf(text, sizeof(text), ", film %d pictures of %.1f ms (decoding %.1f, fetching %.1f)", now.pictures, now.ms, now.decode, now.fetch);
  return text;
}
void Launcher::watch_memory(std::size_t free, std::size_t largest) {
  Impl& d = *impl_;
  if (d.wall.path().empty() || d.wall.leaving()) {  // a new film starts with a new count
    d.short_seconds = 0;
    return;
  }
  // What the driver needs next has to fit. It was refused nothing with 11 MB free
  // (log of 1.14.1). Right after a change of films the memory is in pieces for a
  // moment, so the pictures go first and the film only when that did not help.
  if (free >= (12u << 20) && largest >= (3u << 20)) {
    d.short_seconds = 0;
  } else if (++d.short_seconds > 3 || free < (8u << 20)) {
    d.short_seconds = 0;
    rest_film();
  } else {
    low_memory();
  }
}
void Launcher::rest_film() {
  if (!impl_->wall.path().empty()) VideoPlayer::give_way();
}
std::size_t Launcher::picture_bytes() const { return impl_->textures.bytes(); }

int Launcher::background_percent() const {
  return impl_->settings.render_scale == 0
             ? static_cast<int>(std::lround(impl_->auto_scale * 100.0f))
             : impl_->settings.render_scale;
}

bool Launcher::settled() const {
  Impl& d = *impl_;
  if (d.loading() || d.booting || d.unpacking || d.scanning || d.asking || d.home_state_wanted || d.fitting_now || !d.unpack_checked || d.textures.busy()) return false;
  if (d.moving.busy() || d.stage.busy() || d.show.on() || d.chores.busy() || d.video.leaving()) return false;
  {
    const std::lock_guard lock(d.inbox.mutex);
    if (d.inbox.titles || d.inbox.photos || d.inbox.homebrew) return false;
    if (d.music_started && !d.music_ready) return false;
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
  if (d.locked) out += " locked";
  if (d.dark) out += " dark";
  if (d.textures.without_first()) out += " no-background";
  if (d.scene.valid() && d.scene.width() != d.width) {
    out += " scene=" + std::to_string(d.scene.width()) + "x" + std::to_string(d.scene.height());
  }
  if (d.stage.playing()) out += " stage=" + std::to_string(d.stage.picture().width()) + "x" + std::to_string(d.stage.picture().height());
  if (d.scene_aa && d.waves_move() && d.scene.valid()) {
    out += !d.scene_msaa.valid() ? " edges=soft" : d.scene_msaa.height() < d.scene.height() ? " edges=strips" : "";
  }
  if (!d.wall.path().empty()) out += d.wall.paused() ? " wall-waits" : d.wall_t > 0.9f ? " wall-plays" : " wall-opens";
  if (d.dialog_open) out += " dialog";
  if (d.cinema) out += " film";
  if (d.viewer_open) {
    out += " viewer=" + std::to_string(d.viewer_index);
    if (d.watching()) {
      out += d.video.failed() ? " video-failed" : !d.video_ready ? " video-wait" : d.video.ended() ? " video-end"
             : d.video.paused() ? " video-paused" : " video-plays";
    }
  }
  if (d.player_open) out += " player";
  if (!d.playing.empty()) {
    out += " song=" + d.player_song.title + " at=" + Impl::clock_text(d.audio.position()) + " place=" + d.player_place;
    if (d.paused) out += " paused";
    if (d.held) out += " held";
  }
  return out;
}

}  // namespace xmb
