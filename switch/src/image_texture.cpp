#include "image_texture.hpp"

#include "image_file.hpp"
#include "log.hpp"

#include <SDL2/SDL.h>
#include <SDL2/SDL_image.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string_view>

namespace {

// Where the pixels of one direction come from: `count` of them from `first` on,
// each with its share. Larger pictures are averaged, smaller ones interpolated;
// what sticks out on both sides is cut off.
struct Axis {
  struct Cell {
    int first = 0;
    int count = 0;
  };
  std::vector<Cell> cells;
  std::vector<float> shares;
  int stride = 2;

  Axis(int from, int to, float k) {
    const float size = static_cast<float>(to) / k;
    float offset = (static_cast<float>(from) - size) * 0.5f;
    const bool same = std::abs(k - 1.0f) < 1e-5f;
    if (same) offset = std::floor(offset + 0.001f);
    stride = k < 1.0f ? static_cast<int>(std::ceil(1.0f / k)) + 2 : 2;
    cells.resize(static_cast<std::size_t>(to));
    shares.resize(cells.size() * static_cast<std::size_t>(stride));
    for (int t = 0; t < to; ++t) {
      Cell& cell = cells[static_cast<std::size_t>(t)];
      float* share = shares.data() + static_cast<std::size_t>(t) * static_cast<std::size_t>(stride);
      if (same) {
        cell = {std::clamp(static_cast<int>(offset) + t, 0, from - 1), 1};
        share[0] = 1.0f;
      } else if (k < 1.0f) {
        const float a = std::clamp(offset + static_cast<float>(t) / k, 0.0f, static_cast<float>(from) - 0.5f);
        const float b = std::clamp(offset + static_cast<float>(t + 1) / k, a + 0.25f, static_cast<float>(from));
        cell.first = static_cast<int>(a);
        const int last = std::min(static_cast<int>(std::ceil(b)) - 1, from - 1);
        cell.count = std::clamp(last - cell.first + 1, 1, stride);
        float sum = 0.0f;
        for (int i = 0; i < cell.count; ++i) {
          const float at = static_cast<float>(cell.first + i);
          share[i] = std::max(0.0f, std::min(b, at + 1.0f) - std::max(a, at));
          sum += share[i];
        }
        for (int i = 0; i < cell.count; ++i) share[i] /= sum;
      } else {
        const float at = std::clamp(offset + (static_cast<float>(t) + 0.5f) / k - 0.5f, 0.0f,
                                    static_cast<float>(from - 1));
        cell.first = std::min(static_cast<int>(at), std::max(0, from - 2));
        cell.count = std::min(2, from);
        share[1] = at - static_cast<float>(cell.first);
        share[0] = 1.0f - share[1];
      }
    }
  }
  [[nodiscard]] const float* share(int t) const {
    return shares.data() + static_cast<std::size_t>(t) * static_cast<std::size_t>(stride);
  }
};

// Scales the picture so that it covers the screen and keeps the middle of it.
template <typename Source>
bool cover_screen(Source& from, ScreenSize screen, ImagePixels& out) {
  const auto scale = [&] {
    return std::max(static_cast<float>(screen.width) / static_cast<float>(from.width()),
                    static_cast<float>(screen.height) / static_cast<float>(from.height()));
  };
  for (const int factor : {8, 4, 2}) {
    if (static_cast<float>(factor * 2) * scale() <= 1.0f) {
      from.shrink(factor);
      break;
    }
  }
  const float k = scale();
  const Axis across(from.width(), screen.width, k);
  const Axis down(from.height(), screen.height, k);
  const std::size_t line = static_cast<std::size_t>(screen.width) * 4u;
  out.rgba.resize(line * static_cast<std::size_t>(screen.height));
  std::vector<std::uint8_t> row(static_cast<std::size_t>(from.width()) * 4u);
  std::vector<float> now(line);
  std::vector<float> before(line);  // enlarging: a row of the screen needs two of the file
  std::vector<float> sums(line);    // reducing: a row of the file adds to two of the screen
  std::vector<float> after(line);
  int to = 0;
  const auto put = [&](const std::vector<float>& values) {
    std::uint8_t* at = out.rgba.data() + static_cast<std::size_t>(to) * line;
    for (const float value : values) *at++ = static_cast<std::uint8_t>(std::clamp(value + 0.5f, 0.0f, 255.0f));
  };
  for (int y = 0; y < from.height() && to < screen.height; ++y) {
    if (!from.next(row.data())) return false;
    if (y < down.cells[static_cast<std::size_t>(to)].first) continue;
    std::swap(now, before);
    for (int x = 0; x < screen.width; ++x) {
      const Axis::Cell cell = across.cells[static_cast<std::size_t>(x)];
      const float* share = across.share(x);
      const std::uint8_t* pixel = row.data() + static_cast<std::size_t>(cell.first) * 4u;
      float sum[4]{};
      for (int i = 0; i < cell.count; ++i, pixel += 4) {
        for (int c = 0; c < 4; ++c) sum[c] += static_cast<float>(pixel[c]) * share[i];
      }
      for (int c = 0; c < 4; ++c) now[static_cast<std::size_t>(x) * 4u + static_cast<std::size_t>(c)] = sum[c];
    }
    if (k > 1.0f) {
      for (; to < screen.height; ++to) {
        const Axis::Cell cell = down.cells[static_cast<std::size_t>(to)];
        if (cell.first + cell.count - 1 > y) break;
        const float* share = down.share(to);
        if (cell.count < 2) {
          put(now);
          continue;
        }
        for (std::size_t i = 0; i < line; ++i) sums[i] = before[i] * share[0] + now[i] * share[1];
        put(sums);
      }
      continue;
    }
    const auto add = [&](int target, std::vector<float>& into) {
      if (target >= screen.height) return;
      const Axis::Cell cell = down.cells[static_cast<std::size_t>(target)];
      if (y < cell.first || y >= cell.first + cell.count) return;
      const float share = down.share(target)[y - cell.first];
      for (std::size_t i = 0; i < line; ++i) into[i] += now[i] * share;
    };
    add(to, sums);
    add(to + 1, after);
    for (; to < screen.height; ++to) {
      const Axis::Cell cell = down.cells[static_cast<std::size_t>(to)];
      if (y < cell.first + cell.count - 1) break;
      put(sums);
      std::swap(sums, after);
      std::fill(after.begin(), after.end(), 0.0f);
    }
  }
  if (to < screen.height) return false;
  out.width = screen.width;
  out.height = screen.height;
  return true;
}

// Averages blocks of factor x factor pixels.
template <typename Source>
bool load_smaller(Source& from, int factor, ImagePixels& out) {
  for (const int by : {8, 4, 2}) {  // at least two pixels are still averaged
    if (factor % (by * 2) != 0 || !from.shrink(by)) continue;
    factor /= by;
    break;
  }
  const int width = from.width() / factor;
  const int height = from.height() / factor;
  if (width < 1 || height < 1) return false;
  out.rgba.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u);
  std::vector<std::uint8_t> row(static_cast<std::size_t>(from.width()) * 4u);
  std::vector<std::uint32_t> sums(static_cast<std::size_t>(width) * 4u);
  const auto area = static_cast<std::uint32_t>(factor * factor);
  std::uint8_t* to = out.rgba.data();
  for (int y = 0; y < height; ++y) {
    std::fill(sums.begin(), sums.end(), 0u);
    for (int line = 0; line < factor; ++line) {
      if (!from.next(row.data())) return false;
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

template <typename Source>
bool place(Source& from, int max_size, ScreenSize screen, ImagePixels& out) {
  if (screen.width > 0 && screen.height > 0) return cover_screen(from, screen, out);
  const int factor = max_size > 0 ? std::max(from.width(), from.height()) / max_size : 1;
  if (factor >= 2) return load_smaller(from, factor, out);
  const std::size_t row = static_cast<std::size_t>(from.width()) * 4u;
  out.rgba.resize(row * static_cast<std::size_t>(from.height()));  // may throw
  for (int y = 0; y < from.height(); ++y) {
    if (!from.next(out.rgba.data() + static_cast<std::size_t>(y) * row)) return false;
  }
  out.width = from.width();
  out.height = from.height();
  return true;
}

// What SDL has read, for the kinds ImageFile does not know.
class Surface {
 public:
  explicit Surface(SDL_Surface* loaded) : surface_(loaded) {}
  ~Surface() { SDL_FreeSurface(surface_); }
  Surface(const Surface&) = delete;
  Surface& operator=(const Surface&) = delete;
  [[nodiscard]] int width() const { return surface_->w; }
  [[nodiscard]] int height() const { return surface_->h; }
  bool shrink(int) { return false; }
  bool next(std::uint8_t* rgba) {
    const auto* from = static_cast<const std::uint8_t*>(surface_->pixels) +
                       static_cast<std::ptrdiff_t>(y_++) * surface_->pitch;
    std::copy_n(from, static_cast<std::size_t>(surface_->w) * 4u, rgba);
    return true;
  }

 private:
  SDL_Surface* surface_;
  int y_ = 0;
};

bool about_memory(const char* why) { return std::string_view(why).find("emory") != std::string_view::npos; }

void empty(ImagePixels& out) {  // the memory stays
  out.rgba.clear();
  out.width = out.height = 0;
  out.no_memory = false;
}

}  // namespace

bool load_image_pixels(const char* path, ImagePixels& out, int max_size, ScreenSize screen) {
  empty(out);
  {
    xmb::ImageFile file;
    if (file.open(path) && place(file, max_size, screen, out)) return true;
  }
  empty(out);

  SDL_Surface* loaded = IMG_Load(path);
  if (loaded != nullptr && loaded->format->format != SDL_PIXELFORMAT_ABGR8888) {
    // ABGR8888 is byte order R,G,B,A on little-endian, as GL expects it.
    SDL_Surface* rgba = SDL_ConvertSurfaceFormat(loaded, SDL_PIXELFORMAT_ABGR8888, 0);
    SDL_FreeSurface(loaded);
    loaded = rgba;
  }
  if (loaded == nullptr) {
    out.no_memory = about_memory(SDL_GetError());  // IMG_GetError() is the same
    log_line("[gfx] image: cannot read %s: %s", path, SDL_GetError());
    return false;
  }
  Surface surface(loaded);
  if (place(surface, max_size, screen, out)) return true;
  empty(out);
  return false;
}
