// Draws the icon sets of the bundled themes from the shapes in romfs/icons.
//   icon_styles ROMFS_DIR
// Run by hand after an icon was added; the pictures are kept in the repository.
//   g++ -std=c++20 -O2 icon_styles.cpp $(pkg-config --cflags --libs sdl2 SDL2_image)
#include <SDL.h>
#include <SDL_image.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

namespace {

constexpr int kOut = 144;
constexpr int kFine = 4;  // supersampling
constexpr int kSize = kOut * kFine;

struct Colour {
  float r = 0, g = 0, b = 0, a = 0;
};
Colour mix(Colour x, Colour y, float t) {
  t = std::clamp(t, 0.0f, 1.0f);
  return {x.r + (y.r - x.r) * t, x.g + (y.g - x.g) * t, x.b + (y.b - x.b) * t, x.a + (y.a - x.a) * t};
}
Colour hex(unsigned v, float a = 1.0f) {
  return {static_cast<float>(v >> 16 & 255) / 255.0f, static_cast<float>(v >> 8 & 255) / 255.0f,
          static_cast<float>(v & 255) / 255.0f, a};
}
Colour over(Colour below, Colour top) {
  const float a = top.a + below.a * (1.0f - top.a);
  if (a <= 0.0f) return {};
  const auto c = [&](float t, float b) { return (t * top.a + b * below.a * (1.0f - top.a)) / a; };
  return {c(top.r, below.r), c(top.g, below.g), c(top.b, below.b), a};
}
float step(float a, float b, float x) {
  const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
  return t * t * (3.0f - 2.0f * t);
}

struct Shape {
  std::vector<float> field;  // distance to the outline in output pixels, > 0 inside
  float top = 0, bottom = 1;  // where the shape starts and ends, 0..1
  [[nodiscard]] float at(int x, int y) const {
    x = std::clamp(x, 0, kSize - 1);
    y = std::clamp(y, 0, kSize - 1);
    return field[static_cast<std::size_t>(y * kSize + x)];
  }
};

// Exact distance to the nearest set pixel: columns first, then rows.
std::vector<float> distance(const std::vector<bool>& set) {
  constexpr float kFar = 1e9f;
  std::vector<float> out(set.size());
  for (int x = 0; x < kSize; ++x) {
    float d = kFar;
    for (int pass = 0; pass < 2; ++pass) {
      d = kFar;
      for (int i = 0; i < kSize; ++i) {
        const int y = pass == 0 ? i : kSize - 1 - i;
        const auto n = static_cast<std::size_t>(y * kSize + x);
        d = set[n] ? 0.0f : d + 1.0f;
        out[n] = pass == 0 ? d : std::min(out[n], d);
      }
    }
  }
  std::vector<float> row(kSize);
  for (int y = 0; y < kSize; ++y) {
    for (int x = 0; x < kSize; ++x) row[static_cast<std::size_t>(x)] = out[static_cast<std::size_t>(y * kSize + x)];
    for (int x = 0; x < kSize; ++x) {
      float best = 1e18f;
      for (int k = std::max(0, x - 120); k < std::min(kSize, x + 121); ++k) {
        const float g = row[static_cast<std::size_t>(k)];
        const auto dx = static_cast<float>(x - k);
        if (g < 1e6f) best = std::min(best, g * g + dx * dx);
      }
      out[static_cast<std::size_t>(y * kSize + x)] = std::min(std::sqrt(best), 1e4f) / kFine;
    }
  }
  return out;
}

bool load(const std::string& path, Shape& out) {
  SDL_Surface* raw = IMG_Load(path.c_str());
  if (raw == nullptr) return false;
  SDL_Surface* image = SDL_ConvertSurfaceFormat(raw, SDL_PIXELFORMAT_RGBA32, 0);
  SDL_FreeSurface(raw);
  const auto alpha = [&](int x, int y) {
    if (x < 0 || y < 0 || x >= image->w || y >= image->h) return 0.0f;
    return static_cast<float>(static_cast<const Uint8*>(image->pixels)[y * image->pitch + x * 4 + 3]) / 255.0f;
  };
  const float longest = static_cast<float>(std::max(image->w, image->h));
  std::vector<bool> inside(static_cast<std::size_t>(kSize) * kSize);
  std::vector<bool> outside(inside.size());
  int first = kSize, last = 0;
  for (int y = 0; y < kSize; ++y) {
    for (int x = 0; x < kSize; ++x) {
      const float u = (static_cast<float>(x) + 0.5f) / kSize * longest - (longest - static_cast<float>(image->w)) * 0.5f - 0.5f;
      const float v = (static_cast<float>(y) + 0.5f) / kSize * longest - (longest - static_cast<float>(image->h)) * 0.5f - 0.5f;
      const int x0 = static_cast<int>(std::floor(u)), y0 = static_cast<int>(std::floor(v));
      const float fx = u - static_cast<float>(x0), fy = v - static_cast<float>(y0);
      const float a = (alpha(x0, y0) * (1 - fx) + alpha(x0 + 1, y0) * fx) * (1 - fy) +
                      (alpha(x0, y0 + 1) * (1 - fx) + alpha(x0 + 1, y0 + 1) * fx) * fy;
      const auto n = static_cast<std::size_t>(y * kSize + x);
      inside[n] = a > 0.45f;
      outside[n] = !inside[n];
      if (inside[n]) first = std::min(first, y), last = std::max(last, y);
    }
  }
  SDL_FreeSurface(image);
  const std::vector<float> in = distance(outside);
  const std::vector<float> away = distance(inside);
  out.field.resize(in.size());
  for (std::size_t i = 0; i < in.size(); ++i) out.field[i] = in[i] > 0.0f ? in[i] - 0.125f : 0.125f - away[i];
  out.top = static_cast<float>(first) / kSize;
  out.bottom = static_cast<float>(std::max(last, first + 1)) / kSize;
  return true;
}

struct Point {
  int x, y;    // fine pixels
  float d;     // distance field
  float h;     // 0 at the top of the shape, 1 at its bottom
  float u;     // 0..1 across the canvas
  float nx, ny;  // direction towards the outline
};
using Style = Colour (*)(const Shape&, const Point&);

float cover(float d) { return d > 0.0f ? 1.0f : 0.0f; }
float line(float d, float at, float half) { return std::abs(d - at) < half ? 1.0f : 0.0f; }
Colour shadow(const Shape& s, const Point& p, float strength) {
  const float d = s.at(p.x - 4, p.y - 8);
  return {0, 0, 0, strength * step(-3.5f, 1.0f, d)};
}

Colour chrome(const Shape& s, const Point& p) {
  Colour c = p.h < 0.5f ? mix(hex(0xffffff), hex(0x9aa3b0), p.h * 2.0f)
                        : mix(hex(0x626a78), hex(0xeef2f8), (p.h - 0.5f) * 2.0f);
  c = mix(c, hex(0xffffff), 0.55f * step(2.2f, 0.4f, p.d) * (p.ny < 0 ? 1.0f : 0.2f));
  c.a = cover(p.d);
  return over(shadow(s, p, 0.6f), c);
}
Colour crystal(const Shape& s, const Point& p) {
  // Facets: the bevel is cut into flat pieces that catch light differently.
  const float turn = std::floor(std::atan2(p.ny, p.nx) / 0.7854f + 0.5f) * 0.7854f;
  const float facing = 0.5f - 0.5f * std::sin(turn + 0.6f);
  const float cut = std::fmod(p.u * 5.0f + p.h * 3.0f + 8.0f, 1.0f) < 0.5f ? 0.0f : 0.12f;
  Colour c = mix(hex(0x0b6b50), hex(0x5cf0bd), p.d < 3.4f ? facing : 0.42f + cut);
  c = mix(c, hex(0xe9fff6), line(p.d, 0.6f, 0.6f) * 0.85f);
  c.a = cover(p.d) * 0.96f;
  return over(shadow(s, p, 0.45f), c);
}
Colour water(const Shape& s, const Point& p) {
  const float level = 0.50f + 0.055f * std::sin(p.u * 19.0f) + 0.02f * std::sin(p.u * 37.0f + 1.0f);
  Colour c = p.h > level ? mix(hex(0x6fe0ff), hex(0x1273d6), (p.h - level) / (1.0f - level))
                         : hex(0xd9f5ff, 0.34f);
  if (std::abs(p.h - level) < 0.022f) c = hex(0xf4fdff);
  c = mix(c, hex(0xf2fcff), line(p.d, 0.85f, 0.85f));
  c.a *= cover(p.d);
  return over(shadow(s, p, 0.4f), c);
}
Colour outline(const Shape& s, const Point& p) {
  Colour c = mix(hex(0x6dffc6), hex(0xb78bff), p.h * 0.75f + p.u * 0.35f);
  c.a = cover(p.d) * 0.16f + line(p.d, 1.4f, 1.4f);
  c.a = std::min(c.a, 1.0f);
  return over(shadow(s, p, 0.45f), c);
}
Colour tube(const Shape&, const Point& p) {
  Colour glow = hex(0xff2fb9, 0.55f * std::exp(-std::abs(p.d - 0.4f) * 0.55f));
  glow = over(hex(0x1b0636, 0.55f * step(-3.0f, 0.0f, p.d)), glow);
  Colour c = mix(hex(0xff5fcf), hex(0xfff0fb), step(1.3f, 0.2f, std::abs(p.d - 0.4f)));
  c.a = line(p.d, 0.4f, 1.3f);
  Colour inner = hex(0x52e6ff, 0.9f * line(p.d, 4.6f, 0.55f));
  return over(over(glow, inner), c);
}
Colour pixels(const Shape& s, const Point& p) {
  constexpr int kCell = 6 * kFine;
  const int cx = p.x / kCell, cy = p.y / kCell;
  int hits = 0;
  for (int y = 0; y < kCell; y += 2) {
    for (int x = 0; x < kCell; x += 2) hits += s.at(cx * kCell + x, cy * kCell + y) > 0.0f ? 1 : 0;
  }
  const bool on = hits * 4 * 100 > kCell * kCell * 27;
  const bool gap = p.x % kCell < 3 || p.y % kCell < 3;
  if (!on) return {};
  Colour c = mix(hex(0xf4f7fb), hex(0x8d98aa), p.h);
  return gap ? hex(0x05070a, 0.55f) : c;
}
Colour retro(const Shape& s, const Point& p) {
  Colour c = p.h < 0.5f ? mix(hex(0xfff0a0), hex(0xff9a3c), p.h * 2.0f)
                        : mix(hex(0xff9a3c), hex(0xff3f7f), p.h * 2.0f - 1.0f);
  const float at = std::fmod(p.h * 9.0f, 1.0f);
  const float slit = p.h > 0.42f ? (p.h - 0.42f) * 0.62f : 0.0f;
  c.a = cover(p.d) * (at < slit && p.d > 1.4f ? 0.10f : 1.0f);
  return over(shadow(s, p, 0.5f), c);
}
Colour sticker(const Shape& s, const Point& p) {
  Colour c = mix(hex(0xff9fc2), hex(0xe2447e), p.h);
  c = mix(c, hex(0xffffff), 0.45f * step(0.6f, 0.0f, p.h) * step(1.2f, 3.0f, p.d));
  if (p.d < 0.0f) c = hex(0xfffafc);
  c.a = cover(p.d + 3.4f);
  const float d = s.at(p.x - 3, p.y - 9);
  return over(hex(0x5a1030, 0.40f * step(-7.0f, -2.5f, d)), c);
}

void draw(const Shape& shape, Style style, const std::string& path) {
  SDL_Surface* out = SDL_CreateRGBSurfaceWithFormat(0, kOut, kOut, 32, SDL_PIXELFORMAT_RGBA32);
  for (int oy = 0; oy < kOut; ++oy) {
    for (int ox = 0; ox < kOut; ++ox) {
      Colour sum;
      for (int i = 0; i < kFine * kFine; ++i) {
        Point p{};
        p.x = ox * kFine + i % kFine;
        p.y = oy * kFine + i / kFine;
        p.d = shape.at(p.x, p.y);
        p.u = static_cast<float>(p.x) / kSize;
        p.h = std::clamp((static_cast<float>(p.y) / kSize - shape.top) / (shape.bottom - shape.top), 0.0f, 1.0f);
        const float gx = shape.at(p.x - 5, p.y) - shape.at(p.x + 5, p.y);
        const float gy = shape.at(p.x, p.y - 5) - shape.at(p.x, p.y + 5);
        const float length = std::max(std::sqrt(gx * gx + gy * gy), 1e-4f);
        p.nx = gx / length;
        p.ny = gy / length;
        const Colour c = style(shape, p);
        sum.r += c.r * c.a, sum.g += c.g * c.a, sum.b += c.b * c.a, sum.a += c.a;
      }
      auto* px = static_cast<Uint8*>(out->pixels) + oy * out->pitch + ox * 4;
      const float a = std::max(sum.a, 1e-5f);
      const auto byte = [](float v) { return static_cast<Uint8>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
      const float total = sum.a / (kFine * kFine);
      const bool seen = total > 0.002f;
      px[0] = seen ? byte(sum.r / a) : 0, px[1] = seen ? byte(sum.g / a) : 0;
      px[2] = seen ? byte(sum.b / a) : 0, px[3] = seen ? byte(total) : 0;
    }
  }
  IMG_SavePNG(out, path.c_str());
  SDL_FreeSurface(out);
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) return 2;
  namespace fs = std::filesystem;
  const fs::path root = argv[1];
  static constexpr std::array<std::pair<const char*, Style>, 8> kSets{{
      {"night", chrome}, {"emerald", crystal}, {"ocean", water}, {"aurora", outline},
      {"neon", tube}, {"graphite", pixels}, {"sunset", retro}, {"sakura", sticker}}};
  for (const auto& entry : fs::recursive_directory_iterator(root / "icons")) {
    if (entry.path().extension() != ".png") continue;
    Shape shape;
    if (!load(entry.path().string(), shape)) return 1;
    for (const auto& [name, style] : kSets) {
      const fs::path to = root / "themes" / name / "icons" / fs::relative(entry.path(), root / "icons");
      fs::create_directories(to.parent_path());
      draw(shape, style, to.string());
    }
  }
  return 0;
}
