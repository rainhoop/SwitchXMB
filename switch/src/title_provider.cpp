// Stage V4: real installed-title enumeration for the Switch HOME replacement.
//
// The desktop port used a deterministic fake catalogue. On hardware the Game
// rail is now fed by libnx `ns`: every installed application record is resolved
// to its NACP, which provides the localized name, the author and a JPEG icon.
// The scene module stays platform-neutral; this file only translates libnx
// data into `installed_title_input` entries.

#include "title_provider.hpp"

#include "log.hpp"

#include <switch.h>

#include <cstdio>
#include <sys/stat.h>

import openxmb.switch_scene;

namespace openxmb::switch_port {
namespace {

constexpr const char* kBaseDir = "sdmc:/switch/OpenXMB";
constexpr const char* kCacheDir = "sdmc:/switch/OpenXMB/cache";
constexpr const char* kIconDir = "sdmc:/switch/OpenXMB/cache/icons";
constexpr s32 kMaxRecords = 512;

void ensure_icon_dirs() {
  mkdir(kBaseDir, 0777);
  mkdir(kCacheDir, 0777);
  mkdir(kIconDir, 0777);
}

[[nodiscard]] bool file_exists(const char* path) {
  FILE* file = std::fopen(path, "rb");
  if (file == nullptr) {
    return false;
  }
  std::fclose(file);
  return true;
}

void make_icon_path(u64 application_id, char* out, std::size_t size) {
  std::snprintf(out, size, "%s/%016llx.jpg", kIconDir,
                static_cast<unsigned long long>(application_id));
}

// The NACP icon is a tail-embedded JPEG. Cache the exact bytes the console
// returned; SDL_image decodes it through the same load_texture() path as the
// port's own PNG icons.
void write_icon(const char* path, const NsApplicationControlData& data,
                u64 actual_size) {
  if (actual_size <= sizeof(NacpStruct)) {
    return;
  }
  std::size_t length = static_cast<std::size_t>(actual_size) -
                       sizeof(NacpStruct);
  if (length > sizeof(data.icon)) {
    length = sizeof(data.icon);
  }
  FILE* file = std::fopen(path, "wb");
  if (file == nullptr) {
    log_line("[OpenXMB] titles: cannot write icon cache %s", path);
    return;
  }
  std::fwrite(data.icon, 1, length, file);
  std::fclose(file);
}

}  // namespace

std::size_t load_installed_titles() {
  const Result init = nsInitialize();
  if (R_FAILED(init)) {
    log_line("[OpenXMB] titles: nsInitialize failed: 0x%08x", init);
    return 0;
  }

  ensure_icon_dirs();

  // Records and control data are large (NACP + 0x20000-byte icon), so keep them
  // off the thread stack. This runs once at startup, before the render loop.
  static NsApplicationRecord records[kMaxRecords]{};
  static NsApplicationControlData control{};

  s32 written = 0;
  const Result listed =
      nsListApplicationRecord(records, kMaxRecords, 0, &written);
  if (R_FAILED(listed)) {
    log_line("[OpenXMB] titles: nsListApplicationRecord failed: 0x%08x",
             listed);
    nsExit();
    return 0;
  }
  if (written < 0) {
    written = 0;
  }
  const s32 capped = written > kMaxRecords ? kMaxRecords : written;
  log_line("[OpenXMB] titles: %d installed application records%s", capped,
           written > kMaxRecords ? " (capped)" : "");

  begin_installed_titles();
  std::size_t added = 0;

  for (s32 index = 0; index < capped; ++index) {
    const u64 application_id = records[index].application_id;

    u64 actual_size = 0;
    const Result control_result = nsGetApplicationControlData(
        NsApplicationControlSource_Storage, application_id, &control,
        sizeof(control), &actual_size);

    char name[0x200] = {};
    char author[0x100] = {};
    char icon_path[96] = {};

    if (R_SUCCEEDED(control_result)) {
      NacpLanguageEntry* entry = nullptr;
      if (R_SUCCEEDED(
              nsGetApplicationDesiredLanguage(&control.nacp, &entry)) &&
          entry != nullptr) {
        // NACP strings are fixed-size and are not guaranteed to be
        // null-terminated at the maximum length.
        std::snprintf(name, sizeof(name), "%.*s",
                      static_cast<int>(sizeof(entry->name)), entry->name);
        std::snprintf(author, sizeof(author), "%.*s",
                      static_cast<int>(sizeof(entry->author)), entry->author);
      }
      make_icon_path(application_id, icon_path, sizeof(icon_path));
      if (!file_exists(icon_path)) {
        write_icon(icon_path, control, actual_size);
      }
    } else {
      log_line("[OpenXMB] titles: control data failed for %016llx: 0x%08x",
               static_cast<unsigned long long>(application_id), control_result);
    }

    if (name[0] == '\0') {
      std::snprintf(name, sizeof(name), "Title %016llx",
                    static_cast<unsigned long long>(application_id));
    }

    const installed_title_input input{
        .name = name,
        .author = author,
        .icon_path = icon_path,
        .application_id = application_id,
    };
    if (add_installed_title(input)) {
      ++added;
    } else {
      log_line("[OpenXMB] titles: catalogue rejected %016llx",
               static_cast<unsigned long long>(application_id));
    }

    if ((index % 25) == 0) {
      log_line("[OpenXMB] titles: resolved %d/%d", index + 1, capped);
    }
  }

  nsExit();
  log_line("[OpenXMB] titles: %zu installed titles in the Game rail", added);
  return added;
}

}  // namespace openxmb::switch_port
