#include "title_media.hpp"

#include <cstdio>

namespace openxmb::switch_port {
namespace {

constexpr const char* kBaseDir = "sdmc:/switch/OpenXMB";
constexpr const char* kTitleDir = "sdmc:/switch/OpenXMB/titles";
constexpr const char* kSteamGridDbDir =
    "sdmc:/switch/OpenXMB/cache/steamgriddb";

constexpr const char* kSteamGridDbArtFiles[] = {
    ".png",
    ".jpg",
    ".jpeg",
};

constexpr const char* kBackgroundFiles[] = {
    "background.png",
    "background.jpg",
    "background.jpeg",
};
constexpr const char* kMusicFiles[] = {
    "music.ogg",
    "music.mp3",
    "music.wav",
    "music.flac",
};

[[nodiscard]] bool file_exists(const char* path) {
  FILE* file = std::fopen(path, "rb");
  if (file == nullptr) {
    return false;
  }
  std::fclose(file);
  return true;
}

[[nodiscard]] bool resolve(std::uint64_t application_id,
                           const char* const* names, std::size_t count,
                           char* out, std::size_t size) {
  if (out == nullptr || size == 0) {
    return false;
  }
  out[0] = '\0';
  if (application_id != 0) {
    char directory[192];
    std::snprintf(directory, sizeof(directory), "%s/%016llx", kTitleDir,
                  static_cast<unsigned long long>(application_id));
    for (std::size_t index = 0; index < count; ++index) {
      std::snprintf(out, size, "%s/%s", directory, names[index]);
      if (file_exists(out)) {
        return true;
      }
    }
  }
  for (std::size_t index = 0; index < count; ++index) {
    std::snprintf(out, size, "%s/%s", kBaseDir, names[index]);
    if (file_exists(out)) {
      return true;
    }
  }
  out[0] = '\0';
  return false;
}

}  // namespace

bool resolve_title_background(std::uint64_t application_id, char* out,
                              std::size_t size) {
  return resolve(application_id, kBackgroundFiles,
                 sizeof(kBackgroundFiles) / sizeof(kBackgroundFiles[0]), out,
                 size);
}

bool resolve_title_music(std::uint64_t application_id, char* out,
                         std::size_t size) {
  return resolve(application_id, kMusicFiles,
                 sizeof(kMusicFiles) / sizeof(kMusicFiles[0]), out, size);
}

void make_steamgriddb_cache_path(std::uint64_t application_id,
                                 const char* extension, char* out,
                                 std::size_t size) {
  if (out == nullptr || size == 0) {
    return;
  }
  std::snprintf(out, size, "%s/%016llx%s", kSteamGridDbDir,
                static_cast<unsigned long long>(application_id),
                extension != nullptr ? extension : "");
}

bool resolve_steamgriddb_art(std::uint64_t application_id, char* out,
                             std::size_t size) {
  if (application_id == 0 || out == nullptr || size == 0) {
    return false;
  }
  out[0] = '\0';
  for (const char* extension : kSteamGridDbArtFiles) {
    make_steamgriddb_cache_path(application_id, extension, out, size);
    if (file_exists(out)) {
      return true;
    }
  }
  out[0] = '\0';
  return false;
}

bool steamgriddb_cache_miss(std::uint64_t application_id) {
  if (application_id == 0) {
    return false;
  }
  char path[256];
  make_steamgriddb_cache_path(application_id, ".none", path, sizeof(path));
  return file_exists(path);
}

}  // namespace openxmb::switch_port
