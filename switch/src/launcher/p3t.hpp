#pragma once

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace xmb {

// PS3 theme files (.p3t). import_p3t() unpacks one into an ordinary theme
// folder (theme.hpp): background, icons, sounds and colours. Returns "" or
// what went wrong. Nothing in the file is executed.
std::string import_p3t(const std::string& file, const std::string& folder);

// The moving background of a dynamic theme: pictures of one size, shown in
// turn. They stay in the PS3's compressed format, which the GPU reads as is.
struct MovingPicture {
  int width = 0;
  int height = 0;
  int format = 0;      // 1, 3, 5 = DXT1, DXT3, DXT5; 0 = RGBA8
  int frames = 0;
  int frame_ms = 0;
  int fade_ms = 0;     // cross-fade at the end of every picture
  [[nodiscard]] std::size_t frame_size() const;
};
constexpr const char* kMovingFile = "/background.anim";
// Opens the file and checks it; nullptr = damaged. The pictures stay on the card
// and are read one at a time: all of them together take more memory than the
// menu has.
std::FILE* open_moving(const std::string& path, MovingPicture& out);
bool read_moving(std::FILE* file, const MovingPicture& picture, int index, std::vector<std::uint8_t>& out);

// .p3t files in the themes folder that have not been unpacked yet, or were
// unpacked by a version that could do less.
bool new_p3t_files();
struct P3tImport {
  int added = 0;
  std::vector<std::string> renewed;  // folders unpacked once more
  std::string problem;  // last file that failed: "name: reason"
};
P3tImport import_new_p3t();

}  // namespace xmb
