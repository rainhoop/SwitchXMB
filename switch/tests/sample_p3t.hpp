#pragma once
// Writes a small .p3t of our own making, so the importer can be tested without
// any file of a real theme.

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace sample {

using Bytes = std::vector<std::uint8_t>;

inline void put(Bytes& out, std::uint32_t v, int bytes) {
  for (int i = bytes - 1; i >= 0; --i) out.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
}
inline void word(Bytes& out, const std::string& text) { out.insert(out.end(), text.begin(), text.end()); }
inline void pad(Bytes& out, std::size_t step) {
  while (out.size() % step != 0) out.push_back(0);
}

// zlib stream of stored blocks.
inline Bytes packed(const Bytes& data) {
  Bytes out{0x78, 0x01};
  std::size_t at = 0;
  do {
    const std::size_t part = std::min<std::size_t>(data.size() - at, 60000);
    out.push_back(at + part == data.size() ? 1 : 0);
    const auto n = static_cast<std::uint32_t>(part);
    for (const std::uint32_t v : {n, ~n}) {
      out.push_back(static_cast<std::uint8_t>(v));
      out.push_back(static_cast<std::uint8_t>(v >> 8));
    }
    out.insert(out.end(), data.begin() + static_cast<std::ptrdiff_t>(at),
               data.begin() + static_cast<std::ptrdiff_t>(at + part));
    at += part;
  } while (at < data.size());
  put(out, 0, 4);  // the importer does not need the checksum
  return out;
}

// One colour, RGBA.
inline Bytes gim(std::uint32_t w, std::uint32_t h, std::uint32_t rgba) {
  Bytes pixels;
  for (std::uint32_t y = 0; y < h; ++y) {
    for (std::uint32_t x = 0; x < w; ++x) put(pixels, rgba, 4);
    pad(pixels, 16);
  }
  Bytes out;
  word(out, ".GIM1.00");
  word(out, ".PSP");
  put(out, 0, 4);
  for (const std::uint32_t type : {2u, 3u}) {  // containers
    put(out, type, 2); put(out, 0, 2); put(out, 0, 4); put(out, 16, 4); put(out, 16, 4);
  }
  put(out, 4, 2); put(out, 0, 2); put(out, 0, 4); put(out, 0, 4); put(out, 16, 4);
  put(out, 48, 2); put(out, 0, 2); put(out, 3, 2); put(out, 0, 2);
  put(out, w, 2); put(out, h, 2);
  for (int i = 0; i < 4; ++i) put(out, 0, 4);
  put(out, 64, 4); put(out, 0, 4);
  for (int i = 0; i < 8; ++i) put(out, 0, 4);
  out.insert(out.end(), pixels.begin(), pixels.end());
  return out;
}

// A short buzz in PlayStation ADPCM.
inline Bytes vag() {
  Bytes out;
  word(out, "VAGp");
  put(out, 0x20, 4); put(out, 0, 4); put(out, 16 * 64, 4); put(out, 44100, 4);
  while (out.size() < 48) out.push_back(0);
  for (int block = 0; block < 64; ++block) {
    out.push_back(0);
    out.push_back(block == 63 ? 1 : 0);
    for (int i = 0; i < 14; ++i) out.push_back(i % 2 == 0 ? 0x44 : 0xCC);
  }
  return out;
}

struct Node {
  std::string name;
  std::vector<std::pair<std::string, std::string>> texts;
  std::vector<std::pair<std::string, Bytes>> files;
  std::string id;
  std::vector<Node> children;
  std::vector<std::pair<std::string, std::uint32_t>> numbers = {};
  std::vector<std::pair<std::string, std::vector<float>>> reals = {};
};

class Writer {
 public:
  Bytes write(const Node& root, const char* magic = "P3TF") {
    node(root, 0xFFFFFFFFu);
    Bytes out;
    word(out, magic);
    put(out, 0x110, 4);
    std::uint32_t at = 0x40;
    for (const Bytes* part : {&tree_, &ids_, &strings_, &none_, &floats_, &files_}) {
      put(out, at, 4);
      put(out, static_cast<std::uint32_t>(part->size()), 4);
      at += static_cast<std::uint32_t>(part->size());
    }
    while (out.size() < 0x40) out.push_back(0);
    for (const Bytes* part : {&tree_, &ids_, &strings_, &floats_, &files_}) {
      out.insert(out.end(), part->begin(), part->end());
    }
    return out;
  }

 private:
  std::uint32_t text(const std::string& value) {
    const auto [found, fresh] = known_.try_emplace(value, static_cast<std::uint32_t>(strings_.size()));
    if (fresh) {
      word(strings_, value);
      strings_.push_back(0);
    }
    return found->second;
  }
  void set(std::size_t at, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) tree_[at + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(v >> (24 - 8 * i));
  }
  std::uint32_t node(const Node& n, std::uint32_t parent) {
    const auto at = static_cast<std::uint32_t>(tree_.size());
    put(tree_, text(n.name), 4);
    put(tree_, static_cast<std::uint32_t>(n.texts.size() + n.numbers.size() + n.reals.size() + n.files.size() + (n.id.empty() ? 0 : 1)), 4);
    put(tree_, parent, 4);
    for (int i = 0; i < 4; ++i) put(tree_, 0xFFFFFFFFu, 4);
    for (const auto& [key, value] : n.texts) {
      put(tree_, text(key), 4); put(tree_, 3, 4);
      put(tree_, text(value), 4); put(tree_, static_cast<std::uint32_t>(value.size()), 4);
    }
    for (const auto& [key, value] : n.numbers) {
      put(tree_, text(key), 4); put(tree_, 1, 4);
      put(tree_, value, 4); put(tree_, 0, 4);
    }
    for (const auto& [key, value] : n.reals) {
      put(tree_, text(key), 4); put(tree_, value.size() == 1 ? 2 : 5, 4);
      put(tree_, value.size() == 1 ? std::bit_cast<std::uint32_t>(value[0]) : static_cast<std::uint32_t>(floats_.size() / 4), 4);
      put(tree_, value.size() == 1 ? 0 : static_cast<std::uint32_t>(value.size()), 4);
      for (const float one : value) put(floats_, std::bit_cast<std::uint32_t>(one), 4);
    }
    for (const auto& [key, value] : n.files) {
      put(tree_, text(key), 4); put(tree_, 6, 4);
      put(tree_, static_cast<std::uint32_t>(files_.size()), 4);
      put(tree_, static_cast<std::uint32_t>(value.size()), 4);
      files_.insert(files_.end(), value.begin(), value.end());
      pad(files_, 16);
    }
    if (!n.id.empty()) {
      put(tree_, text("id"), 4); put(tree_, 7, 4);
      put(tree_, static_cast<std::uint32_t>(ids_.size()), 4); put(tree_, 0, 4);
      put(ids_, at, 4);
      word(ids_, n.id);
      ids_.push_back(0);
      pad(ids_, 4);
    }
    std::uint32_t before = 0xFFFFFFFFu;
    for (const Node& child : n.children) {
      const std::uint32_t made = node(child, at);
      if (before == 0xFFFFFFFFu) set(at + 20, made);
      else set(before + 16, made);
      before = made;
    }
    return at;
  }
  Bytes tree_, ids_, strings_, floats_, files_, none_;
  std::map<std::string, std::uint32_t> known_;
};

// A DXT1 texture of one RGB565 colour, 256x128.
inline Bytes gtf(std::uint32_t colour, std::uint32_t width = 256, std::uint32_t height = 128) {
  Bytes out;
  const std::uint32_t blocks = width / 4 * (height / 4);
  put(out, 0x02020000u, 4); put(out, blocks * 8, 4); put(out, 1, 4); put(out, 0, 4);
  put(out, 0x80, 4); put(out, blocks * 8, 4);
  out.push_back(0xA6); out.push_back(1); out.push_back(2); out.push_back(0);
  put(out, 0xAAE4, 4);
  put(out, width, 2); put(out, height, 2); put(out, 1, 2); put(out, 0, 2);
  put(out, width * 2, 4);
  while (out.size() < 0x80) out.push_back(0);
  for (std::uint32_t block = 0; block < blocks; ++block) {
    out.push_back(static_cast<std::uint8_t>(colour));
    out.push_back(static_cast<std::uint8_t>(colour >> 8));
    for (int i = 0; i < 6; ++i) out.push_back(0);
  }
  return out;
}

// A compiled script that only sets duration = 0.25 and switch_time = 0.1.
inline Bytes script() {
  Bytes out;
  const auto le = [&](std::uint32_t v) {
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
  };
  word(out, "VSMX");
  const std::string names = std::string("other") + '\0' + "duration" + '\0' + "switch_time" + '\0';
  for (const std::uint32_t v : {0x10000u, 52u, 32u, 0u, 0u, 0u, 0u, 0u, 0u, 84u,
                                static_cast<std::uint32_t>(names.size()), 3u}) le(v);
  for (const std::uint32_t v : {0x2Eu, 1u, 0x27u, 0x3E800000u, 0x2Eu, 2u, 0x27u, 0x3DCCCCCDu}) le(v);
  word(out, names);
  return out;
}

// The scene of a dynamic theme: pictures on one model, switched by a script.
// With `solid` every actor has its own model, as in a real 3D scene.
// `painted`: the first picture is a large backdrop.
inline Bytes scene(bool solid = false, bool painted = false) {
  Node actors{"scene", {}, {}, {}, {}};
  Node materials{"materialtable", {}, {}, {}, {}};
  Node textures{"texturetable", {}, {}, {}, {}};
  Node files{"filetable", {}, {}, {}, {}};
  std::uint32_t n = 0;
  for (const std::uint32_t colour : {0xF800u, 0x07E0u, 0x001Fu}) {
    const std::string id = std::to_string(n);
    actors.children.push_back({"actor", {{"model", solid ? "mdl_" + id : "mdl"}, {"material", "mtrl_" + id}}, {}, {}, {}});
    materials.children.push_back({"material", {}, {}, "mtrl_" + id, {{"_texture", {{"texref", id + ".gtf"}}, {}, {}, {}}}});
    textures.children.push_back({"texture", {}, {}, id + ".gtf", {}, {{"fileindex", n}}});
    files.children.push_back({"file", {}, {{"src", painted && n == 0 ? gtf(colour, 1024, 1024) : gtf(colour)}}, {}, {}});
    ++n;
  }
  actors.children.push_back({"script", {}, {}, {}, {}, {{"fileindex", n}}});
  files.children.push_back({"file", {}, {{"src", script()}}, {}, {}});
  return Writer().write({"raf", {}, {}, {}, {actors, materials, textures, files}}, "RAFO");
}

// A square of two triangles as the EDGE tools store it, its indices packed.
inline Bytes square() {
  Bytes out;
  const auto real = [&](float v) { put(out, std::bit_cast<std::uint32_t>(v), 4); };
  put(out, 1, 4);
  while (out.size() < 0x10) out.push_back(0);
  put(out, 0, 4); put(out, 0, 2); out.push_back(0x20); out.push_back(0);
  put(out, 4, 2); put(out, 6, 2);                     // corners, indices
  put(out, 0, 4);
  put(out, 0x90, 4); put(out, 16, 4); put(out, 0xA0, 4); put(out, 0, 4);
  while (out.size() < 0x10 + 0x2C) out.push_back(0);
  put(out, 0xD0, 4);                                  // places in the picture
  while (out.size() < 0x10 + 0x74) out.push_back(0);
  put(out, 0xF0, 4);
  while (out.size() < 0x90) out.push_back(0);
  put(out, 0, 2); put(out, 0, 2); put(out, 1, 2); out.push_back(0); out.push_back(0);
  out.push_back(0x00); out.push_back(0xD0);           // all new; three new ones, then an edge kept
  while (out.size() < 0xA0) out.push_back(0);
  for (const float x : {-1.0f, 1.0f}) {
    for (const float y : {-1.0f, 1.0f}) { real(x); real(y); real(0.0f); }
  }
  for (const std::uint32_t u : {0u, 0x3C00u}) {       // halves: 0 and 1
    for (const std::uint32_t v : {0u, 0x3C00u}) { put(out, u, 2); put(out, v, 2); put(out, 0, 4); }
  }
  out.push_back(1); out.push_back(8);
  while (out.size() < 0xF8) out.push_back(0);
  out.push_back(0); out.push_back(3); out.push_back(2); out.push_back(5);
  put(out, 0, 4);
  return out;
}

// box = new Actor("box"); box.setColor([1, 1, 1, 0], 2);
// System.timer[0] = new IntervalTimer(0.5, function() { box.position = box.position + [1, 0, 0]; });
inline Bytes moving_script() {
  Bytes out;
  const auto le = [&](std::uint32_t v) {
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
  };
  const auto wide = [](const std::string& text) {
    std::string made;
    for (const char c : text) { made.push_back(c); made.push_back(0); }
    return made;
  };
  const std::string texts = wide(std::string("box") + '\0');
  const std::string fields = wide(std::string("timer") + '\0' + "position" + '\0' + "setColor" + '\0');
  const std::string names = std::string("box") + '\0' + "Actor" + '\0' + "System" + '\0' + "IntervalTimer" + '\0';
  const std::uint32_t one = 0x3F800000u;
  const std::vector<std::pair<std::uint32_t, std::uint32_t>> code{
      {0x2E, 0}, {0x2E, 1}, {0x28, 0}, {0x3E, 1}, {0x01, 0}, {0x22, 0},
      {0x2E, 0}, {0x30, 2}, {0x27, one}, {0x27, one}, {0x27, one}, {0x27, 0}, {0x49, 4}, {0x26, 2}, {0x3D, 2}, {0x22, 0},
      {0x2E, 2}, {0x2F, 0}, {0x26, 0}, {0x34, 0}, {0x2E, 3}, {0x27, 0x3F000000u}, {0x2A, 26}, {0x3E, 2}, {0x01, 0}, {0x45, 0},
      {0x2E, 0}, {0x2F, 1}, {0x2E, 0}, {0x2F, 1}, {0x27, one}, {0x26, 0}, {0x26, 0}, {0x49, 3}, {0x02, 0}, {0x01, 0}, {0x22, 0},
      {0x23, 0}, {0x3F, 0}};
  word(out, "VSMX");
  const auto size = static_cast<std::uint32_t>(code.size() * 8);
  std::uint32_t at = 52;
  le(0x10000u);
  le(at); le(size); at += size;
  for (const auto& [part, count] : {std::pair{&texts, 1u}, std::pair{&fields, 3u}, std::pair{&names, 4u}}) {
    le(at); le(static_cast<std::uint32_t>(part->size())); le(count);
    at += static_cast<std::uint32_t>(part->size());
  }
  for (const auto& [kind, value] : code) { le(kind); le(value); }
  word(out, texts); word(out, fields); word(out, names);
  return out;
}

// A real 3D scene: a red square in front of a blue one, moved by a script.
inline Bytes solid_scene() {
  Node actors{"scene", {}, {}, {}, {}};
  Node materials{"materialtable", {}, {}, {}, {}};
  Node textures{"texturetable", {}, {}, {}, {}};
  Node models{"modeltable", {}, {}, {}, {}};
  Node files{"filetable", {}, {}, {}, {}};
  actors.children.push_back({"camera", {}, {}, "camera", {}, {{"type", 0}},
                             {{"position", {0, 0, 4}}, {"direction", {0, 0, -1}}, {"up", {0, 1, 0}}, {"yfov", {0.8f}},
                              {"znear", {0.1f}}, {"zfar", {100.0f}}}});
  std::uint32_t n = 0;
  for (const std::uint32_t colour : {0xF800u, 0x001Fu}) {
    const std::string id = n == 0 ? "box" : "far";
    const float far = n == 0 ? 0.0f : -2.0f;
    actors.children.push_back({"actor", {{"model", "square"}, {"material", id}}, {}, id, {}, {},
                               {{"position", {0, 0, far}}, {"scale", {1.0f + static_cast<float>(n), 1, 1}}, {"color", {1, 1, 1, 1}}}});
    materials.children.push_back({"material", {{"effect", "pure_texture"}}, {}, id, {{"_texture", {{"texref", id + ".gtf"}}, {}, {}, {}}}});
    textures.children.push_back({"texture", {}, {}, id + ".gtf", {}, {{"fileindex", n}}});
    files.children.push_back({"file", {}, {{"src", gtf(colour, 64, 64)}}, {}, {}});
    ++n;
  }
  models.children.push_back({"model", {}, {}, "square", {{"geometry", {}, {}, {}, {}, {{"fileindex", 2}}}}});
  actors.children.push_back({"script", {}, {}, {}, {}, {{"fileindex", 3}}});
  files.children.push_back({"file", {}, {{"src", square()}}, {}, {}});
  files.children.push_back({"file", {}, {{"src", moving_script()}}, {}, {}});
  return Writer().write({"raf", {}, {}, {}, {actors, materials, textures, models, files}}, "RAFO");
}

inline Bytes packed_scene(const Bytes& raw) {
  Bytes out;
  word(out, "_RAF");
  put(out, static_cast<std::uint32_t>(raw.size()), 4);
  const Bytes body = packed(raw);
  out.insert(out.end(), body.begin(), body.end());
  return out;
}

// `picture` is a JPEG or PNG file; without one the theme has a moving scene.
inline Bytes theme(const Bytes& picture, const Bytes& moving = Bytes(32, 1)) {
  Node info{"info", {{"name", "Sample"}, {"author", "Tester"}},
            {{"preview", packed(gim(48, 27, 0x2060C0FFu))}}, {}, {}};
  info.children.push_back({"localizedinfo", {{"locale", "ru"}, {"name", "Образец"}}, {}, {}, {}});
  const Bytes icon = packed(gim(30, 30, 0xFFC040FFu));
  Node image{"bgimage", {}, {}, {}, {}};
  image.files.emplace_back(picture.empty() ? "anim" : "hd", picture.empty() ? moving : picture);
  return Writer().write(
      {"theme", {}, {}, {}, {
          {"infotable", {}, {}, {}, {info}},
          {"icontable", {}, {}, {}, {{"icon", {}, {{"src", icon}}, "icon_game", {}},
                                     {"icon", {}, {{"src", icon}}, "icon_user", {}}}},
          {"bgimagetable", {}, {}, {}, {image}},
          {"setable", {}, {}, {}, {{"se", {}, {{"src", packed(vag())}}, "se_cursor", {}}}}}});
}

}  // namespace sample
