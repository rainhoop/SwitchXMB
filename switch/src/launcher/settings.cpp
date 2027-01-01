#include "launcher/settings.hpp"

#include "log.hpp"
#include "paths.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <sys/stat.h>

namespace xmb {
namespace {

constexpr const char* kConfigPath = XMB_DATA_DIR "/config.txt";
constexpr const char* kConfigTemp = XMB_DATA_DIR "/config.tmp";

struct Field {
  const char* key;
  int Settings::*value;
  int min;
  int max;
};

constexpr Field kFields[] = {
    {"language", &Settings::language, 0, 10},
    {"color", &Settings::color, -1, 100},
    {"waves", &Settings::waves, 0, 11},
    {"waves_over", &Settings::waves_over, 0, 1},
    {"picture", &Settings::picture, 0, 1},
    {"panels", &Settings::panels, 0, 1},
    {"day_night", &Settings::day_night, 0, 5},
    {"wave_brightness", &Settings::wave_brightness, 40, 140},
    {"wave_speed_pct", &Settings::wave_speed, 0, 200},
    {"particles", &Settings::particles, 0, 1},
    {"system_font", &Settings::system_font, 0, 7},
    {"render_scale", &Settings::render_scale, 0, 100},
    {"antialias", &Settings::antialias, 0, 1},
    {"status_look", &Settings::status_style, 0, 3},
    {"battery_percent", &Settings::battery_percent, 0, 1},
    {"hints", &Settings::hints, 0, 1},
    {"startup_mode", &Settings::startup, 0, 2},
    {"launch_way", &Settings::launch_motion, 0, 5},
    {"clock_24h", &Settings::clock_24h, 0, 1},
    {"date_format", &Settings::date_format, 0, 2},
    {"ui_volume", &Settings::ui_volume, 0, 3},
    {"music_volume", &Settings::music_volume, 0, 3},
    {"game_music", &Settings::game_music, 0, 1},
    {"music_shuffle", &Settings::music_shuffle, 0, 1},
    {"music_repeat", &Settings::music_repeat, 0, 2},
    {"music_dark", &Settings::music_dark, 0, 4},
    {"music_in_games", &Settings::music_in_games, 0, 1},
    {"homebrew_memory", &Settings::homebrew_memory, 0, 1},
    {"lock_screen", &Settings::lock_screen, 0, 2},
    {"sort", &Settings::sort, 0, 3},
    {"app_sort", &Settings::app_sort, 0, 3},
    {"game_view", &Settings::game_view, 0, 6},
    {"folder_view", &Settings::folder_view, 0, 7},
    {"icon_size", &Settings::icon_size, 0, 2},
    {"game_line", &Settings::game_line, 0, 3},
    {"game_art", &Settings::game_art, 0, 1},
    {"game_video", &Settings::game_video, 0, 2},
    {"focus_blur", &Settings::focus_blur, 0, 2},
    {"video_sound", &Settings::video_sound, 0, 3},
    {"big_cover", &Settings::big_cover, 0, 2},
    {"auto_art", &Settings::auto_art, 0, 2},
    {"photo_tab", &Settings::show_photo, 0, 1},
    {"music_tab", &Settings::show_music, 0, 1},
    {"apps_tab", &Settings::show_apps, 0, 1},
    {"menu_scale", &Settings::menu_scale, 0, 1},
    {"rom_tabs", &Settings::rom_tabs, 0, 1},
    {"trophy_tab", &Settings::show_trophies, 0, 1},
    {"rom_covers", &Settings::rom_covers, 0, 1},
    {"trophy_news", &Settings::trophy_news, 0, 1},
    {"logs", &Settings::logs, 0, 1},
    {"update_auto", &Settings::update_auto, 0, 1},
    {"update_day", &Settings::update_day, 0, 1000000},
};

struct TextField {
  const char* key;
  std::string Settings::*value;
};

constexpr TextField kTextFields[] = {
    {"steamgriddb_key", &Settings::steamgriddb_key},
    {"trophy_user", &Settings::trophy_user},
    {"trophy_key", &Settings::trophy_key},
    {"active_user", &Settings::active_user},
    {"homebrew_title", &Settings::homebrew_title},
    {"rom_off", &Settings::rom_off},
    {"rom_emulators", &Settings::rom_emulators},
    {"theme", &Settings::theme},
    {"icons", &Settings::icons},
    {"wallpaper", &Settings::wallpaper},
    {"update_later", &Settings::update_later},
    {"update_known", &Settings::update_known},
};

bool exists(const char* path) {
  struct stat info{};
  return stat(path, &info) == 0;
}

bool copy_file(const char* from, const char* to) {
  std::FILE* in = std::fopen(from, "rb");
  if (in == nullptr) return false;
  std::FILE* out = std::fopen(to, "wb");
  if (out == nullptr) {
    std::fclose(in);
    return false;
  }
  char buffer[16384];
  bool ok = true;
  std::size_t count = 0;
  while ((count = std::fread(buffer, 1, sizeof(buffer), in)) > 0) {
    if (std::fwrite(buffer, 1, count, out) != count) {
      ok = false;
      break;
    }
  }
  std::fclose(in);
  if (std::fclose(out) != 0) ok = false;
  if (!ok) std::remove(to);
  return ok;
}

}  // namespace

void make_folders() {
  for (const char* folder :
       {"sdmc:/switch", kDataDir, XMB_DATA_DIR "/cache", kIconCacheDir, kNroCacheDir, kUserCacheDir, kArtCacheDir,
        kThumbDir, kCoverDir, kBoxDir, kSceneDir, kTitleDir, kMusicDir, kPlaylistDir, kContentDir, kThemeDir, kWallpaperDir,
        kStartupDir}) {
    mkdir(folder, 0777);
  }
}

void load_settings(Settings& out) {
  std::FILE* file = std::fopen(kConfigPath, "r");
  if (file == nullptr) return;
  char line[512];
  while (std::fgets(line, sizeof(line), file) != nullptr) {
    std::string_view text(line);
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r' ||
                             text.back() == ' ')) {
      text.remove_suffix(1);
    }
    const std::size_t split = text.find('=');
    if (text.empty() || text.front() == '#' || split == std::string_view::npos) {
      continue;
    }
    const std::string_view key = text.substr(0, split);
    const std::string value(text.substr(split + 1));
    for (const TextField& field : kTextFields) {
      if (key == field.key) out.*field.value = value;
    }
    for (const Field& field : kFields) {
      if (key != field.key) continue;
      char* end = nullptr;
      const long number = std::strtol(value.c_str(), &end, 10);
      if (end != value.c_str() && *end == '\0') {
        out.*field.value =
            static_cast<int>(std::clamp<long>(number, field.min, field.max));
      }
      break;
    }
  }
  std::fclose(file);
  if (out.color > 17 && (out.color != 100 || out.theme.empty())) out.color = -1;
  // A tiny background from a hand-edited file would look broken.
  if (out.render_scale != 0) out.render_scale = std::max(out.render_scale, 50);
}

bool save_settings(const Settings& settings) {
  // Written to a temporary file first: a full card or a crash mid-write must
  // not cost the user their settings (or the SteamGridDB key).
  std::FILE* file = std::fopen(kConfigTemp, "w");
  if (file == nullptr) {
    log_line("[xmb] config: cannot write %s", kConfigTemp);
    return false;
  }
  bool ok = std::fputs("# SwitchXMB settings\n", file) >= 0;
  for (const Field& field : kFields) {
    ok = std::fprintf(file, "%s=%d\n", field.key, settings.*field.value) > 0 && ok;
  }
  for (const TextField& field : kTextFields) {
    ok = std::fprintf(file, "%s=%s\n", field.key, (settings.*field.value).c_str()) > 0 && ok;
  }
  ok = std::fclose(file) == 0 && ok;
  if (!ok) {
    std::remove(kConfigTemp);
    log_line("[xmb] config: write failed, previous settings kept");
    return false;
  }
  std::remove(kConfigPath);  // FAT rename does not replace an existing file
  return std::rename(kConfigTemp, kConfigPath) == 0;
}

void migrate_legacy_data() {
  for (const char* name : {"config.txt"}) {
    char from[256];
    char to[256];
    std::snprintf(from, sizeof(from), "%s/%s", kLegacyDir, name);
    std::snprintf(to, sizeof(to), "%s/%s", kDataDir, name);
    if (exists(to) || !exists(from)) continue;
    log_line("[xmb] migrate %s: %s", name, copy_file(from, to) ? "copied" : "failed");
  }
}

}  // namespace xmb
