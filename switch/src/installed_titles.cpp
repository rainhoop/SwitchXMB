// Installed-title source for the Switch HOME-menu port: libnx `ns`.
//
// Every installed application record is resolved to its NACP control data,
// which supplies the localized name, the author and a JPEG icon. The icon is
// cached verbatim under sdmc:/switch/OpenXMB/cache/icons/<id>.jpg and decoded
// later by the shared SDL_image texture path. Titles without usable control
// data still produce a Game row (fallback name "Title <id>", no icon).

#include "installed_titles.hpp"

#include "log.hpp"

#include <switch.h>

#include <cstdio>
#include <sys/stat.h>

namespace openxmb::switch_port {
namespace {

constexpr const char* kBaseDir = "sdmc:/switch/OpenXMB";
constexpr const char* kCacheDir = "sdmc:/switch/OpenXMB/cache";
constexpr const char* kIconDir = "sdmc:/switch/OpenXMB/cache/icons";
constexpr s32 kMaxRecords = 512;

void ensure_icon_dirs() {
  mkdir("sdmc:/switch", 0777);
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

// The NACP icon is a tail-embedded JPEG in NsApplicationControlData. Cache
// the exact bytes the console returned; SDL_image decodes them through the
// same load_texture() path as the port's own PNG icons.
[[nodiscard]] bool write_icon(const char* path,
                              const NsApplicationControlData& data,
                              u64 actual_size) {
  if (actual_size <= sizeof(NacpStruct)) {
    return false;
  }
  std::size_t length =
      static_cast<std::size_t>(actual_size) - sizeof(NacpStruct);
  if (length > sizeof(data.icon)) {
    length = sizeof(data.icon);
  }
  if (length == 0) {
    return false;
  }
  FILE* file = std::fopen(path, "wb");
  if (file == nullptr) {
    return false;
  }
  const std::size_t written = std::fwrite(data.icon, 1, length, file);
  std::fclose(file);
  return written == length;
}

}  // namespace

std::vector<maxmb::installed_title> load_installed_titles() {
  std::vector<maxmb::installed_title> titles;
  const Result init = nsInitialize();
  if (R_FAILED(init)) {
    log_line("[OpenXMB] titles: nsInitialize failed: 0x%08x", init);
    return titles;
  }
  ensure_icon_dirs();

  // Records and control data are large (NACP + 0x20000-byte icon), so keep
  // them off the thread stack. This runs once at startup, before any frame.
  static NsApplicationRecord records[kMaxRecords]{};
  static NsApplicationControlData control{};

  s32 written = 0;
  const Result listed =
      nsListApplicationRecord(records, kMaxRecords, 0, &written);
  if (R_FAILED(listed)) {
    log_line("[OpenXMB] titles: nsListApplicationRecord failed: 0x%08x",
             listed);
    nsExit();
    return titles;
  }
  if (written < 0) {
    written = 0;
  }
  const s32 capped = written > kMaxRecords ? kMaxRecords : written;
  log_line("[OpenXMB] titles: listed %d installed application records%s", capped,
           written > kMaxRecords ? " (capped)" : "");

  titles.reserve(static_cast<std::size_t>(capped));
  int control_failures = 0;
  int icons_cached = 0;
  int icons_written = 0;
  int icons_missing = 0;

  for (s32 index = 0; index < capped; ++index) {
    const u64 application_id = records[index].application_id;
    char name[0x200] = {};
    char author[0x100] = {};
    char icon_path[128] = {};
    bool have_control = false;

    u64 actual_size = 0;
    const Result control_result = nsGetApplicationControlData(
        NsApplicationControlSource_Storage, application_id, &control,
        sizeof(control), &actual_size);
    if (R_SUCCEEDED(control_result)) {
      have_control = true;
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
    } else {
      ++control_failures;
      log_line("[OpenXMB] titles: control data failed for %016llx: 0x%08x",
               static_cast<unsigned long long>(application_id),
               control_result);
    }

    if (name[0] == '\0') {
      std::snprintf(name, sizeof(name), "Title %016llx",
                    static_cast<unsigned long long>(application_id));
    }

    if (have_control) {
      make_icon_path(application_id, icon_path, sizeof(icon_path));
      if (file_exists(icon_path)) {
        ++icons_cached;
      } else if (write_icon(icon_path, control, actual_size)) {
        ++icons_written;
      } else {
        log_line("[OpenXMB] titles: no usable icon data for %016llx (%s)",
                 static_cast<unsigned long long>(application_id),
                 "control data carried no icon");
        icon_path[0] = '\0';
      }
    }
    if (icon_path[0] == '\0') {
      ++icons_missing;
    }

    maxmb::installed_title title;
    title.application_id = application_id;
    title.name = name;
    title.author = author;
    title.icon_path = icon_path;
    titles.push_back(std::move(title));
  }

  nsExit();
  log_line("[OpenXMB] titles: %zu installed titles in the Game column "
           "(control failures=%d, icons cached=%d written=%d missing=%d)",
           titles.size(), control_failures, icons_cached, icons_written,
           icons_missing);
  return titles;
}

bool launch_installed_title(std::uint64_t application_id) {
  const Result result = appletRequestLaunchApplication(
      static_cast<u64>(application_id), nullptr);
  log_line("[OpenXMB] titles: launch %016llx -> 0x%08x",
           static_cast<unsigned long long>(application_id), result);
  return R_SUCCEEDED(result);
}

}  // namespace openxmb::switch_port
