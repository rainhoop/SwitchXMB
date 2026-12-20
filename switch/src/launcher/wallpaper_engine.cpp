#include "launcher/wallpaper_engine.hpp"

#include "image_file.hpp"
#include "image_texture.hpp"
#include "log.hpp"

#include <dirent.h>
#include <jansson.h>
#include <sys/stat.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <new>
#include <string_view>
#include <utility>

namespace xmb {
namespace {
using Json = std::unique_ptr<json_t, decltype(&json_decref)>;
using File = std::unique_ptr<std::FILE, int (*)(std::FILE*)>;

constexpr std::size_t kMaxText = 8u << 20;      // a scene.json with many scripts has a few MB
constexpr std::size_t kMaxPicture = 48u << 20;  // one packed or unpacked picture

Json parse(std::string_view text) {
  if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);
  return {json_loadb(text.data(), text.size(), JSON_ALLOW_NUL, nullptr), json_decref};
}

std::string text_of(const json_t* object, const char* key) {
  const char* text = json_string_value(json_object_get(object, key));
  return text != nullptr ? text : "";
}

std::string lower(std::string text) {
  for (char& c : text) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
  }
  return text;
}

bool is_file(const std::string& path) {
  struct stat info{};
  return stat(path.c_str(), &info) == 0 && S_ISREG(info.st_mode);
}

std::string read_text(const std::string& path) {
  const File file(std::fopen(path.c_str(), "rb"), std::fclose);
  std::string out;
  if (!file) return out;
  std::array<char, 4096> part;
  while (const std::size_t got = std::fread(part.data(), 1, part.size(), file.get())) {
    out.append(part.data(), got);
    if (out.size() > kMaxText) return {};
  }
  return out;
}

// ------------------------------------------------------------- the package
struct Entry {
  std::uint32_t at = 0;
  std::uint32_t size = 0;
};

class Package {
 public:
  bool open(const std::string& path) {
    file_.reset(std::fopen(path.c_str(), "rb"));
    if (!file_) return false;
    std::string name;
    std::uint32_t count = 0;
    if (!text(name) || !name.starts_with("PKGV") || !number(count) || count > 20'000) return false;
    for (std::uint32_t i = 0; i < count; ++i) {
      Entry entry;
      if (!text(name) || !number(entry.at) || !number(entry.size)) return false;
      entries_[name] = entry;
    }
    start_ = std::ftell(file_.get());
    return start_ > 0;
  }
  bool read(const std::string& name, std::string& out) {
    const auto found = entries_.find(name);
    if (found == entries_.end() || found->second.size > kMaxText) return false;
    out.resize(found->second.size);
    return go(found->second.at) && std::fread(out.data(), 1, out.size(), file_.get()) == out.size();
  }
  Json json(const std::string& name) {
    std::string text;
    return read(name, text) ? parse(text) : Json(nullptr, json_decref);
  }
  // The file itself, at the first byte of an entry.
  std::FILE* at(const std::string& name) {
    const auto found = entries_.find(name);
    return found != entries_.end() && go(found->second.at) ? file_.get() : nullptr;
  }

 private:
  bool go(std::uint32_t at) { return std::fseek(file_.get(), start_ + static_cast<long>(at), SEEK_SET) == 0; }
  bool number(std::uint32_t& out) { return std::fread(&out, 4, 1, file_.get()) == 1; }
  bool text(std::string& out) {
    std::uint32_t size = 0;
    if (!number(size) || size > 4096) return false;
    out.resize(size);
    return std::fread(out.data(), 1, size, file_.get()) == size;
  }

  File file_{nullptr, std::fclose};
  std::map<std::string, Entry> entries_;
  long start_ = 0;
};

// ------------------------------------------------------------- pictures
struct Mip {
  int width = 0;
  int height = 0;
  bool packed = false;
  std::uint32_t full = 0;  // bytes once unpacked
  std::uint32_t size = 0;
  long at = 0;
};

bool number(std::FILE* file, std::int32_t& out) { return std::fread(&out, 4, 1, file) == 1; }
bool magic(std::FILE* file, std::string_view start, int& version) {
  std::array<char, 9> name{};
  if (std::fread(name.data(), 1, name.size(), file) != name.size()) return false;
  if (std::string_view(name.data(), 4) != start) return false;
  version = std::atoi(name.data() + 4);
  return true;
}

// Reads a .tex, the smallest of its copies that still has `wanted` pixels across.
bool load_tex(std::FILE* file, int wanted, const std::string& scratch, ImagePixels& out) {
  int version = 0;
  std::array<std::int32_t, 7> head{};
  if (!magic(file, "TEXV", version) || !magic(file, "TEXI", version)) return false;
  for (std::int32_t& value : head) {
    if (!number(file, value)) return false;
  }
  const int kind = head[0];
  std::int32_t images = 0, coded = -1, film = 0, count = 0;
  if (!magic(file, "TEXB", version) || version < 1 || version > 4 || !number(file, images) || images < 1) return false;
  if (version >= 3 && !number(file, coded)) return false;
  if (version >= 4 && !number(file, film)) return false;
  if (film != 0 || !number(file, count) || count < 1 || count > 16) return false;
  Mip best;
  for (int i = 0; i < count; ++i) {
    Mip mip;
    std::int32_t packed = 0, full = 0, size = 0;
    if (!number(file, mip.width) || !number(file, mip.height)) return false;
    if (version >= 2 && (!number(file, packed) || !number(file, full))) return false;
    if (!number(file, size) || size < 0 || mip.width < 1 || mip.height < 1 || mip.width > 16384 || mip.height > 16384) return false;
    mip.packed = packed != 0;
    mip.full = static_cast<std::uint32_t>(full);
    mip.size = static_cast<std::uint32_t>(size);
    mip.at = std::ftell(file);
    if (best.width == 0 || mip.width >= wanted) best = mip;
    if (std::fseek(file, size, SEEK_CUR) != 0) return false;
  }
  if (best.size > kMaxPicture || best.full > kMaxPicture) return false;
  std::vector<std::uint8_t> data(best.size);
  if (std::fseek(file, best.at, SEEK_SET) != 0 || std::fread(data.data(), 1, data.size(), file) != data.size()) return false;
  if (best.packed) {
    std::vector<std::uint8_t> full(best.full);
    if (!unpack_lz4(data.data(), data.size(), full)) return false;
    data.swap(full);
  }
  if (coded >= 0) {  // a PNG or JPEG: read row by row from a file of its own
    {
      const File copy(std::fopen(scratch.c_str(), "wb"), std::fclose);
      if (!copy || std::fwrite(data.data(), 1, data.size(), copy.get()) != data.size()) return false;
    }
    std::vector<std::uint8_t>().swap(data);
    const bool good = load_image_pixels(scratch.c_str(), out, std::max(wanted, 64));
    std::remove(scratch.c_str());
    return good;
  }
  const std::size_t pixels = static_cast<std::size_t>(best.width) * static_cast<std::size_t>(best.height);
  if (pixels * 4 > kMaxPicture) return false;
  if (kind == 4 || kind == 6 || kind == 7) {
    if (!unpack_dxt(data.data(), data.size(), best.width, best.height, kind == 4 ? 5 : kind == 6 ? 3 : 1, out.rgba)) return false;
  } else if (kind == 0) {
    if (data.size() < pixels * 4) return false;
    data.resize(pixels * 4);
    out.rgba.swap(data);
  } else {
    return false;  // masks and the like
  }
  out.width = best.width;
  out.height = best.height;
  // The picture may lie in a larger sheet: only its part counts.
  if (head[4] > 0 && head[5] > 0 && head[2] > 0 && head[3] > 0 && (head[4] < head[2] || head[5] < head[3])) {
    const int w = std::clamp(static_cast<int>(std::lround(1.0 * best.width * head[4] / head[2])), 1, best.width);
    const int h = std::clamp(static_cast<int>(std::lround(1.0 * best.height * head[5] / head[3])), 1, best.height);
    for (int y = 0; y < h; ++y) {
      std::memmove(out.rgba.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(w) * 4,
                   out.rgba.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(best.width) * 4,
                   static_cast<std::size_t>(w) * 4);
    }
    out.width = w;
    out.height = h;
    out.rgba.resize(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
  }
  return true;
}

// ---------------------------------------------------------------- layers
// A value stands alone or in {"value": …} beside a script, an animation or the
// name of a user setting.
const json_t* plain(const json_t* object, const char* key) {
  const json_t* value = json_object_get(object, key);
  return json_is_object(value) ? json_object_get(value, "value") : value;
}
bool scripted(const json_t* object, const char* key) { return json_object_get(json_object_get(object, key), "script") != nullptr; }

std::array<double, 3> three(const json_t* object, const char* key, double otherwise) {
  std::array<double, 3> out{otherwise, otherwise, otherwise};
  const json_t* value = plain(object, key);
  if (const char* text = json_string_value(value)) {
    char* at = const_cast<char*>(text);
    for (double& one : out) {
      char* end = nullptr;
      const double read = std::strtod(at, &end);
      if (end == at) break;
      if (std::isfinite(read)) one = read;
      at = end;
    }
  }
  return out;
}
double one(const json_t* object, const char* key, double otherwise) {
  const json_t* value = plain(object, key);
  return json_is_number(value) ? json_number_value(value) : otherwise;
}

struct Place {  // x' = a x + c y + e, y' = b x + d y + f
  double a = 1, b = 0, c = 0, d = 1, e = 0, f = 0;
  [[nodiscard]] Place then(const Place& inner) const {
    return {a * inner.a + c * inner.b, b * inner.a + d * inner.b, a * inner.c + c * inner.d,
            b * inner.c + d * inner.d, a * inner.e + c * inner.f + e, b * inner.e + d * inner.f + f};
  }
};

Place place_of(const json_t* object) {
  const auto at = three(object, "origin", 0.0);
  const auto size = three(object, "scale", 1.0);
  const double turn = three(object, "angles", 0.0)[2];
  return {std::cos(turn) * size[0], std::sin(turn) * size[0], -std::sin(turn) * size[1], std::cos(turn) * size[1], at[0], at[1]};
}

struct Canvas {
  int width, height;
  std::vector<std::uint8_t> rgba;

  // `to` takes the layer, 0..1 to both sides with y down, to pixels.
  void draw(const ImagePixels& from, const Place& to, double alpha, const std::array<double, 3>& tint) {
    const double det = to.a * to.d - to.b * to.c;
    if (std::abs(det) < 1e-9 || from.width < 1 || from.height < 1) return;
    double x0 = 1e9, x1 = -1e9, y0 = 1e9, y1 = -1e9;
    for (const auto& [u, v] : {std::pair{0.0, 0.0}, {1.0, 0.0}, {0.0, 1.0}, {1.0, 1.0}}) {
      x0 = std::min(x0, to.a * u + to.c * v + to.e);
      x1 = std::max(x1, to.a * u + to.c * v + to.e);
      y0 = std::min(y0, to.b * u + to.d * v + to.f);
      y1 = std::max(y1, to.b * u + to.d * v + to.f);
    }
    const int left = static_cast<int>(std::clamp(std::floor(x0), 0.0, 1.0 * width));
    const int right = static_cast<int>(std::clamp(std::ceil(x1), 0.0, 1.0 * width));
    const int top = static_cast<int>(std::clamp(std::floor(y0), 0.0, 1.0 * height));
    const int bottom = static_cast<int>(std::clamp(std::ceil(y1), 0.0, 1.0 * height));
    const auto pixel = [&](int x, int y) {
      x = std::clamp(x, 0, from.width - 1);
      y = std::clamp(y, 0, from.height - 1);
      return from.rgba.data() + (static_cast<std::size_t>(y) * static_cast<std::size_t>(from.width) + static_cast<std::size_t>(x)) * 4;
    };
    const std::array<float, 3> k{static_cast<float>(tint[0]), static_cast<float>(tint[1]), static_cast<float>(tint[2])};
    for (int y = top; y < bottom; ++y) {
      std::uint8_t* out = rgba.data() + (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(left)) * 4;
      for (int x = left; x < right; ++x, out += 4) {
        const double dx = x + 0.5 - to.e, dy = y + 0.5 - to.f;
        const double u = (to.d * dx - to.c * dy) / det, v = (to.a * dy - to.b * dx) / det;
        if (u < 0.0 || u >= 1.0 || v < 0.0 || v >= 1.0) continue;
        const float fx = static_cast<float>(u * from.width - 0.5), fy = static_cast<float>(v * from.height - 0.5);
        const int ix = static_cast<int>(std::floor(fx)), iy = static_cast<int>(std::floor(fy));
        const float px = fx - static_cast<float>(ix), py = fy - static_cast<float>(iy);
        const std::array<const std::uint8_t*, 4> near{pixel(ix, iy), pixel(ix + 1, iy), pixel(ix, iy + 1), pixel(ix + 1, iy + 1)};
        const std::array<float, 4> part{(1 - px) * (1 - py), px * (1 - py), (1 - px) * py, px * py};
        std::array<float, 4> sum{};
        for (std::size_t i = 0; i < 4; ++i) {  // weighted by alpha: no dark edges
          const float a = part[i] * static_cast<float>(near[i][3]);
          for (std::size_t c = 0; c < 3; ++c) sum[c] += a * static_cast<float>(near[i][c]);
          sum[3] += a;
        }
        if (sum[3] < 0.5f) continue;
        const float a = std::min(1.0f, sum[3] / 255.0f * static_cast<float>(alpha));
        for (std::size_t c = 0; c < 3; ++c) {
          const float color = std::min(255.0f, sum[c] / sum[3] * k[c]);
          out[c] = static_cast<std::uint8_t>(std::lround(static_cast<float>(out[c]) * (1 - a) + color * a));
        }
      }
    }
  }
};

}  // namespace

// Block format of LZ4, written from its public description.
bool unpack_lz4(const std::uint8_t* data, std::size_t size, std::vector<std::uint8_t>& out) {
  std::size_t in = 0, at = 0;
  const auto length = [&](std::size_t start) {
    std::size_t total = start;
    if (start != 15) return total;
    std::uint8_t more = 255;
    while (more == 255 && in < size) total += more = data[in++];
    return total;
  };
  while (in < size) {
    const std::uint8_t token = data[in++];
    const std::size_t plain = length(token >> 4);
    if (plain > size - in || plain > out.size() - at) return false;
    std::copy_n(data + in, plain, out.begin() + static_cast<std::ptrdiff_t>(at));
    in += plain;
    at += plain;
    if (in == size) break;  // the last sequence has no copy
    if (size - in < 2) return false;
    const std::size_t back = data[in] | static_cast<std::size_t>(data[in + 1]) << 8;
    in += 2;
    const std::size_t copy = length(token & 15) + 4;
    if (back == 0 || back > at || copy > out.size() - at) return false;
    for (std::size_t i = 0; i < copy; ++i, ++at) out[at] = out[at - back];
  }
  return at == out.size();
}

bool unpack_dxt(const std::uint8_t* data, std::size_t size, int width, int height, int kind, std::vector<std::uint8_t>& rgba) {
  const std::size_t across = static_cast<std::size_t>(width + 3) / 4, down = static_cast<std::size_t>(height + 3) / 4;
  const std::size_t block = kind == 1 ? 8 : 16;
  if (width < 1 || height < 1 || size < across * down * block) return false;
  rgba.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4);
  for (std::size_t by = 0; by < down; ++by) {
    for (std::size_t bx = 0; bx < across; ++bx, data += block) {
      const std::uint8_t* c = data + block - 8;
      const unsigned c0 = c[0] | c[1] << 8u, c1 = c[2] | c[3] << 8u;
      std::array<std::array<unsigned, 4>, 4> color{};
      const auto spread = [](unsigned v) {
        const unsigned r = v >> 11u, g = v >> 5u & 63u, b = v & 31u;
        return std::array<unsigned, 4>{r << 3u | r >> 2u, g << 2u | g >> 4u, b << 3u | b >> 2u, 255};
      };
      color[0] = spread(c0);
      color[1] = spread(c1);
      const bool four = kind != 1 || c0 > c1;
      for (std::size_t i = 0; i < 3; ++i) {
        color[2][i] = four ? (2 * color[0][i] + color[1][i]) / 3 : (color[0][i] + color[1][i]) / 2;
        color[3][i] = four ? (color[0][i] + 2 * color[1][i]) / 3 : 0;
      }
      color[2][3] = 255;
      color[3][3] = four ? 255 : 0;
      std::array<unsigned, 8> level{data[0], data[1]};
      std::uint64_t alphas = 0;
      if (kind == 5) {
        for (unsigned i = 0; i < 6; ++i) alphas |= static_cast<std::uint64_t>(data[2 + i]) << (8 * i);
        for (unsigned i = 1; i < 7; ++i) {
          if (level[0] > level[1]) {
            level[i + 1] = ((7 - i) * level[0] + i * level[1]) / 7;
          } else {
            level[i + 1] = i < 5 ? ((5 - i) * level[0] + i * level[1]) / 5 : i == 5 ? 0 : 255;
          }
        }
      } else if (kind == 3) {
        for (unsigned i = 0; i < 8; ++i) alphas |= static_cast<std::uint64_t>(data[i]) << (8 * i);
      }
      for (std::size_t i = 0; i < 16; ++i) {
        const std::size_t x = bx * 4 + i % 4, y = by * 4 + i / 4;
        if (x >= static_cast<std::size_t>(width) || y >= static_cast<std::size_t>(height)) continue;
        const auto& from = color[c[4 + i / 4] >> (i % 4 * 2) & 3u];
        std::uint8_t* to = rgba.data() + (y * static_cast<std::size_t>(width) + x) * 4;
        for (std::size_t n = 0; n < 4; ++n) to[n] = static_cast<std::uint8_t>(from[n]);
        if (kind == 5) to[3] = static_cast<std::uint8_t>(level[alphas >> (i * 3) & 7u]);
        if (kind == 3) to[3] = static_cast<std::uint8_t>((alphas >> (i * 4) & 15u) * 17u);
      }
    }
  }
  return true;
}

std::vector<EngineWallpaper> list_engine_wallpapers(const std::string& dir) {
  std::vector<EngineWallpaper> out;
  DIR* open = opendir(dir.c_str());
  if (open == nullptr) return out;
  std::vector<std::string> names;
  while (const dirent* entry = readdir(open)) {
    if (entry->d_name[0] != '.') names.emplace_back(entry->d_name);
  }
  closedir(open);
  for (const std::string& name : names) {
    const std::string folder = dir + "/" + name;
    const Json project = parse(read_text(folder + "/project.json"));
    if (!json_is_object(project.get())) continue;
    EngineWallpaper one;
    one.folder = folder;
    one.title = text_of(project.get(), "title");
    if (one.title.empty()) one.title = name;
    const std::string type = lower(text_of(project.get(), "type"));
    const std::string file = text_of(project.get(), "file");
    // Names from a file of somebody else never leave the folder.
    const auto inside = [&](const std::string& path) {
      return !path.empty() && path.find("..") == std::string::npos && path.find(':') == std::string::npos && is_file(folder + "/" + path);
    };
    if (type == "video" || type == "scene") one.kind = EngineWallpaper::Kind::missing;
    if (type == "video" && inside(file)) {
      one.kind = EngineWallpaper::Kind::film;
      one.file = folder + "/" + file;
    } else if (type == "scene" && is_file(folder + "/scene.pkg")) {
      one.kind = EngineWallpaper::Kind::scene;
      one.file = folder + "/scene.pkg";
    }
    const std::string preview = text_of(project.get(), "preview");
    if (inside(preview)) one.preview = folder + "/" + preview;
    out.push_back(std::move(one));
  }
  std::ranges::sort(out, {}, [](const EngineWallpaper& one) { return std::pair(lower(one.title), one.folder); });
  return out;
}

std::string compose_engine_scene(const std::string& path, const std::string& out, int width, int height,
                                 const std::string& scratch) try {
  Package package;
  if (!package.open(path)) return "not a scene.pkg";
  const Json scene = package.json("scene.json");
  const json_t* objects = json_object_get(scene.get(), "objects");
  if (!json_is_array(objects)) return "no scene.json";
  const json_t* general = json_object_get(scene.get(), "general");
  const json_t* size = json_object_get(general, "orthogonalprojection");
  double across = json_number_value(json_object_get(size, "width"));
  double down = json_number_value(json_object_get(size, "height"));
  std::map<json_int_t, const json_t*> by_id;
  std::size_t index = 0;
  const json_t* object = nullptr;
  json_array_foreach(objects, index, object) {
    by_id[json_integer_value(json_object_get(object, "id"))] = object;
    if (across < 1.0 || down < 1.0) {  // "auto": as large as the first picture
      const auto own = three(object, "size", 0.0);
      across = own[0];
      down = own[1];
    }
  }
  if (!(across >= 1.0 && down >= 1.0)) return "a scene in 3D";
  Canvas canvas{width, height, {}};
  canvas.rgba.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4, 255);
  const auto clear = three(general, "clearcolor", 0.0);
  for (std::size_t i = 0; i < canvas.rgba.size(); ++i) {
    if (i % 4 != 3) canvas.rgba[i] = static_cast<std::uint8_t>(std::lround(std::clamp(clear[i % 4], 0.0, 1.0) * 255.0));
  }
  const double k = std::max(width / across, height / down);
  // Up in the scene is down on the screen; what is too wide or high is cut.
  const Place screen{k, 0, 0, -k, (width - across * k) * 0.5, (height + down * k) * 0.5};

  int drawn = 0;
  json_array_foreach(objects, index, object) {
    const std::string image = text_of(object, "image");
    if (image.empty()) continue;
    // Widgets move and colour themselves with scripts; without those they are in the way.
    bool skip = one(object, "colorBlendMode", 0.0) != 0.0;
    Place place = place_of(object);
    const json_t* above = object;
    for (int depth = 0; above != nullptr && depth < 16; ++depth) {
      for (const char* key : {"origin", "scale", "angles", "color", "visible", "alpha"}) skip = skip || scripted(above, key);
      const json_t* visible = plain(above, "visible");
      skip = skip || json_is_false(visible);
      const json_t* parent = json_object_get(above, "parent");
      const auto found = json_is_integer(parent) ? by_id.find(json_integer_value(parent)) : by_id.end();
      above = found != by_id.end() ? found->second : nullptr;
      if (above != nullptr) place = place_of(above).then(place);
    }
    const double alpha = std::clamp(one(object, "alpha", 1.0), 0.0, 1.0);
    if (skip || alpha < 0.004) continue;
    auto own = three(object, "size", 0.0);
    auto tint = three(object, "color", 1.0);
    const double light = one(object, "brightness", 1.0);
    for (double& c : tint) c = std::clamp(c * light, 0.0, 8.0);

    ImagePixels picture;
    if (image == "models/util/solidlayer.json") {
      picture.width = picture.height = 1;
      picture.rgba.assign(4, 255);
    } else {
      const Json model = package.json(image);
      const Json material = package.json(text_of(model.get(), "material"));
      const json_t* pass = json_array_get(json_object_get(material.get(), "passes"), 0);
      const char* name = json_string_value(json_array_get(json_object_get(pass, "textures"), 0));
      if (name == nullptr || json_object_get(json_object_get(pass, "combos"), "spritesheet") != nullptr ||
          text_of(pass, "blending") == "additive") {
        continue;
      }
      const Place whole = screen.then(place);
      const int wanted = static_cast<int>(std::clamp(std::hypot(whole.a, whole.b) * std::max(own[0], own[1]), 16.0, 4096.0));
      std::FILE* file = package.at("materials/" + std::string(name) + ".tex");
      if (file == nullptr) continue;
      if (!load_tex(file, wanted, scratch, picture)) {
        log_line("[wallpaper] %s: picture %s not readable", path.c_str(), name);
        continue;
      }
      if (own[0] <= 0.0 || own[1] <= 0.0) own = {1.0 * picture.width, 1.0 * picture.height, 0.0};
    }
    const std::string side = text_of(object, "alignment");
    const auto has = [&](const char* word) { return side.find(word) != std::string::npos; };
    const double x = has("left") ? 0.0 : has("right") ? -own[0] : -own[0] * 0.5;
    const double y = has("top") ? 0.0 : has("bottom") ? own[1] : own[1] * 0.5;
    canvas.draw(picture, screen.then(place).then({own[0], 0, 0, -own[1], x, y}), alpha, tint);
    if (picture.width > 1) ++drawn;
  }
  if (drawn == 0) return "no pictures in the scene";
  if (!write_png(out, width, height, canvas.rgba.data())) {
    std::remove(out.c_str());
    return "cannot write to the card";
  }
  log_line("[wallpaper] %s: %d layers", path.c_str(), drawn);
  return {};
} catch (const std::bad_alloc&) {
  std::remove(scratch.c_str());
  return "not enough memory";
}

}  // namespace xmb
