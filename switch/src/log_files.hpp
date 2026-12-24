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
}  // namespace xmb
