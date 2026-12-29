#pragma once

// Where the logs lie and whether there are any. Shared by the menu and the
// service that opens it.

#include "paths.hpp"

#include <cstdio>
#include <cstring>

namespace xmb {
inline constexpr const char* kLogDir = XMB_DATA_DIR "/logs";

// The setting, read by itself: a log begins before the settings are loaded.
inline bool logs_wanted() {
  std::FILE* file = std::fopen(XMB_DATA_DIR "/config.txt", "r");
  if (file == nullptr) return true;
  char line[512];
  bool wanted = true;
  while (std::fgets(line, sizeof(line), file) != nullptr) {
    if (std::strncmp(line, "logs=", 5) == 0) wanted = line[5] != '0';
  }
  std::fclose(file);
  return wanted;
}

// One file each: the menu, the service, the crashes. Once it is longer than
// `limit` the newer half stays.
inline void keep_newest(const char* path, long limit) {
  std::FILE* from = std::fopen(path, "rb");
  if (from == nullptr) return;
  std::fseek(from, 0, SEEK_END);
  const long size = std::ftell(from);
  if (size <= limit) {
    std::fclose(from);
    return;
  }
  char fresh[160];
  std::snprintf(fresh, sizeof(fresh), "%s.new", path);
  std::FILE* to = std::fopen(fresh, "wb");
  if (to == nullptr) {
    std::fclose(from);
    return;
  }
  std::fseek(from, size - limit / 2, SEEK_SET);
  for (int c = std::fgetc(from); c != EOF && c != '\n'; c = std::fgetc(from)) {}  // the rest of a line
  char part[2048];
  bool written = true;
  while (const std::size_t got = std::fread(part, 1, sizeof(part), from)) {
    written = std::fwrite(part, 1, got, to) == got && written;
  }
  std::fclose(from);
  written = std::fclose(to) == 0 && written;
  if (!written) {
    std::remove(fresh);
    return;
  }
  std::remove(path);
  std::rename(fresh, path);
}
}  // namespace xmb
