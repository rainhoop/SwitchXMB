#include "launcher/roms.hpp"

#include "launcher/library.hpp"
#include "log.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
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
constexpr RomEmulator kPsp[]{{"ppsspp", "PPSSPP", true}};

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
constexpr int kDeepest = 3;              // folders inside the folder of a console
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

struct Listing {
  std::vector<std::string> files;
  std::vector<std::string> folders;
  bool there = false;
};
Listing list(const std::string& path) {
  Listing out;
  DIR* dir = opendir(path.c_str());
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
  int system;
  std::vector<Rom>& out;
  const Pictures& thumbnails;

  void folder(const std::string& path, int depth) {
    const Listing here = list(path);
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
    for (const std::string& file : here.files) {
      const std::string type = type_of(file);
      if (type.empty() || parts.contains(lower(file)) || out.size() >= kMostRoms) continue;
      if (std::string_view(rom_systems()[static_cast<std::size_t>(system)].extensions).find("|" + type + "|") == std::string_view::npos) continue;
      std::string stem = stem_of(file);
      if (lower(stem) == "eboot") stem = path.substr(path.rfind('/') + 1);  // PSP/GAME/<Name>/EBOOT.PBP
      Rom rom;
      rom.system = system;
      rom.path = path + "/" + file;
      rom.id = rom_id(std::string_view(rom.path).substr(root.size()));
      rom.name = stem;
      if (const auto own = pictures.find(lower(stem)); own != pictures.end()) {
        rom.cover = own->second;
      } else if (const auto box = thumbnails.find(thumbnail_name(stem)); box != thumbnails.end()) {
        rom.cover = box->second;
      }
      out.push_back(std::move(rom));
    }
    if (depth >= kDeepest) return;
    for (const std::string& inside : here.folders) {
      const std::string name = lower(inside);
      if (name != "images" && name != "covers" && name != "media") folder(path + "/" + inside, depth + 1);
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

RomScan scan_roms(const std::string& root, const std::string& retroarch) {
  RomScan out;
  constexpr std::string_view kCore = "_libretro_libnx.nro";
  for (const std::string& file : list(retroarch + "/cores").files) {
    if (file.ends_with(kCore)) out.cores.insert(file.substr(0, file.size() - kCore.size()));
  }
  const Listing consoles = list(root);
  for (std::size_t n = 0; n < std::size(kSystems); ++n) {
    const RomSystem& system = kSystems[n];
    std::vector<Rom> found;
    std::optional<Pictures> thumbnails;
    for (const std::string& name : split(system.folders)) {
      const auto there = std::find_if(consoles.folders.begin(), consoles.folders.end(),
                                      [&](const std::string& one) { return lower(one) == name; });
      if (there == consoles.folders.end()) continue;
      if (!thumbnails) {
        thumbnails.emplace();
        for (const std::string& box : split(system.thumbnails)) {
          const std::string folder = retroarch + "/thumbnails/" + box + "/Named_Boxarts";
          add_pictures(*thumbnails, folder, list(folder).files);
        }
      }
      Walk{root, static_cast<int>(n), found, *thumbnails}.folder(root + "/" + *there, 0);
    }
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
  log_line("[xmb] roms: %d games, %d cores of RetroArch%s", static_cast<int>(out.roms.size()), static_cast<int>(out.cores.size()),
           out.roms.size() >= kMostRoms ? ", the rest is left out" : "");
  return out;
}

void make_rom_folders(const std::string& root) {
  if (mkdir(root.c_str(), 0777) != 0) return;  // there already: the user's own order
  for (const RomSystem& system : kSystems) mkdir((root + "/" + split(system.folders).front()).c_str(), 0777);
}

std::string with_file(const std::string& app, const std::string& file) { return file.empty() ? app : app + "\n" + file; }

}  // namespace xmb
