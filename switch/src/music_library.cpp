// Stage V6: enumerate the user's SD-card music folder for the Music rail.
//
// Everything is done once during startup: readdir() fills the scene's static
// music board, strips the extension for the display label and leaves the full
// path for music_play(). Nothing here runs in the render loop and the folder is
// never modified.

#include "music_library.hpp"

#include "log.hpp"

#include <switch.h>

#include <cctype>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <sys/stat.h>

import openxmb.switch_scene;

namespace openxmb::switch_port {
namespace {

constexpr const char* kMusicDir = "sdmc:/switch/OpenXMB/music";
constexpr const char* kExtensions[] = {".ogg", ".mp3", ".wav", ".flac"};

[[nodiscard]] bool is_audio_file(const char* name) {
  const std::size_t length = std::strlen(name);
  for (const char* extension : kExtensions) {
    const std::size_t extension_length = std::strlen(extension);
    if (length <= extension_length) {
      continue;
    }
    const char* tail = name + length - extension_length;
    bool matches = true;
    for (std::size_t index = 0; index < extension_length; ++index) {
      const auto left = static_cast<unsigned char>(tail[index]);
      const auto right = static_cast<unsigned char>(extension[index]);
      if (std::tolower(left) != std::tolower(right)) {
        matches = false;
        break;
      }
    }
    if (matches) {
      return true;
    }
  }
  return false;
}

}  // namespace

std::size_t load_music_tracks() {
  mkdir("sdmc:/switch/OpenXMB", 0777);
  mkdir(kMusicDir, 0777);

  begin_music_tracks();

  DIR* directory = opendir(kMusicDir);
  if (directory == nullptr) {
    log_line("[OpenXMB] music: %s is missing or unreadable", kMusicDir);
    return 0;
  }

  std::size_t loaded = 0;
  while (const dirent* entry = readdir(directory)) {
    if (entry->d_name[0] == '.') {
      continue;
    }
    if (!is_audio_file(entry->d_name)) {
      continue;
    }

    // Display label: the file name without its extension.
    char title[300] = {};
    std::snprintf(title, sizeof(title), "%s", entry->d_name);
    char* dot = std::strrchr(title, '.');
    if (dot != nullptr) {
      *dot = '\0';
    }

    char path[512] = {};
    std::snprintf(path, sizeof(path), "%s/%s", kMusicDir, entry->d_name);
    if (add_music_track(path, title)) {
      ++loaded;
    } else {
      log_line("[OpenXMB] music: catalogue full, skipping %s", entry->d_name);
      break;
    }
  }
  closedir(directory);

  music_catalogue().sort();
  log_line("[OpenXMB] music: %zu track(s) from %s", loaded, kMusicDir);
  return loaded;
}

}  // namespace openxmb::switch_port
