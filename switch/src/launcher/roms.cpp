#include "launcher/roms.hpp"

#include "launcher/library.hpp"
#include "log.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <map>
#include <optional>
#include <string_view>
#include <sys/stat.h>

namespace xmb {
namespace {

constexpr RomEmulator kNes[]{{"fceumm", "FCEUmm", true}, {"nestopia", "Nestopia", true}, {"mesen", "Mesen", true}};
constexpr RomEmulator kSnes[]{{"snes9x", "Snes9x", true}, {"snes9x2010", "Snes9x 2010", true}, {"mesen-s", "Mesen-S", true}};
constexpr RomEmulator kN64[]{{"mupen64plus_next", "Mupen64Plus-Next", true}};
constexpr RomEmulator kGb[]{{"gambatte", "Gambatte", true}, {"mgba", "mGBA", false}, {"mgba", "mGBA", true}, {"sameboy", "SameBoy", true}};
constexpr RomEmulator kGba[]{{"mgba", "mGBA", false}, {"mgba", "mGBA", true}, {"vba_next", "VBA Next", true}};
constexpr RomEmulator kDs[]{{"melonds", "melonDS", false}, {"melonds", "melonDS", true}, {"desmume", "DeSmuME", true}};
constexpr RomEmulator kSega8[]{{"genesis_plus_gx", "Genesis Plus GX", true}, {"gearsystem", "Gearsystem", true}, {"picodrive", "PicoDrive", true}};
constexpr RomEmulator kMega[]{{"genesis_plus_gx", "Genesis Plus GX", true}, {"picodrive", "PicoDrive", true}};
constexpr RomEmulator kDreamcast[]{{"flycast", "Flycast", true}};
constexpr RomEmulator kPlayStation[]{{"pcsx_rearmed", "PCSX ReARMed", true}};
constexpr RomEmulator kPsp[]{{"ppsspp", "PPSSPP", false, true}, {"ppsspp", "PPSSPP", true}};

// Folder names as in RetroPie, which other launchers use too.
constexpr RomSystem kSystems[]{
    {"nes", "NES", "nes|famicom|fc", "|nes|unif|unf|fds|zip|7z|", "Nintendo - Nintendo Entertainment System", kNes},
    {"snes", "SNES", "snes|sfc", "|sfc|smc|swc|fig|bs|st|zip|7z|", "Nintendo - Super Nintendo Entertainment System", kSnes},
    {"n64", "Nintendo 64", "n64", "|z64|n64|v64|zip|7z|", "Nintendo - Nintendo 64", kN64},
    {"gb", "Game Boy", "gb|gbc", "|gb|gbc|dmg|zip|7z|", "Nintendo - Game Boy|Nintendo - Game Boy Color", kGb},
    {"gba", "Game Boy Advance", "gba", "|gba|zip|7z|", "Nintendo - Game Boy Advance", kGba},
    {"nds", "Nintendo DS", "nds|ds", "|nds|dsi|", "Nintendo - Nintendo DS", kDs},
    {"mastersystem", "Master System", "mastersystem|sms", "|sms|bms|zip|7z|", "Sega - Master System - Mark III", kSega8},
    {"megadrive", "Mega Drive", "megadrive|genesis|md", "|md|mdx|gen|smd|bin|68k|sgd|zip|7z|", "Sega - Mega Drive - Genesis", kMega},
    {"gamegear", "Game Gear", "gamegear|gg", "|gg|zip|7z|", "Sega - Game Gear", kSega8},
    {"dreamcast", "Dreamcast", "dreamcast|dc", "|gdi|cdi|chd|cue|m3u|", "Sega - Dreamcast", kDreamcast},
    {"psx", "PlayStation", "psx|ps1", "|cue|chd|pbp|m3u|iso|img|ccd|mdf|", "Sony - PlayStation", kPlayStation},
    {"psp", "PSP", "psp", "|iso|cso|chd|pbp|", "Sony - PlayStation Portable", kPsp},
};
constexpr int kDeepest = 4;              // folders below /roms
constexpr int kDeepestOnCard = 7;        // PPSSPP: /switch/ppsspp/config/ppsspp/PSP/GAME/<game>
constexpr int kMostFolders = 20000;
constexpr std::size_t kMostRoms = 4000;  // every row takes memory of the menu

std::vector<std::string> split(const char* text) {
  std::vector<std::string> out(1);
  for (; *text != '\0'; ++text) {
    if (*text == '|') {
      out.emplace_back();
    } else {
      out.back() += *text;
    }
  }
  return out;
}

std::string lower(std::string text) {
  for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return text;
}

std::string stem_of(const std::string& file) {
  const std::size_t dot = file.rfind('.');
  return dot == std::string::npos || dot == 0 ? file : file.substr(0, dot);
}
std::string type_of(const std::string& file) {
  const std::size_t dot = file.rfind('.');
  return dot == std::string::npos ? std::string{} : lower(file.substr(dot + 1));
}

// What a file is by its type alone; "zip", "chd" and the like need a folder that names the console.
int system_of_type(const std::string& type) {
  static const std::map<std::string, const char*> kSure{
      {"nes", "nes"}, {"unf", "nes"}, {"unif", "nes"}, {"fds", "nes"}, {"sfc", "snes"}, {"smc", "snes"}, {"swc", "snes"},
      {"z64", "n64"}, {"n64", "n64"}, {"v64", "n64"}, {"gb", "gb"}, {"gbc", "gb"}, {"gba", "gba"}, {"nds", "nds"}, {"dsi", "nds"},
      {"sms", "mastersystem"}, {"gg", "gamegear"}, {"gdi", "dreamcast"}, {"cdi", "dreamcast"}, {"cso", "psp"}};
  const auto at = kSure.find(type);
  if (at == kSure.end()) return -1;
  for (std::size_t n = 0; n < std::size(kSystems); ++n) {
    if (std::string_view(kSystems[n].id) == at->second) return static_cast<int>(n);
  }
  return -1;
}
// A disc image names its console in the volume descriptor: "PSP GAME", "PLAYSTATION".
int system_of_image(const std::string& path) {
  char name[17]{};
  std::FILE* file = std::fopen(path.c_str(), "rb");
  if (file == nullptr) return -1;
  const bool read = std::fseek(file, 0x8008, SEEK_SET) == 0 && std::fread(name, 1, 16, file) == 16;
  std::fclose(file);
  const std::string_view text = name;
  const char* id = !read ? "" : text.starts_with("PSP GAME") ? "psp" : text.starts_with("PLAYSTATION") ? "psx" : "";
  for (std::size_t n = 0; n < std::size(kSystems); ++n) {
    if (std::string_view(kSystems[n].id) == id) return static_cast<int>(n);
  }
  return -1;
}
bool takes(int system, const std::string& type) {
  return std::string_view(kSystems[static_cast<std::size_t>(system)].extensions).find("|" + type + "|") != std::string_view::npos;
}
// Consoles the folders of a path name, the outer one first.
std::vector<int> named_systems(const std::string& path) {
  std::vector<int> out;
  for (std::size_t at = 0; at < path.size();) {
    const std::size_t end = std::min(path.find('/', at), path.size());
    const std::string part = "|" + lower(path.substr(at, end - at)) + "|";
    for (std::size_t n = 0; n < std::size(kSystems) && part.size() > 2; ++n) {
      if (("|" + std::string(kSystems[n].folders) + "|").find(part) != std::string::npos) out.push_back(static_cast<int>(n));
    }
    at = end + 1;
  }
  return out;
}
// -1 = not a game.
int system_of(const std::string& folder, const std::string& file, const std::vector<int>& named) {
  const std::string type = type_of(file);
  if (type.empty() || lower(stem_of(file)) == "readme") return -1;
  for (const int system : named) {
    if (takes(system, type)) return system;
  }
  return type == "iso" ? system_of_image(folder + "/" + file) : system_of_type(type);
}

struct Listing {
  std::vector<std::string> files;
  std::vector<std::string> folders;
  bool there = false;
};
Listing list(const std::string& path) {
  Listing out;
  DIR* dir = opendir(path.back() == ':' ? (path + "/").c_str() : path.c_str());  // the card itself
  if (dir == nullptr) return out;
  out.there = true;
  while (const dirent* entry = readdir(dir)) {
    const std::string name = entry->d_name;
    if (name.empty() || name.front() == '.') continue;
    bool folder = entry->d_type == DT_DIR;
    if (entry->d_type == DT_UNKNOWN) {
      struct stat info{};
      folder = stat((path + "/" + name).c_str(), &info) == 0 && S_ISDIR(info.st_mode);
    }
    (folder ? out.folders : out.files).push_back(name);
  }
  closedir(dir);
  return out;
}

// Pictures by the name of their game, in small letters.
using Pictures = std::map<std::string, std::string>;
void add_pictures(Pictures& out, const std::string& folder, const std::vector<std::string>& files) {
  for (const std::string& file : files) {
    const std::string type = type_of(file);
    if (type == "png" || type == "jpg" || type == "jpeg") out.try_emplace(lower(stem_of(file)), folder + "/" + file);
  }
}

// RetroArch writes "_" for what a file name must not have.
std::string thumbnail_name(std::string name) {
  for (char& c : name) {
    if (std::strchr("&*/:`<>?\\|", c) != nullptr) c = '_';
  }
  return lower(name);
}

std::uint64_t rom_id(std::string_view place) {
  std::uint64_t hash = 0xcbf29ce484222325ULL;
  for (const char c : place) hash = (hash ^ static_cast<unsigned char>(c)) * 0x100000001b3ULL;
  return 0xE000000000000000ULL | (hash >> 4);  // games of the console begin with 01 or 05
}

struct Walk {
  const std::string& root;
  const std::string& retroarch;
  std::array<std::vector<Rom>, std::size(kSystems)> found{};
  std::array<std::optional<Pictures>, std::size(kSystems)> boxes{};
  std::set<std::string> done{};  // folders
  std::size_t count = 0;
  std::map<std::string, int> strange{};  // types that are not games of these consoles

  const Pictures& thumbnails(int system) {
    std::optional<Pictures>& out = boxes[static_cast<std::size_t>(system)];
    if (!out) {
      out.emplace();
      for (const std::string& box : split(kSystems[static_cast<std::size_t>(system)].thumbnails)) {
        const std::string folder = retroarch + "/thumbnails/" + box + "/Named_Boxarts";
        add_pictures(*out, folder, list(folder).files);
      }
    }
    return *out;
  }

  // `left`: how many folders deeper it may go.
  void folder(const std::string& path, int left) {
    if (!done.insert(lower(path)).second) return;
    const Listing here = list(path);
    const std::size_t before = count;
    Pictures pictures;
    add_pictures(pictures, path, here.files);
    for (const std::string& inside : here.folders) {
      const std::string name = lower(inside);
      if (name != "images" && name != "covers" && name != "media") continue;
      add_pictures(pictures, path + "/" + inside, list(path + "/" + inside).files);
    }
    std::set<std::string> parts;  // discs a playlist names
    for (const std::string& file : here.files) {
      if (type_of(file) == "m3u") read_playlist(path + "/" + file, parts);
    }
    const bool inside_root = path.starts_with(root);
    const std::vector<int> named = named_systems(inside_root ? path.substr(root.size()) : path);
    for (const std::string& file : here.files) {
      if (parts.contains(lower(file)) || count >= kMostRoms) continue;
      const int system = system_of(path, file, named);
      if (system < 0) {
        if (inside_root && strange.size() < 40) ++strange[type_of(file)];
        continue;
      }
      std::string stem = stem_of(file);
      if (lower(stem) == "eboot") stem = path.substr(path.rfind('/') + 1);  // PSP/GAME/<Name>/EBOOT.PBP
      Rom rom;
      rom.system = system;
      rom.path = path + "/" + file;
      rom.id = rom_id(inside_root ? std::string_view(rom.path).substr(root.size()) : std::string_view(rom.path));
      rom.name = stem;
      if (const auto own = pictures.find(lower(stem)); own != pictures.end()) {
        rom.cover = own->second;
      } else {
        const Pictures& art = thumbnails(system);
        if (const auto box = art.find(thumbnail_name(stem)); box != art.end()) rom.cover = box->second;
      }
      found[static_cast<std::size_t>(system)].push_back(std::move(rom));
      ++count;
    }
    if (inside_root && left >= kDeepest - 1) {  // /roms and the folders in it
      log_line("[xmb] roms: %s: %s%d files, %d folders, %d games", path.c_str(), here.there ? "" : "not opened, ", static_cast<int>(here.files.size()),
               static_cast<int>(here.folders.size()), static_cast<int>(count - before));
    }
    if (left <= 0) return;
    for (const std::string& inside : here.folders) {
      const std::string name = lower(inside);
      if (name != "images" && name != "covers" && name != "media") folder(path + "/" + inside, left - 1);
    }
  }

  static void read_playlist(const std::string& path, std::set<std::string>& parts) {
    std::FILE* file = std::fopen(path.c_str(), "r");
    if (file == nullptr) return;
    char line[1024];
    for (int n = 0; n < 32 && std::fgets(line, sizeof(line), file) != nullptr; ++n) {
      line[std::strcspn(line, "\r\n")] = '\0';
      if (line[0] != '\0' && line[0] != '#') parts.insert(lower(line));
    }
    std::fclose(file);
  }
};

}  // namespace

std::span<const RomSystem> rom_systems() { return kSystems; }

std::string rom_name(const std::string& file) {
  const std::string stem = stem_of(file);
  std::string out;
  int inside = 0;  // "(Europe)", "[!]"
  for (const char c : stem) {
    if (c == '(' || c == '[') {
      ++inside;
    } else if (c == ')' || c == ']') {
      inside = std::max(0, inside - 1);
    } else if (inside == 0) {
      out += c == '_' ? ' ' : c;
    }
  }
  std::string tidy;
  for (const char c : out) {
    if (c != ' ' || (!tidy.empty() && tidy.back() != ' ')) tidy += c;
  }
  while (!tidy.empty() && tidy.back() == ' ') tidy.pop_back();
  for (const char* article : {"The", "A", "An"}) {
    const std::string late = std::string(", ") + article;
    const std::size_t at = tidy.find(late);
    if (at == std::string::npos) continue;
    const std::string rest = tidy.substr(at + late.size());
    if (!rest.empty() && !rest.starts_with(" -")) continue;
    tidy = std::string(article) + " " + tidy.substr(0, at) + rest;
    break;
  }
  return tidy.empty() ? stem : tidy;
}

RomScan scan_roms(const std::string& root, const std::string& retroarch, const std::vector<std::string>& places) {
  RomScan out;
  constexpr std::string_view kCore = "_libretro_libnx.nro";
  for (const std::string& file : list(retroarch + "/cores").files) {
    if (file.ends_with(kCore)) out.cores.insert(file.substr(0, file.size() - kCore.size()));
  }
  Walk walk{root, retroarch};
  walk.folder(root, kDeepest);
  for (const std::string& place : places) walk.folder(place, 0);
  for (std::vector<Rom>& found : walk.found) {
    // Two versions of a game keep what tells them apart.
    std::map<std::string, int> seen;
    for (const Rom& rom : found) ++seen[lower(rom_name(rom.name + "."))];
    for (Rom& rom : found) {
      std::string name = rom_name(rom.name + ".");
      if (seen[lower(name)] == 1) rom.name = std::move(name);
    }
    std::stable_sort(found.begin(), found.end(), [](const Rom& a, const Rom& b) { return compare_names(a.name, b.name) < 0; });
    for (Rom& rom : found) {
      if (out.roms.size() < kMostRoms) out.roms.push_back(std::move(rom));
    }
  }
  for (const auto& [type, files] : walk.strange) {
    out.other += (out.other.empty() ? "." : "  .") + (type.empty() ? "?" : type.substr(0, 8)) + " " + std::to_string(files);
    if (type == "zip" || type == "7z" || type == "rar") out.archives += files;
  }
  if (!out.other.empty()) log_line("[xmb] roms: other files in the folder: %s", out.other.c_str());
  log_line("[xmb] roms: %d games, %d cores of RetroArch%s", static_cast<int>(out.roms.size()), static_cast<int>(out.cores.size()),
           out.roms.size() >= kMostRoms ? ", the rest is left out" : "");
  return out;
}

std::vector<std::string> find_rom_places(const std::string& card, const std::string& root, const std::atomic<bool>& stop) {
  // Of the system, of programs and with thousands of files.
  static const std::set<std::string> kSkip{"nintendo", "atmosphere", "bootloader", "emummc", "sxos", "warmboot_mariko", "themes",
                                           "switchxmb", "openxmb", "cores", "thumbnails", "database", "info", "shaders",
                                           "savestates", "saves", "cheats", "overlays", "assets", "autoconfig", "system", "nand"};  // PSP/NAND/EBOOT.PBP is of PPSSPP
  std::vector<std::string> out;
  std::vector<std::pair<std::string, int>> next{{card, 0}};
  int folders = 0;
  while (!next.empty() && !stop && folders < kMostFolders) {
    const auto [path, depth] = std::move(next.back());
    next.pop_back();
    ++folders;
    const Listing here = list(path);
    const std::vector<int> named = named_systems(path);
    for (const std::string& file : here.files) {
      if (stop) return {};
      if (system_of(path, file, named) < 0) continue;
      out.push_back(path);
      break;
    }
    if (depth >= kDeepestOnCard) continue;
    for (const std::string& inside : here.folders) {
      const std::string whole = path + "/" + inside;
      if (!kSkip.contains(lower(inside)) && lower(whole) != lower(root)) next.emplace_back(whole, depth + 1);
    }
  }
  if (stop) return {};
  std::sort(out.begin(), out.end());
  log_line("[xmb] roms: looked into %d folders of the card, games in %d", folders, static_cast<int>(out.size()));
  for (std::size_t n = 0; n < out.size() && n < 8; ++n) log_line("[xmb] roms: %s", out[n].c_str());
  return out;
}

void make_rom_folders(const std::string& root) {
  mkdir(root.c_str(), 0777);
  const Listing here = list(root);
  for (const RomSystem& system : kSystems) {
    const std::vector<std::string> names = split(system.folders);  // "genesis" does for "megadrive"
    const bool there = std::any_of(here.folders.begin(), here.folders.end(), [&](const std::string& one) {
      return std::find(names.begin(), names.end(), lower(one)) != names.end();
    });
    if (!there) mkdir((root + "/" + names.front()).c_str(), 0777);
  }
}

void add_saved_covers(RomScan& scan, const std::string& folder) {
  const auto id_of = [](const std::string& text) { return static_cast<std::uint64_t>(std::strtoull(text.c_str(), nullptr, 16)); };
  std::map<std::uint64_t, std::string> saved;
  for (const std::string& file : list(folder).files) {
    const std::string type = type_of(file);
    if (file.size() == 20 && (type == "png" || type == "jpg")) saved.emplace(id_of(file.substr(0, 16)), folder + "/" + file);
  }
  for (Rom& rom : scan.roms) {
    if (!rom.cover.empty()) continue;
    if (const auto at = saved.find(rom.id); at != saved.end()) rom.cover = at->second;
  }
  if (std::FILE* file = std::fopen((folder + "/none.txt").c_str(), "r"); file != nullptr) {
    char line[64];
    while (std::fgets(line, sizeof(line), file) != nullptr) scan.no_cover.insert(id_of(line));
    std::fclose(file);
  }
}

std::string rom_search_name(const std::string& file) {
  std::string name = file;
  // Numbers of the release lists: "0123 - Kay"
  if (name.size() > 7 && std::all_of(name.begin(), name.begin() + 4, [](char c) { return c >= '0' && c <= '9'; }) && name.compare(4, 3, " - ") == 0) {
    name.erase(0, 7);
  }
  return rom_name(name + ".");
}

std::vector<std::string> boxes_for(const std::string& boxes, const std::string& file) {
  const auto plain = [](const std::string& text) {
    std::string out;
    for (const char c : text) {
      const auto u = static_cast<unsigned char>(c);
      if (std::isalnum(u) != 0 || u >= 0x80) out += static_cast<char>(std::tolower(u));
    }
    return out;
  };
  // Regions, as the lists write them and in short.
  const auto regions = [](const std::string& name) {
    static constexpr std::array<std::array<const char*, 4>, 4> kMarks{{{"usa", "(u)", "(ue)", "(ju)"}, {"europe", "(e)", "(ue)", "(eu)"},
                                                                       {"japan", "(j)", "(ju)", "(jp)"}, {"world", "(w)", "(jue)", "(world)"}}};
    unsigned out = 0;
    const std::string text = lower(name);
    for (std::size_t n = 0; n < kMarks.size(); ++n) {
      for (const char* mark : kMarks[n]) {
        if (text.find(mark) != std::string::npos) out |= 1U << n;
      }
    }
    return out;
  };
  const std::string exact = thumbnail_name(file);
  const std::string whole = plain(rom_name(file + "."));
  const std::string wanted = plain(rom_search_name(file));
  const unsigned home = regions(file);
  std::vector<std::pair<int, std::string>> found;
  for (std::size_t at = 0; at < boxes.size();) {
    const std::size_t end = std::min(boxes.find('\n', at), boxes.size());
    const std::string box = boxes.substr(at, end - at);
    at = end + 1;
    if (box.empty()) continue;
    if (lower(box) == exact) {
      found.emplace_back(100, box);
      continue;
    }
    const std::string name = plain(rom_name(box + "."));
    if (name.empty() || (name != wanted && name != whole)) continue;
    const unsigned region = regions(box);
    const std::string text = lower(box);
    int now = (region & home) != 0 ? 8 : (region & 1U) != 0 ? 4 : (region & 8U) != 0 ? 3 : (region & 2U) != 0 ? 2 : 0;
    for (const char* early : {"(beta", "(proto", "(demo", "(sample", "(kiosk"}) now -= text.find(early) != std::string::npos ? 10 : 0;
    found.emplace_back(now, box);
  }
  std::stable_sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
  std::vector<std::string> out;
  for (auto& [points, box] : found) out.push_back(std::move(box));
  return out;
}

std::string with_file(const std::string& app, const std::string& file) { return file.empty() ? app : app + "\n" + file; }

}  // namespace xmb
