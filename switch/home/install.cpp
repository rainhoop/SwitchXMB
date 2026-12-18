#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE 1  // fileno()
#endif
#include "install.hpp"

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace xmb::home {
namespace {

constexpr const char* kHomeMenu = "0100000000001000";  // qlaunch
constexpr const char* kMenuSlot = "0100000000001013";  // "My page", opened as the menu
constexpr const char* kHomebrew = "/homebrew.nsp";    // the loader as an application
constexpr const char* kStart = "/start.txt";           // what it opens
constexpr const char* kBorrowed = "/borrowed.txt";
constexpr const char* kBackup = ".before-switchxmb";

using Bytes = std::vector<unsigned char>;

bool exists(const std::string& path) {
  struct stat info {};
  return stat(path.c_str(), &info) == 0;
}

bool read_file(const std::string& path, Bytes& out) {
  out.clear();
  std::FILE* file = std::fopen(path.c_str(), "rb");
  if (file == nullptr) return false;
  unsigned char block[4096];
  std::size_t got = 0;
  while ((got = std::fread(block, 1, sizeof(block), file)) > 0) out.insert(out.end(), block, block + got);
  const bool good = std::ferror(file) == 0;
  std::fclose(file);
  return good;
}

// The service is close to 10 MB and has to look at its own file with little
// memory left, so programs are read in pieces.
template <typename Use>
bool each_block(const std::string& path, Use use) {
  std::FILE* file = std::fopen(path.c_str(), "rb");
  if (file == nullptr) return false;
  Bytes block(32768);
  std::size_t got = 0;
  bool good = true;
  while (good && (got = std::fread(block.data(), 1, block.size(), file)) > 0) good = use(block.data(), got);
  good = good && std::ferror(file) == 0;
  std::fclose(file);
  return good;
}

bool holds(const std::string& path, const Bytes& data) {
  std::size_t at = 0;
  return each_block(path, [&](const unsigned char* block, std::size_t size) {
           if (size > data.size() - at || std::memcmp(data.data() + at, block, size) != 0) return false;
           at += size;
           return true;
         }) && at == data.size();
}

std::string failure(const std::string& path) {
  return path + ": " + (errno != 0 ? std::strerror(errno) : "error");
}

// Written next to the target, read back and only then given its name.
std::string write_file(const std::string& path, const Bytes& data) {
  const std::string draft = path + ".new";
  errno = 0;
  std::FILE* file = std::fopen(draft.c_str(), "wb");
  if (file == nullptr) return failure(draft);
  bool good = std::fwrite(data.data(), 1, data.size(), file) == data.size();
  good = std::fflush(file) == 0 && good;
  good = fsync(fileno(file)) == 0 && good;
  good = std::fclose(file) == 0 && good;
  if (good && !holds(draft, data)) {
    errno = EIO;
    good = false;
  }
  if (good) {
    std::remove(path.c_str());  // the card's file system does not rename over a file
    good = std::rename(draft.c_str(), path.c_str()) == 0;
  }
  if (good) return {};
  const std::string why = failure(path);
  std::remove(draft.c_str());
  return why;
}

std::string folder(const Places& places, const char* id) {
  return places.card + "/atmosphere/contents/" + id;
}
std::string program(const Places& places, const char* id) { return folder(places, id) + "/exefs.nsp"; }

// FNV-1a: tells our files from those of another menu.
constexpr std::uint64_t kMarkStart = 0xcbf29ce484222325ULL;
void mark_more(std::uint64_t& hash, const unsigned char* data, std::size_t size) {
  for (std::size_t i = 0; i < size; ++i) hash = (hash ^ data[i]) * 0x100000001b3ULL;
}
std::string mark_text(std::uint64_t hash) {
  char text[24];
  std::snprintf(text, sizeof(text), "%016llx\n", static_cast<unsigned long long>(hash));
  return text;
}
std::string mark(const Bytes& data) {
  std::uint64_t hash = kMarkStart;
  mark_more(hash, data.data(), data.size());
  return mark_text(hash);
}
// Empty when the file cannot be read.
std::string mark_of(const std::string& path) {
  std::uint64_t hash = kMarkStart;
  const bool good = each_block(path, [&](const unsigned char* block, std::size_t size) {
    mark_more(hash, block, size);
    return true;
  });
  return good ? mark_text(hash) : std::string{};
}

std::string record(const Places& places, const char* id) { return places.data + "/" + id + ".txt"; }

bool ours(const Places& places, const char* id) {
  Bytes saved;
  const std::string now = mark_of(program(places, id));
  if (now.empty() || !read_file(record(places, id), saved)) return false;
  return std::string(saved.begin(), saved.end()).find(now) != std::string::npos;
}

void make_folders(const std::string& path) {
  for (std::size_t at = path.find('/', path.find(':') == std::string::npos ? 1 : path.find(':') + 2);
       at != std::string::npos; at = path.find('/', at + 1)) {
    mkdir(path.substr(0, at).c_str(), 0777);
  }
  mkdir(path.c_str(), 0777);
}

std::string put(const Places& places, const char* id, const Bytes& data) {
  make_folders(folder(places, id));
  const std::string target = program(places, id);
  if (exists(target) && !ours(places, id)) {
    const std::string backup = target + kBackup;
    std::remove(backup.c_str());
    errno = 0;
    if (std::rename(target.c_str(), backup.c_str()) != 0) return failure(backup);
  }
  // While the file changes both marks count, so a power cut in between does not
  // turn our own file into a stranger's.
  const std::string text = mark(data);
  Bytes both;
  if (exists(target)) (void)read_file(record(places, id), both);
  both.insert(both.end(), text.begin(), text.end());
  if (std::string why = write_file(record(places, id), both); !why.empty()) return why;
  if (std::string why = write_file(target, data); !why.empty()) return why;
  return write_file(record(places, id), Bytes(text.begin(), text.end()));
}

// Ours goes, whatever was there before returns. A file that is not ours stays.
std::string take(const Places& places, const char* id) {
  const std::string target = program(places, id);
  if (exists(target)) {
    if (!ours(places, id)) return target + ": not from SwitchXMB";
    errno = 0;
    if (std::remove(target.c_str()) != 0) {
      const std::string aside = target + ".off";
      std::remove(aside.c_str());
      if (std::rename(target.c_str(), aside.c_str()) != 0) return failure(target);
    }
  }
  const std::string backup = target + kBackup;
  errno = 0;
  if (exists(backup) && std::rename(backup.c_str(), target.c_str()) != 0) return failure(backup);
  std::remove(record(places, id).c_str());
  rmdir(folder(places, id).c_str());  // only when empty: themes keep files here
  return {};
}

}  // namespace

InstallState install_state(const Places& places) {
  if (!exists(places.card + "/atmosphere")) return InstallState::unsupported;
  if (!exists(program(places, kHomeMenu))) return InstallState::absent;
  if (!ours(places, kHomeMenu)) return InstallState::foreign;
  const auto same = [](const std::string& have, const std::string& want) {
    const std::string now = mark_of(have);
    return !now.empty() && now == mark_of(want);
  };
  for (const auto& [id, name] : {std::pair{kHomeMenu, "/home.nsp"}, std::pair{kMenuSlot, "/loader.nsp"}}) {
    if (!same(program(places, id), places.package + name)) return InstallState::outdated;
  }
  if (!same(places.data + kHomebrew, places.package + kHomebrew)) return InstallState::outdated;
  return InstallState::installed;
}

bool present(const Places& places) {
  return exists(program(places, kHomeMenu)) && exists(program(places, kMenuSlot));
}

std::string install(const Places& places, const std::string& menu) {
  if (!exists(places.card + "/atmosphere")) return "atmosphere: not found";
  if (!exists(menu)) return menu + ": not found";
  Bytes home, loader, homebrew;
  if (!read_file(places.package + "/home.nsp", home) || home.empty()) return "home.nsp: not readable";
  if (!read_file(places.package + "/loader.nsp", loader) || loader.empty()) return "loader.nsp: not readable";
  if (!read_file(places.package + kHomebrew, homebrew) || homebrew.empty()) return "homebrew.nsp: not readable";
  make_folders(places.data);
  const std::string line = menu + "\n";
  std::string why = write_file(places.data + "/menu.txt", Bytes(line.begin(), line.end()));
  std::remove((places.data + "/starts.txt").c_str());
  if (why.empty()) why = write_file(places.data + kHomebrew, homebrew);
  // The HOME menu itself comes last: until then the console starts as before.
  if (why.empty()) why = put(places, kMenuSlot, loader);
  if (why.empty()) why = put(places, kHomeMenu, home);
  if (!why.empty()) (void)uninstall(places);
  return why;
}

std::string uninstall(const Places& places) {
  return_title(places);
  // The HOME menu first. A leftover loader alone only spoils "My page".
  std::string why = take(places, kHomeMenu);
  if (why.empty() && ours(places, kMenuSlot)) why = take(places, kMenuSlot);
  if (why.empty()) std::remove((places.data + kHomebrew).c_str());
  return why;
}

std::string borrow_title(const Places& places, std::uint64_t title, const std::string& nro) {
  return_title(places);
  char id[24];
  std::snprintf(id, sizeof(id), "%016llX", static_cast<unsigned long long>(title));
  Bytes loader;
  if (!read_file(places.data + kHomebrew, loader) || loader.empty()) return "homebrew.nsp: not readable";
  if (exists(program(places, id)) || exists(folder(places, id) + "/exefs")) return std::string(id) + ": has a mod";
  const std::string target = nro + "\n";
  if (std::string why = write_file(places.data + kStart, Bytes(target.begin(), target.end())); !why.empty()) return why;
  // Noted first: whatever happens next, it is given back.
  if (std::string why = write_file(places.data + kBorrowed, Bytes(id, id + 16)); !why.empty()) return why;
  make_folders(folder(places, id));
  std::string why = write_file(program(places, id), loader);
  if (!why.empty()) return_title(places);
  return why;
}

void return_title(const Places& places) {
  Bytes saved;
  if (!read_file(places.data + kBorrowed, saved) || saved.size() != 16) return;
  const std::string id(saved.begin(), saved.end());
  if (id.find_first_not_of("0123456789ABCDEF") != std::string::npos) return;
  if (exists(program(places, id.c_str())) && std::remove(program(places, id.c_str()).c_str()) != 0) return;
  rmdir(folder(places, id.c_str()).c_str());  // only when empty
  std::remove((places.data + kBorrowed).c_str());
}

}  // namespace xmb::home
