#include "image_texture.hpp"

#include "log.hpp"

#include <SDL2/SDL.h>
#include <SDL2/SDL_image.h>

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <memory>
#include <string_view>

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

// Any size down: every new pixel is the average of the area it covers.
bool load_area(const SDL_Surface& from, int width, int height, ImagePixels& out) {
  out.rgba.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u);
  std::vector<std::uint8_t> row(static_cast<std::size_t>(from.w) * 4u);
  std::vector<float> line(static_cast<std::size_t>(width) * 4u);
  std::vector<float> sums(line.size(), 0.0f);
  const float kx = static_cast<float>(width) / static_cast<float>(from.w);
  const float ky = static_cast<float>(height) / static_cast<float>(from.h);
  int to = 0;
  const auto put = [&] {
    std::uint8_t* at = out.rgba.data() + static_cast<std::size_t>(to) * line.size();
    for (const float sum : sums) *at++ = static_cast<std::uint8_t>(std::clamp(sum + 0.5f, 0.0f, 255.0f));
    std::fill(sums.begin(), sums.end(), 0.0f);
    ++to;
  };
  for (int y = 0; y < from.h; ++y) {
    const auto* pixels = static_cast<const std::uint8_t*>(from.pixels) + static_cast<std::ptrdiff_t>(y) * from.pitch;
    if (SDL_ConvertPixels(from.w, 1, from.format->format, pixels, from.pitch, SDL_PIXELFORMAT_ABGR8888, row.data(),
                          from.w * 4) != 0) {
      return false;
    }
    std::fill(line.begin(), line.end(), 0.0f);
    for (int x = 0; x < from.w; ++x) {
      const float begin = static_cast<float>(x) * kx;
      const int cell = std::min(static_cast<int>(begin), width - 1);
      const float here = std::min(kx, static_cast<float>(cell + 1) - begin);
      for (int c = 0; c < 4; ++c) {
        const float value = row[static_cast<std::size_t>(x) * 4u + static_cast<std::size_t>(c)];
        const std::size_t at = static_cast<std::size_t>(cell) * 4u + static_cast<std::size_t>(c);
        line[at] += value * here;
        if (cell + 1 < width) line[at + 4] += value * (kx - here);
      }
    }
    const float begin = static_cast<float>(y) * ky;
    const float here = std::clamp(static_cast<float>(to + 1) - begin, 0.0f, ky);
    for (std::size_t i = 0; i < line.size(); ++i) sums[i] += line[i] * here;
    if (here < ky && to + 1 < height) {
      put();
      for (std::size_t i = 0; i < line.size(); ++i) sums[i] += line[i] * (ky - here);
    }
  }
  while (to < height) put();
  out.width = width;
  out.height = height;
  return true;
}

bool about_memory(const char* why) { return std::string_view(why).find("emory") != std::string_view::npos; }

}  // namespace

bool load_image_pixels(const char* path, ImagePixels& out, int max_size, ScreenSize screen) {
  out = {};

  SDL_Surface* loaded = IMG_Load(path);
  if (loaded == nullptr) {
    out.no_memory = about_memory(IMG_GetError());
    log_line("[gfx] image: IMG_Load(%s) failed: %s", path, IMG_GetError());
    return false;
  }

  const bool plain = !SDL_ISPIXELFORMAT_INDEXED(loaded->format->format) && SDL_HasColorKey(loaded) == SDL_FALSE;
  if (plain && screen.width > 0 && loaded->w > 0 && loaded->h > 0) {
    const float k = std::max(static_cast<float>(screen.width) / static_cast<float>(loaded->w),
                             static_cast<float>(screen.height) / static_cast<float>(loaded->h));
    if (k < 0.9f) {
      const std::unique_ptr<SDL_Surface, decltype(&SDL_FreeSurface)> keep(loaded, SDL_FreeSurface);
      const int width = std::max(1, static_cast<int>(static_cast<float>(loaded->w) * k + 0.5f));
      const int height = std::max(1, static_cast<int>(static_cast<float>(loaded->h) * k + 0.5f));
      if (load_area(*loaded, width, height, out)) return true;
      log_line("[gfx] image: cannot scale %s: %s", path, SDL_GetError());
      out = {};
      return false;
    }
  }
  const int factor = max_size > 0 ? std::max(loaded->w, loaded->h) / max_size : 1;
  if (factor >= 2 && plain) {
    const std::unique_ptr<SDL_Surface, decltype(&SDL_FreeSurface)> keep(loaded, SDL_FreeSurface);
    if (load_smaller(*loaded, factor, out)) return true;
    log_line("[gfx] image: cannot scale %s: %s", path, SDL_GetError());
    out = {};
    return false;
  }

  if (plain) {  // straight into place, without a second copy
    const std::unique_ptr<SDL_Surface, decltype(&SDL_FreeSurface)> keep(loaded, SDL_FreeSurface);
    out.rgba.resize(static_cast<std::size_t>(loaded->w) * static_cast<std::size_t>(loaded->h) * 4u);  // may throw
    if (SDL_ConvertPixels(loaded->w, loaded->h, loaded->format->format, loaded->pixels, loaded->pitch,
                          SDL_PIXELFORMAT_ABGR8888, out.rgba.data(), loaded->w * 4) != 0) {
      log_line("[gfx] image: cannot convert %s: %s", path, SDL_GetError());
      out = {};
      return false;
    }
    out.width = loaded->w;
    out.height = loaded->h;
    return true;
  }

  // ABGR8888 is byte order R,G,B,A on little-endian, i.e. exactly what
  // GL_RGBA/GL_UNSIGNED_BYTE expects.
  SDL_Surface* rgba = loaded;
  if (loaded->format->format != SDL_PIXELFORMAT_ABGR8888 || loaded->pitch != loaded->w * 4) {
    rgba = SDL_ConvertSurfaceFormat(loaded, SDL_PIXELFORMAT_ABGR8888, 0);
    SDL_FreeSurface(loaded);
  }
  if (rgba == nullptr) {
    out.no_memory = about_memory(SDL_GetError());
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
