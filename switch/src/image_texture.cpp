#include "image_texture.hpp"

#include "log.hpp"

#include <SDL2/SDL.h>
#include <SDL2/SDL_image.h>

#include <cstddef>
#include <cstring>
#include <memory>

bool load_image_pixels(const char* path, ImagePixels& out) {
  out = {};

  SDL_Surface* loaded = IMG_Load(path);
  if (loaded == nullptr) {
    log_line("[gfx] image: IMG_Load(%s) failed: %s", path, IMG_GetError());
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
