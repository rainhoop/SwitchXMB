#include "launcher/scene.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace xmb {
namespace {

constexpr std::size_t kMostVertices = 60000;

struct Big {  // a checked look at big-endian data
  const std::uint8_t* data;
  std::size_t size;

  [[nodiscard]] std::uint32_t u8(std::size_t at) const { return at < size ? data[at] : 0u; }
  [[nodiscard]] std::uint32_t u16(std::size_t at) const { return u8(at) << 8 | u8(at + 1); }
  [[nodiscard]] std::uint32_t u32(std::size_t at) const { return u16(at) << 16 | u16(at + 2); }
  [[nodiscard]] float f32(std::size_t at) const {
    const std::uint32_t bits = u32(at);
    float out = 0.0f;
    std::memcpy(&out, &bits, sizeof(out));
    return std::isfinite(out) ? out : 0.0f;
  }
  [[nodiscard]] float f16(std::size_t at) const {
    const std::uint32_t v = u16(at);
    const float sign = (v & 0x8000u) != 0 ? -1.0f : 1.0f;
    const int power = static_cast<int>(v >> 10 & 31u);
    const float rest = static_cast<float>(v & 1023u) / 1024.0f;
    if (power == 31) return 0.0f;
    return power == 0 ? sign * std::ldexp(rest, -14) : sign * std::ldexp(1.0f + rest, power - 15);
  }
  [[nodiscard]] bool has(std::size_t at, std::size_t count) const { return at <= size && count <= size - at; }
};

// Bits from the highest of every byte on.
class Bits {
 public:
  Bits(const Big& from, std::size_t at) : from_(from), at_(at * 8) {}
  std::uint32_t take(int count) {
    std::uint32_t out = 0;
    for (; count > 0; --count, ++at_) out = out << 1 | (from_.u8(at_ / 8) >> (7 - at_ % 8) & 1u);
    return out;
  }

 private:
  const Big& from_;
  std::size_t at_;
};

// Indices packed by EDGE: one bit for every index (0 = the next new vertex),
// two bits for every triangle (which edge of the one before it keeps), and the
// remaining indices as differences to the one eight places before.
bool unpack_indices(const Big& file, std::size_t at, std::size_t count, std::size_t vertices,
                    std::vector<std::uint16_t>& out) {
  const std::size_t known = file.u16(at);
  const auto base = static_cast<int>(file.u16(at + 2));
  const std::size_t flags = file.u16(at + 4);
  const int width = static_cast<int>(file.u8(at + 6));
  const std::size_t triangles = count / 3;
  const std::size_t shapes = at + 8 + flags;
  const std::size_t deltas = shapes + (triangles * 2 + 7) / 8;
  if (width > 16 || !file.has(at, deltas - at + (known * static_cast<std::size_t>(width) + 7) / 8)) return false;
  std::vector<std::uint16_t> again(known);
  Bits numbers(file, deltas);
  for (std::size_t i = 0; i < known; ++i) {
    const int value = static_cast<int>(numbers.take(width)) - base + (i >= 8 ? again[i - 8] : 0);
    again[i] = static_cast<std::uint16_t>(value);
  }
  Bits fresh(file, at + 8);
  Bits shape(file, shapes);
  std::size_t next_new = 0;
  std::size_t next_known = 0;
  std::size_t used = 0;
  bool good = true;
  const auto next = [&]() -> std::uint16_t {
    if (used++ >= flags * 8) {
      good = false;
      return 0;
    }
    std::size_t value = 0;
    if (fresh.take(1) != 0) {
      if (next_known >= known) good = false;
      else value = again[next_known++];
    } else {
      value = next_new++;
    }
    if (value >= vertices) good = false;
    return static_cast<std::uint16_t>(value);
  };
  std::array<std::uint16_t, 3> t{};
  out.reserve(triangles * 3);
  for (std::size_t i = 0; i < triangles && good; ++i) {
    switch (shape.take(2)) {
      case 0: t = {t[0], t[2], next()}; break;
      case 1: t = {t[2], t[1], next()}; break;
      case 2: t = {t[1], t[0], next()}; break;
      default: {
        const std::uint16_t a = next();
        const std::uint16_t b = next();
        t = {a, b, next()};
      }
    }
    out.insert(out.end(), t.begin(), t.end());
  }
  return good;
}

// Where an attribute lies in a stream: -1 = not there.
int attribute_at(const Big& file, std::size_t description, std::uint32_t id, std::uint32_t format) {
  if (description == 0 || !file.has(description, 8)) return -1;
  const std::uint32_t count = std::min<std::uint32_t>(file.u8(description), 16);
  for (std::uint32_t i = 0; i < count; ++i) {
    const std::size_t at = description + 8 + i * 8;
    if (file.u8(at + 3) == id && file.u8(at + 1) == format) return static_cast<int>(file.u8(at));
  }
  return -1;
}

}  // namespace

bool read_edge_model(const std::uint8_t* data, std::size_t size, std::vector<SceneMesh>& out) {
  const Big file{data, size};
  const std::uint32_t parts = file.u32(0);
  if (parts == 0 || parts > 64) return false;
  for (std::uint32_t part = 0; part < parts; ++part) {
    const std::size_t head = 0x10 + std::size_t{part} * 0x80;
    if (!file.has(head, 0x80)) return false;
    const std::size_t vertices = file.u16(head + 8);
    const std::size_t indices = file.u16(head + 10);
    const std::uint32_t flavor = file.u8(head + 6) >> 4;
    const std::size_t places = file.u32(head + 0x18);
    const std::size_t second = file.u32(head + 0x1C);
    const std::size_t rest = file.u32(head + 0x2C);
    if (vertices == 0 || vertices > kMostVertices || !file.has(places, vertices * 12)) return false;
    SceneMesh mesh;
    if (flavor >= 2) {
      if (!unpack_indices(file, file.u32(head + 0x10), indices, vertices, mesh.indices)) return false;
    } else {
      const std::size_t at = file.u32(head + 0x10);
      if (!file.has(at, indices * 2)) return false;
      for (std::size_t i = 0; i < indices; ++i) {
        if (file.u16(at + i * 2) >= vertices) return false;
        mesh.indices.push_back(static_cast<std::uint16_t>(file.u16(at + i * 2)));
      }
    }
    const std::size_t normals = file.u32(head + 0x6C);
    const int normal = attribute_at(file, normals, 2, 6);
    const std::size_t normal_step = file.u8(normals + 1);
    const std::size_t pictures = file.u32(head + 0x74);
    const int half = attribute_at(file, pictures, 5, 3);
    const int whole = attribute_at(file, pictures, 5, 2);
    const std::size_t picture_step = file.u8(pictures + 1);
    mesh.vertices.resize(vertices);
    for (std::size_t i = 0; i < vertices; ++i) {
      SceneVertex& v = mesh.vertices[i];
      const std::size_t at = places + i * 12;
      v.x = file.f32(at);
      v.y = file.f32(at + 4);
      v.z = file.f32(at + 8);
      if (normal >= 0 && second != 0) {  // eleven, eleven and ten bits with a sign
        const std::uint32_t bits = file.u32(second + i * normal_step + static_cast<std::size_t>(normal));
        const auto part_of = [&](int shift, int width) {
          auto value = static_cast<int>(bits >> shift & ((1u << width) - 1u));
          if (value >= 1 << (width - 1)) value -= 1 << width;
          return std::max(-1.0f, static_cast<float>(value) / static_cast<float>((1 << (width - 1)) - 1));
        };
        v.nx = part_of(0, 11);
        v.ny = part_of(11, 11);
        v.nz = part_of(22, 10);
      }
      const std::size_t uv = rest + i * picture_step;
      if (rest != 0 && half >= 0) {
        v.u = file.f16(uv + static_cast<std::size_t>(half));
        v.v = file.f16(uv + static_cast<std::size_t>(half) + 2);
      } else if (rest != 0 && whole >= 0) {
        v.u = file.f32(uv + static_cast<std::size_t>(whole));
        v.v = file.f32(uv + static_cast<std::size_t>(whole) + 4);
      }
    }
    out.push_back(std::move(mesh));
  }
  return true;
}

// ---- the file. Only this program writes and reads it, on little-endian
// processors, so the structures are stored as they are.

namespace {

constexpr std::uint32_t kMark = 0x31534D58;  // "XMS1"
constexpr std::uint32_t kMostItems = 4096;
constexpr std::uint32_t kMostBytes = 48u << 20;

struct Writer {
  std::FILE* file;
  bool good = true;
  void raw(const void* data, std::size_t size) { good = good && (size == 0 || std::fwrite(data, 1, size, file) == size); }
  void number(std::uint32_t value) { raw(&value, sizeof(value)); }
  template <typename T>
  void list(const std::vector<T>& values) {
    number(static_cast<std::uint32_t>(values.size()));
    raw(values.data(), values.size() * sizeof(T));
  }
  void text(const std::string& value) {
    number(static_cast<std::uint32_t>(value.size()));
    raw(value.data(), value.size());
  }
};

struct Reader {
  std::FILE* file;
  std::size_t left;  // bytes of the file: damaged lengths ask for no more
  bool good = true;
  void raw(void* data, std::size_t size) {
    good = good && size <= left && (size == 0 || std::fread(data, 1, size, file) == size);
    if (good) left -= size;
  }
  std::uint32_t number(std::uint32_t most = kMostItems) {
    std::uint32_t value = 0;
    raw(&value, sizeof(value));
    if (value > most) good = false;
    return good ? value : 0;
  }
  template <typename T>
  void list(std::vector<T>& values) {
    const std::uint32_t count = number(kMostBytes);
    if (!good || count * sizeof(T) > left) {
      good = false;
      return;
    }
    values.resize(count);
    raw(values.data(), count * sizeof(T));
  }
  void text(std::string& value) {
    value.resize(number(256));
    raw(value.data(), value.size());
  }
};

template <typename File, typename Actor>
void actor_body(File& file, Actor& a) {
  for (auto* four : {&a.position, &a.rotation, &a.scale, &a.color, &a.uv_offset, &a.uv_scale}) {
    file.raw(four->data(), sizeof(Four));
  }
}

}  // namespace

bool write_scene(const std::string& path, const SceneData& scene) {
  Writer out{std::fopen(path.c_str(), "wb")};
  if (out.file == nullptr) return false;
  out.number(kMark);
  out.number(static_cast<std::uint32_t>(scene.actors.size()));
  for (const SceneActor& a : scene.actors) {
    out.text(a.id);
    const std::int32_t links[2] = {a.model, a.picture};
    out.raw(links, sizeof(links));
    out.number((a.see_through ? 1u : 0u) | (a.writes_depth ? 2u : 0u) | (a.lit ? 4u : 0u));
    actor_body(out, a);
  }
  const SceneCamera& c = scene.camera;
  out.text(c.id);
  for (const Four* four : {&c.position, &c.direction, &c.up}) out.raw(four->data(), sizeof(Four));
  const float lens[4] = {c.angle, c.height, c.near_plane, c.far_plane};
  out.raw(lens, sizeof(lens));
  out.number(scene.light.on ? 1u : 0u);
  out.raw(scene.light.color.data(), sizeof(Four));
  out.raw(scene.light.position.data(), sizeof(Four));
  out.raw(&scene.light.fading, sizeof(float));
  out.list(scene.script);
  out.number(static_cast<std::uint32_t>(scene.models.size()));
  for (const std::vector<int>& model : scene.models) out.list(model);
  out.number(static_cast<std::uint32_t>(scene.meshes.size()));
  for (const SceneMesh& mesh : scene.meshes) {
    out.list(mesh.vertices);
    out.list(mesh.indices);
  }
  out.number(static_cast<std::uint32_t>(scene.pictures.size()));
  for (const ScenePicture& p : scene.pictures) {
    for (const int v : {p.width, p.height, p.format, p.repeat ? 1 : 0}) out.number(static_cast<std::uint32_t>(v));
    out.list(p.data);
  }
  const bool closed = std::fclose(out.file) == 0;
  if (closed && out.good) return true;
  std::remove(path.c_str());
  return false;
}

bool read_scene(const std::string& path, SceneData& out) {
  out = {};
  struct Closer {
    std::FILE* file;
    ~Closer() {
      if (file != nullptr) std::fclose(file);
    }
  } closer{std::fopen(path.c_str(), "rb")};
  if (closer.file == nullptr) return false;
  std::fseek(closer.file, 0, SEEK_END);
  const long size = std::ftell(closer.file);
  std::fseek(closer.file, 0, SEEK_SET);
  if (size <= 0 || static_cast<std::size_t>(size) > kMostBytes) return false;
  Reader in{closer.file, static_cast<std::size_t>(size)};
  if (in.number(kMark) != kMark) return false;
  out.actors.resize(in.number());
  for (SceneActor& a : out.actors) {
    in.text(a.id);
    std::int32_t links[2]{};
    in.raw(links, sizeof(links));
    a.model = links[0];
    a.picture = links[1];
    const std::uint32_t flags = in.number();
    a.see_through = (flags & 1u) != 0;
    a.writes_depth = (flags & 2u) != 0;
    a.lit = (flags & 4u) != 0;
    actor_body(in, a);
  }
  SceneCamera& c = out.camera;
  in.text(c.id);
  for (Four* four : {&c.position, &c.direction, &c.up}) in.raw(four->data(), sizeof(Four));
  float lens[4]{};
  in.raw(lens, sizeof(lens));
  c.angle = lens[0];
  c.height = lens[1];
  c.near_plane = lens[2];
  c.far_plane = lens[3];
  out.light.on = in.number() != 0;
  in.raw(out.light.color.data(), sizeof(Four));
  in.raw(out.light.position.data(), sizeof(Four));
  in.raw(&out.light.fading, sizeof(float));
  in.list(out.script);
  out.models.resize(in.number());
  for (std::vector<int>& model : out.models) in.list(model);
  out.meshes.resize(in.number());
  for (SceneMesh& mesh : out.meshes) {
    in.list(mesh.vertices);
    in.list(mesh.indices);
    for (const std::uint16_t index : mesh.indices) in.good = in.good && index < mesh.vertices.size();
  }
  out.pictures.resize(in.number());
  for (ScenePicture& p : out.pictures) {
    p.width = static_cast<int>(in.number(4096));
    p.height = static_cast<int>(in.number(4096));
    p.format = static_cast<int>(in.number(5));
    p.repeat = in.number(1) != 0;
    in.list(p.data);
    const auto w = static_cast<std::size_t>(p.width);
    const auto h = static_cast<std::size_t>(p.height);
    const std::size_t need =
        p.format == 0 ? w * h * 4 : (w + 3) / 4 * ((h + 3) / 4) * (p.format == 1 ? 8u : 16u);
    in.good = in.good && w > 0 && h > 0 && p.data.size() >= need;
  }
  for (const std::vector<int>& model : out.models) {
    for (const int mesh : model) in.good = in.good && mesh >= 0 && mesh < static_cast<int>(out.meshes.size());
  }
  for (const SceneActor& a : out.actors) {
    in.good = in.good && a.model >= 0 && a.model < static_cast<int>(out.models.size()) && a.picture >= -1 &&
              a.picture < static_cast<int>(out.pictures.size());
  }
  if (in.good) return true;
  out = {};
  return false;
}

// ---- where things are

Matrix multiply(const Matrix& a, const Matrix& b) {
  Matrix out{};
  for (std::size_t c = 0; c < 4; ++c) {
    for (std::size_t r = 0; r < 4; ++r) {
      for (std::size_t k = 0; k < 4; ++k) out[c * 4 + r] += a[k * 4 + r] * b[c * 4 + k];
    }
  }
  return out;
}

Matrix actor_matrix(const SceneActor& a) {
  const float sx = std::sin(a.rotation[0]), cx = std::cos(a.rotation[0]);
  const float sy = std::sin(a.rotation[1]), cy = std::cos(a.rotation[1]);
  const float sz = std::sin(a.rotation[2]), cz = std::cos(a.rotation[2]);
  const Matrix x{1, 0, 0, 0, 0, cx, sx, 0, 0, -sx, cx, 0, 0, 0, 0, 1};
  const Matrix y{cy, 0, -sy, 0, 0, 1, 0, 0, sy, 0, cy, 0, 0, 0, 0, 1};
  const Matrix z{cz, sz, 0, 0, -sz, cz, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
  Matrix out = multiply(z, multiply(y, x));
  for (std::size_t c = 0; c < 3; ++c) {
    for (std::size_t r = 0; r < 3; ++r) out[c * 4 + r] *= a.scale[c];
  }
  for (std::size_t r = 0; r < 3; ++r) out[12 + r] = a.position[r];
  return out;
}

Matrix scene_view(const SceneCamera& camera, float aspect) {
  using Three = std::array<float, 3>;
  const auto cross = [](const Three& a, const Three& b) {
    return Three{a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
  };
  const auto unit = [](Three a, const Three& fallback) {
    const float length = std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
    if (!(length > 1e-6f)) return fallback;
    for (float& v : a) v /= length;
    return a;
  };
  const Three ahead = unit({camera.direction[0], camera.direction[1], camera.direction[2]}, {0.0f, 0.0f, -1.0f});
  const Three side = unit(cross(ahead, {camera.up[0], camera.up[1], camera.up[2]}), {1.0f, 0.0f, 0.0f});
  const Three up = cross(side, ahead);
  const auto away = [&](const Three& a) {
    return -(a[0] * camera.position[0] + a[1] * camera.position[1] + a[2] * camera.position[2]);
  };
  const Matrix view{side[0], up[0], -ahead[0], 0, side[1], up[1], -ahead[1], 0,
                    side[2], up[2], -ahead[2], 0, away(side), away(up), -away(ahead), 1};
  const float n = std::max(camera.near_plane, camera.far_plane * 1e-5f);  // what 24 bits of depth can tell apart
  const float f = std::max(camera.far_plane, n * 2.0f);
  Matrix lens{};
  if (camera.height > 0.0f) {
    lens[0] = 1.0f / (camera.height * aspect);
    lens[5] = 1.0f / camera.height;
    lens[10] = -2.0f / (f - n);
    lens[14] = -(f + n) / (f - n);
    lens[15] = 1.0f;
  } else {
    const float k = 1.0f / std::tan(std::clamp(camera.angle, 0.02f, 3.0f) * 0.5f);
    lens[0] = k / aspect;
    lens[5] = k;
    lens[10] = -(f + n) / (f - n);
    lens[11] = -1.0f;
    lens[14] = -2.0f * f * n / (f - n);
  }
  return multiply(lens, view);
}

}  // namespace xmb
