#include "image_texture.hpp"

#include "log.hpp"

#include <SDL2/SDL.h>
#include <SDL2/SDL_image.h>

#include <cstddef>
#include <cstring>

namespace {

double elapsed_ms(uint64_t start_ticks) {
  const uint64_t frequency = SDL_GetPerformanceFrequency();
  return static_cast<double>(SDL_GetPerformanceCounter() - start_ticks) *
         1000.0 / static_cast<double>(frequency != 0 ? frequency : 1);
}

}  // namespace

bool load_image_pixels(const char* path, ImagePixels& out) {
  out = {};

  const uint64_t start_ticks = SDL_GetPerformanceCounter();

  SDL_Surface* loaded = IMG_Load(path);
  if (loaded == nullptr) {
    log_line("[OpenXMB] image: IMG_Load(%s) failed: %s", path, IMG_GetError());
    return false;
  }

  // ABGR8888 is byte order R,G,B,A on little-endian, i.e. exactly what
  // GL_RGBA/GL_UNSIGNED_BYTE expects.
  SDL_Surface* rgba =
      SDL_ConvertSurfaceFormat(loaded, SDL_PIXELFORMAT_ABGR8888, 0);
  const int source_width = loaded->w;
  const int source_height = loaded->h;
  SDL_FreeSurface(loaded);
  if (rgba == nullptr) {
    log_line("[OpenXMB] image: SDL_ConvertSurfaceFormat(%s) failed: %s", path,
             SDL_GetError());
    return false;
  }

  const int width = rgba->w;
  const int height = rgba->h;
  const std::size_t bytes = static_cast<std::size_t>(width) *
                            static_cast<std::size_t>(height) * 4u;

  out.rgba.resize(bytes);
  std::memcpy(out.rgba.data(), rgba->pixels, bytes);
  out.width = width;
  out.height = height;

  SDL_FreeSurface(rgba);

  log_line("[OpenXMB] image: %s source=%dx%d pixels=%dx%d RGBA8, %zu bytes, "
           "decode %.2f ms",
           path, source_width, source_height, width, height, bytes,
           elapsed_ms(start_ticks));
  return true;
}
