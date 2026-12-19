#pragma once

#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>

namespace xmb {

// Reads a PNG or JPEG row by row: the whole picture never lies in memory, so a
// photo of any size needs little more than what becomes of it.
class ImageFile {
 public:
  ImageFile();
  ~ImageFile();
  ImageFile(const ImageFile&) = delete;
  ImageFile& operator=(const ImageFile&) = delete;

  // False for other kinds, interlaced PNGs and CMYK.
  bool open(const char* path);
  [[nodiscard]] int width() const { return width_; }
  [[nodiscard]] int height() const { return height_; }
  // JPEG only, before the first row: decodes 2, 4 or 8 times smaller, which is
  // much quicker. Changes width() and height().
  bool shrink(int factor);
  // The next row as width() RGBA pixels.
  bool next(std::uint8_t* rgba);

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
  int width_ = 0;
  int height_ = 0;
};

// Compressed lightly: quick to write, quicker to read than stored pixels.
bool write_png(const std::string& path, int width, int height, const std::uint8_t* rgba);

}  // namespace xmb
