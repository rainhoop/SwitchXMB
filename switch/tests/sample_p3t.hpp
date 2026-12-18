#pragma once
// Writes a small .p3t of our own making, so the importer can be tested without
// any file of a real theme.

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

// zlib stream with one stored block; `data` is below 64 KiB.
inline Bytes packed(const Bytes& data) {
  Bytes out{0x78, 0x01, 1};
  const auto n = static_cast<std::uint32_t>(data.size());
  for (const std::uint32_t v : {n, ~n}) {
    out.push_back(static_cast<std::uint8_t>(v));
    out.push_back(static_cast<std::uint8_t>(v >> 8));
  }
  out.insert(out.end(), data.begin(), data.end());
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
};

class Writer {
 public:
  Bytes write(const Node& root) {
    node(root, 0xFFFFFFFFu);
    Bytes out;
    word(out, "P3TF");
    put(out, 0x110, 4);
    std::uint32_t at = 0x40;
    for (const Bytes* part : {&tree_, &ids_, &strings_, &none_, &none_, &files_}) {
      put(out, at, 4);
      put(out, static_cast<std::uint32_t>(part->size()), 4);
      at += static_cast<std::uint32_t>(part->size());
    }
    while (out.size() < 0x40) out.push_back(0);
    for (const Bytes* part : {&tree_, &ids_, &strings_, &files_}) {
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
    put(tree_, static_cast<std::uint32_t>(n.texts.size() + n.files.size() + (n.id.empty() ? 0 : 1)), 4);
    put(tree_, parent, 4);
    for (int i = 0; i < 4; ++i) put(tree_, 0xFFFFFFFFu, 4);
    for (const auto& [key, value] : n.texts) {
      put(tree_, text(key), 4); put(tree_, 3, 4);
      put(tree_, text(value), 4); put(tree_, static_cast<std::uint32_t>(value.size()), 4);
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
  Bytes tree_, ids_, strings_, files_, none_;
  std::map<std::string, std::uint32_t> known_;
};

// `picture` is a JPEG or PNG file; without one the theme only has an
// animated scene, which SwitchXMB cannot show.
inline Bytes theme(const Bytes& picture) {
  Node info{"info", {{"name", "Sample"}, {"author", "Tester"}},
            {{"preview", packed(gim(48, 27, 0x2060C0FFu))}}, {}, {}};
  info.children.push_back({"localizedinfo", {{"locale", "ru"}, {"name", "Образец"}}, {}, {}, {}});
  const Bytes icon = packed(gim(30, 30, 0xFFC040FFu));
  Node image{"bgimage", {}, {}, {}, {}};
  image.files.emplace_back(picture.empty() ? "anim" : "hd", picture.empty() ? Bytes(32, 1) : picture);
  return Writer().write(
      {"theme", {}, {}, {}, {
          {"infotable", {}, {}, {}, {info}},
          {"icontable", {}, {}, {}, {{"icon", {}, {{"src", icon}}, "icon_game", {}},
                                     {"icon", {}, {{"src", icon}}, "icon_user", {}}}},
          {"bgimagetable", {}, {}, {}, {image}},
          {"setable", {}, {}, {}, {{"se", {}, {{"src", packed(vag())}}, "se_cursor", {}}}}}});
}

}  // namespace sample
