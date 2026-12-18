#include "image_texture.hpp"

#include "log.hpp"

#include <SDL2/SDL.h>
#include <SDL2/SDL_image.h>

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <memory>

namespace {

// Averages blocks of factor x factor pixels.
bool load_smaller(const SDL_Surface& from, int factor, ImagePixels& out) {
  const int width = from.w / factor;
  const int height = from.h / factor;
  if (width < 1 || height < 1) return false;
  out.rgba.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u);
  std::vector<std::uint8_t> row(static_cast<std::size_t>(from.w) * 4u);
  std::vector<std::uint32_t> sums(static_cast<std::size_t>(width) * 4u);
  const std::uint32_t area = static_cast<std::uint32_t>(factor * factor);
  std::uint8_t* to = out.rgba.data();
  for (int y = 0; y < height; ++y) {
    std::fill(sums.begin(), sums.end(), 0u);
    for (int line = 0; line < factor; ++line) {
      const auto* pixels = static_cast<const std::uint8_t*>(from.pixels) +
                           static_cast<std::ptrdiff_t>(y * factor + line) * from.pitch;
      if (SDL_ConvertPixels(from.w, 1, from.format->format, pixels, from.pitch, SDL_PIXELFORMAT_ABGR8888, row.data(),
                            from.w * 4) != 0) {
        return false;
      }
      const std::uint8_t* source = row.data();
      for (int x = 0; x < width; ++x) {
        std::uint32_t* sum = sums.data() + static_cast<std::size_t>(x) * 4u;
        for (int n = 0; n < factor; ++n, source += 4) {
          for (int c = 0; c < 4; ++c) sum[c] += source[c];
        }
      }
    }
    for (const std::uint32_t sum : sums) *to++ = static_cast<std::uint8_t>(sum / area);
  }
  out.width = width;
  out.height = height;
  return true;
}

}  // namespace

bool load_image_pixels(const char* path, ImagePixels& out, int max_size) {
  out = {};

  SDL_Surface* loaded = IMG_Load(path);
  if (loaded == nullptr) {
    log_line("[gfx] image: IMG_Load(%s) failed: %s", path, IMG_GetError());
    return false;
  }

  const int factor = max_size > 0 ? std::max(loaded->w, loaded->h) / max_size : 1;
  if (factor >= 2 && !SDL_ISPIXELFORMAT_INDEXED(loaded->format->format) && SDL_HasColorKey(loaded) == SDL_FALSE) {
    const std::unique_ptr<SDL_Surface, decltype(&SDL_FreeSurface)> keep(loaded, SDL_FreeSurface);
    if (load_smaller(*loaded, factor, out)) return true;
    log_line("[gfx] image: cannot scale %s: %s", path, SDL_GetError());
    out = {};
    return false;
  }

  // ABGR8888 is byte order R,G,B,A on little-endian, i.e. exactly what
  // GL_RGBA/GL_UNSIGNED_BYTE expects.
  SDL_Surface* rgba = loaded;
  if (loaded->format->format != SDL_PIXELFORMAT_ABGR8888 || loaded->pitch != loaded->w * 4) {
    rgba = SDL_ConvertSurfaceFormat(loaded, SDL_PIXELFORMAT_ABGR8888, 0);
    SDL_FreeSurface(loaded);
  }
  if (rgba == nullptr) {
    log_line("[gfx] image: SDL_ConvertSurfaceFormat(%s) failed: %s", path,
             SDL_GetError());
    return false;
  }

  const int width = rgba->w;
  const int height = rgba->h;
  const std::size_t bytes = static_cast<std::size_t>(width) *
                            static_cast<std::size_t>(height) * 4u;

  const std::unique_ptr<SDL_Surface, decltype(&SDL_FreeSurface)> keep(rgba, SDL_FreeSurface);
  out.rgba.resize(bytes);  // may throw
  std::memcpy(out.rgba.data(), rgba->pixels, bytes);
  out.width = width;
  out.height = height;

  return true;
}
