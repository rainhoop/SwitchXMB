#include "title_media.hpp"

#include <cstdio>

namespace openxmb::switch_port {
namespace {

constexpr const char* kSteamGridDbDir =
    "sdmc:/switch/SwitchXMB/cache/steamgriddb";

constexpr const char* kSteamGridDbArtFiles[] = {
    ".png",
    ".jpg",
    ".jpeg",
};

[[nodiscard]] bool file_exists(const char* path) {
  FILE* file = std::fopen(path, "rb");
  if (file == nullptr) {
    return false;
  }
  std::fclose(file);
  return true;
}

}  // namespace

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
