#pragma once

#include <atomic>
#include <cstdint>
#include <set>
#include <span>
#include <string>
#include <vector>

namespace xmb {

// Games of other consoles: in sdmc:/roms, one folder for each console, or where
// the user keeps them. The menu shows them and hands the file to an emulator that is on the card; it brings
// neither games nor emulators.
struct RomEmulator {
  const char* id;     // the RetroArch core, or how the name of an own .nro begins
  const char* label;
  bool core;          // /retroarch/cores/<id>_libretro_libnx.nro
  bool bare = false;  // takes "/roms/a.iso", not "sdmc:/roms/a.iso"
};

struct RomSystem {
  const char* id;     // for the settings and the icon, romfs:/icons/roms/<id>.png
  const char* name;
  const char* folders;     // "a|b", the first one is made for the user
  const char* extensions;  // "|a|b|"
  const char* thumbnails;  // "a|b", names of RetroArch's folders of box art
  std::span<const RomEmulator> emulators;  // the best one first
};

// A module of tico (github.com/ticohq): an emulator in /tico/modules that
// starts by itself with a file and says in module.json which consoles it plays.
struct TicoModule {
  std::string id;
  std::string name;
  std::string path;          // the .nro
  std::vector<int> systems;  // in rom_systems()
};

struct Rom {
  std::uint64_t id = 0;  // stands where games have their title ID
  int system = 0;        // in rom_systems()
  std::string name;
  std::string path;
  std::string cover;     // "" = none on the card
};

struct RomScan {
  std::vector<Rom> roms;        // by console, then by name
  std::set<std::string> cores;  // of RetroArch
  std::vector<TicoModule> tico;
  std::string other;            // types of files in /roms that are no games, ".rar 3  .txt 1"
  int archives = 0;             // of these, what has to be unpacked
  std::set<std::uint64_t> no_cover;  // looked for before, there is none
  bool complete = true;         // false: the whole card is still being searched
};

[[nodiscard]] std::span<const RomSystem> rom_systems();
// "Legend of Kay, The (Europe) [!].zip" -> "The Legend of Kay"
[[nodiscard]] std::string rom_name(const std::string& file);
// `places`: folders outside of `root` that have games.
// `tico`: its folder, with games in roms/<console>.
[[nodiscard]] RomScan scan_roms(const std::string& root, const std::string& retroarch, const std::vector<std::string>& places = {},
                                const std::string& tico = {});
[[nodiscard]] bool tico_plays(int system);  // there is a module for it
// Goes through the whole card, which takes a while; `stop` ends it early.
[[nodiscard]] std::vector<std::string> find_rom_places(const std::string& card, const std::string& root, const std::atomic<bool>& stop);
void make_rom_folders(const std::string& root);  // those that are missing

// Covers downloaded before, <id>.png or .jpg in `folder`, and the games without one (none.txt).
void add_saved_covers(RomScan& scan, const std::string& folder);
// Of `boxes`, names of box art in lines, those of the same game, the same region first.
[[nodiscard]] std::vector<std::string> boxes_for(const std::string& boxes, const std::string& file);
// "0123 - Kay (U)" -> "Kay", for a search.
[[nodiscard]] std::string rom_search_name(const std::string& file);

// What a request and the start file say about homebrew that opens a file: "app.nro\nfile".
[[nodiscard]] std::string with_file(const std::string& app, const std::string& file);

}  // namespace xmb
