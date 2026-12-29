#pragma once

#include <cstdint>
#include <set>
#include <span>
#include <string>
#include <vector>

namespace xmb {

// Games of older consoles, one folder for each console in sdmc:/roms. The menu
// shows them and hands the file to an emulator that is on the card; it brings
// neither games nor emulators.
struct RomEmulator {
  const char* id;     // the RetroArch core, or the name of an own .nro
  const char* label;
  bool core;          // /retroarch/cores/<id>_libretro_libnx.nro
};

struct RomSystem {
  const char* id;     // for the settings and the icon, romfs:/icons/roms/<id>.png
  const char* name;
  const char* folders;     // "a|b", the first one is made for the user
  const char* extensions;  // "|a|b|"
  const char* thumbnails;  // "a|b", names of RetroArch's folders of box art
  std::span<const RomEmulator> emulators;  // the best one first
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
};

[[nodiscard]] std::span<const RomSystem> rom_systems();
// "Legend of Kay, The (Europe) [!].zip" -> "The Legend of Kay"
[[nodiscard]] std::string rom_name(const std::string& file);
[[nodiscard]] RomScan scan_roms(const std::string& root, const std::string& retroarch);
void make_rom_folders(const std::string& root);

// What a request and the start file say about homebrew that opens a file: "app.nro\nfile".
[[nodiscard]] std::string with_file(const std::string& app, const std::string& file);

}  // namespace xmb
