#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace xmb {

// A folder of Wallpaper Engine copied to the card, as Steam keeps it.
struct EngineWallpaper {
  enum class Kind { film, scene, missing, other };  // missing: its file is not there; other: web pages and programs
  Kind kind = Kind::other;
  std::string folder;
  std::string title;
  std::string file;     // the film, or scene.pkg
  std::string preview;  // "" = none
};

// The folders with a project.json in `dir`, by title.
std::vector<EngineWallpaper> list_engine_wallpapers(const std::string& dir);

// Puts the layers of a scene together into one still picture: without effects,
// particles, scripts and widgets. `scratch` is a file for the work in between.
// Returns what went wrong, "" = `out` is written.
std::string compose_engine_scene(const std::string& package, const std::string& out, int width, int height,
                                 const std::string& scratch);

// Parts of the format, for the tests.
bool unpack_lz4(const std::uint8_t* data, std::size_t size, std::vector<std::uint8_t>& out);  // out has its final size
bool unpack_dxt(const std::uint8_t* data, std::size_t size, int width, int height, int kind,  // 1, 3 or 5
                std::vector<std::uint8_t>& rgba);

}  // namespace xmb
