#include "launcher/p3t.hpp"

#include "launcher/library.hpp"
#include "launcher/theme.hpp"
#include "log.hpp"
#include "paths.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <optional>
#include <string_view>
#include <sys/stat.h>
#include <utility>
#include <vector>

extern "C" {
#include "puff.h"
}

namespace xmb {
namespace {

using Bytes = std::vector<std::uint8_t>;
constexpr std::uint32_t kNone = 0xFFFFFFFFu;
constexpr std::size_t kMaxFile = 64u << 20;
constexpr std::size_t kMaxPart = 16u << 20;

// Read-only view; every access is checked because the file is not trusted.
struct View {
  const std::uint8_t* data = nullptr;
  std::size_t size = 0;

  [[nodiscard]] View part(std::size_t at, std::size_t length) const {
    if (at >= size) return {};
    return {data + at, std::min(length, size - at)};
  }
  [[nodiscard]] std::uint32_t u32(std::size_t at) const {
    if (size < 4 || at > size - 4) return 0;
    return static_cast<std::uint32_t>(data[at]) << 24 | static_cast<std::uint32_t>(data[at + 1]) << 16 |
           static_cast<std::uint32_t>(data[at + 2]) << 8 | data[at + 3];
  }
  [[nodiscard]] std::uint32_t u16(std::size_t at) const {
    if (size < 2 || at > size - 2) return 0;
    return static_cast<std::uint32_t>(data[at]) << 8 | data[at + 1];
  }
  [[nodiscard]] std::string text(std::size_t at) const {
    std::string out;
    while (at < size && data[at] != 0 && out.size() < 200) {
      const char c = static_cast<char>(data[at++]);
      out.push_back(static_cast<unsigned char>(c) < ' ' ? ' ' : c);
    }
    return out;
  }
};

// The file is a header, a tree of named elements, tables of ids and strings,
// and the packed files themselves. All numbers are big-endian.
struct Archive {
  View tree, ids, strings, files;

  struct Element {
    std::size_t at = 0;
    std::string name;
  };

  bool open(View file) {
    if (file.size < 0x40 || std::memcmp(file.data, "P3TF", 4) != 0) return false;
    tree = file.part(file.u32(0x08), file.u32(0x0C));
    ids = file.part(file.u32(0x10), file.u32(0x14));
    strings = file.part(file.u32(0x18), file.u32(0x1C));
    files = file.part(file.u32(0x30), file.u32(0x34));
    return tree.size >= 28;
  }

  [[nodiscard]] std::vector<Element> elements() const {
    std::vector<Element> out;
    std::vector<std::uint32_t> open{0};
    while (!open.empty() && out.size() < 4096) {
      const std::size_t at = open.back();
      open.pop_back();
      if (at + 28 > tree.size) continue;
      out.push_back({at, strings.text(tree.u32(at))});
      if (const std::uint32_t next = tree.u32(at + 16); next != kNone) open.push_back(next);
      if (const std::uint32_t child = tree.u32(at + 20); child != kNone) open.push_back(child);
    }
    return out;
  }

  // Offset of an attribute's type word, 0 when the element does not have it.
  [[nodiscard]] std::size_t attribute(const Element& element, std::string_view name) const {
    const std::uint32_t count = std::min<std::uint32_t>(tree.u32(element.at + 4), 64);
    for (std::uint32_t i = 0; i < count; ++i) {
      const std::size_t at = element.at + 28 + i * 16;
      if (at + 16 <= tree.size && strings.text(tree.u32(at)) == name) return at + 4;
    }
    return 0;
  }
  [[nodiscard]] std::string text(const Element& element, std::string_view name) const {
    const std::size_t at = attribute(element, name);
    if (at == 0) return {};
    const std::uint32_t type = tree.u32(at);
    if (type == 3) return strings.text(tree.u32(at + 4));
    if (type == 7 || type == 8) return ids.text(static_cast<std::size_t>(tree.u32(at + 4)) + 4);
    return {};
  }
  // Pictures and sounds are zlib streams, photos are stored as they are.
  [[nodiscard]] Bytes file(const Element& element, std::string_view name) const {
    const std::size_t at = attribute(element, name);
    if (at == 0 || tree.u32(at) != 6) return {};
    const View raw = files.part(tree.u32(at + 4), tree.u32(at + 8));
    if (raw.size > 6 && (raw.data[0] & 0x0F) == 8 && raw.u16(0) % 31 == 0) {
      unsigned long size = 0;
      unsigned long source = static_cast<unsigned long>(raw.size - 2);
      if (puff(nullptr, &size, raw.data + 2, &source) == 0 && size > 0 && size <= kMaxPart) {
        Bytes out(size);
        source = static_cast<unsigned long>(raw.size - 2);
        if (puff(out.data(), &size, raw.data + 2, &source) == 0) return out;
      }
    }
    return raw.size > 0 ? Bytes(raw.data, raw.data + raw.size) : Bytes{};
  }
};

struct Picture {
  std::size_t width = 0;
  std::size_t height = 0;
  Bytes rgba;
};

// GIM, big-endian: nested blocks, the one of type 4 holds the picture. The
// PS3 theme tool writes 32-bit RGBA, rows padded to 16 bytes.
std::optional<Picture> read_gim(const Bytes& bytes) {
  const View gim{bytes.data(), bytes.size()};
  if (gim.size < 16 || std::memcmp(gim.data, ".GIM", 4) != 0) return std::nullopt;
  std::size_t at = 16;
  for (int guard = 0; guard < 64 && at + 16 <= gim.size; ++guard) {
    const std::uint32_t type = gim.u16(at);
    const std::uint32_t inner = gim.u32(at + 12);
    if (type == 2 || type == 3) {
      if (inner == 0) return std::nullopt;
      at += inner;
      continue;
    }
    if (type != 4) {
      const std::uint32_t size = gim.u32(at + 4);
      if (size == 0) return std::nullopt;
      at += size;
      continue;
    }
    const std::size_t image = at + inner;
    Picture out;
    out.width = gim.u16(image + 8);
    out.height = gim.u16(image + 10);
    if (gim.u16(image + 4) != 3 || gim.u16(image + 6) != 0 || out.width == 0 || out.height == 0 ||
        out.width > 2048 || out.height > 2048) {
      return std::nullopt;
    }
    const std::size_t row = out.width * 4;
    const std::size_t pitch = (row + 15) / 16 * 16;
    const View pixels = gim.part(image + gim.u32(image + 0x1C), pitch * out.height);
    if (pixels.size < pitch * (out.height - 1) + row) return std::nullopt;
    out.rgba.resize(row * out.height);
    for (std::size_t y = 0; y < out.height; ++y) {
      std::memcpy(out.rgba.data() + y * row, pixels.data + y * pitch, row);
    }
    return out;
  }
  return std::nullopt;
}

bool write_file(const std::string& path, const Bytes& bytes) {
  std::FILE* file = std::fopen(path.c_str(), "wb");
  if (file == nullptr) return false;
  const bool ok = std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
  return std::fclose(file) == 0 && ok;
}

void put32(Bytes& out, std::uint32_t v) {
  for (const int shift : {24, 16, 8, 0}) out.push_back(static_cast<std::uint8_t>(v >> shift));
}

// PNG with stored (uncompressed) data: quick to write, small enough for icons.
Bytes make_png(const Picture& picture) {
  static const std::array<std::uint32_t, 256> kTable = [] {
    std::array<std::uint32_t, 256> table{};
    for (std::uint32_t i = 0; i < 256; ++i) {
      std::uint32_t c = i;
      for (int bit = 0; bit < 8; ++bit) c = (c & 1) != 0 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
      table[i] = c;
    }
    return table;
  }();
  Bytes out{0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
  const auto chunk = [&](const char* type, const Bytes& body) {
    put32(out, static_cast<std::uint32_t>(body.size()));
    const std::size_t from = out.size();
    out.insert(out.end(), type, type + 4);
    out.insert(out.end(), body.begin(), body.end());
    std::uint32_t crc = kNone;
    for (std::size_t i = from; i < out.size(); ++i) crc = kTable[(crc ^ out[i]) & 255] ^ (crc >> 8);
    put32(out, ~crc);
  };
  Bytes head;
  put32(head, static_cast<std::uint32_t>(picture.width));
  put32(head, static_cast<std::uint32_t>(picture.height));
  for (const int v : {8, 6, 0, 0, 0}) head.push_back(static_cast<std::uint8_t>(v));
  chunk("IHDR", head);

  Bytes rows;
  const std::size_t row = picture.width * 4;
  rows.reserve((row + 1) * picture.height);
  for (std::size_t y = 0; y < picture.height; ++y) {
    rows.push_back(0);
    const auto from = picture.rgba.begin() + static_cast<std::ptrdiff_t>(y * row);
    rows.insert(rows.end(), from, from + static_cast<std::ptrdiff_t>(row));
  }
  Bytes body{0x78, 0x01};
  for (std::size_t at = 0; at < rows.size();) {
    const std::size_t length = std::min<std::size_t>(rows.size() - at, 65535);
    body.push_back(at + length == rows.size() ? 1 : 0);
    const auto word = static_cast<std::uint32_t>(length);
    for (const std::uint32_t v : {word, ~word}) {
      body.push_back(static_cast<std::uint8_t>(v));
      body.push_back(static_cast<std::uint8_t>(v >> 8));
    }
    const auto from = rows.begin() + static_cast<std::ptrdiff_t>(at);
    body.insert(body.end(), from, from + static_cast<std::ptrdiff_t>(length));
    at += length;
  }
  std::uint32_t a = 1;
  std::uint32_t b = 0;
  for (const std::uint8_t v : rows) {
    a = (a + v) % 65521;
    b = (b + a) % 65521;
  }
  put32(body, b << 16 | a);
  chunk("IDAT", body);
  chunk("IEND", {});
  return out;
}

// PlayStation ADPCM: blocks of 16 bytes hold 28 samples.
std::vector<std::int16_t> read_vag(const Bytes& bytes, std::uint32_t& rate) {
  static constexpr std::array<std::array<int, 2>, 5> kFilter{
      {{0, 0}, {60, 0}, {115, -52}, {98, -55}, {122, -60}}};
  const View vag{bytes.data(), bytes.size()};
  std::size_t at = 0;
  if (vag.size > 48 && std::memcmp(vag.data, "VAGp", 4) == 0) {
    rate = vag.u32(16);
    at = 48;
  }
  if (rate < 8000 || rate > 48000) rate = 44100;
  std::vector<std::int16_t> out;
  int one = 0;
  int two = 0;
  for (; at + 16 <= vag.size && out.size() < 48000 * 10; at += 16) {
    const std::uint8_t* block = vag.data + at;
    if (block[1] == 7) break;
    const int shift = std::min(block[0] & 15, 12);
    const auto& filter = kFilter[static_cast<std::size_t>(std::min(block[0] >> 4, 4))];
    for (int i = 0; i < 28; ++i) {
      const int nibble = i % 2 == 0 ? block[2 + i / 2] & 15 : block[2 + i / 2] >> 4;
      const int level = (nibble >= 8 ? nibble - 16 : nibble) * 4096 / (1 << shift);
      const int value = std::clamp(level + (one * filter[0] + two * filter[1]) / 64, -32768, 32767);
      out.push_back(static_cast<std::int16_t>(value));
      two = one;
      one = value;
    }
    if (block[1] == 1) break;
  }
  return out;
}

Bytes make_wav(const std::vector<std::int16_t>& left, const std::vector<std::int16_t>& right,
               std::uint32_t rate) {
  const std::size_t frames = right.empty() ? left.size() : std::min(left.size(), right.size());
  Bytes out;
  const auto put = [&](std::uint32_t v, int bytes) {
    for (int i = 0; i < bytes; ++i) out.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
  };
  const auto word = [&](const char* text) { out.insert(out.end(), text, text + 4); };
  const auto size = static_cast<std::uint32_t>(frames * 4);
  word("RIFF"); put(36 + size, 4); word("WAVE");
  word("fmt "); put(16, 4); put(1, 2); put(2, 2); put(rate, 4); put(rate * 4, 4); put(4, 2); put(16, 2);
  word("data"); put(size, 4);
  for (std::size_t i = 0; i < frames; ++i) {
    put(static_cast<std::uint16_t>(left[i]), 2);
    put(static_cast<std::uint16_t>(right.empty() ? left[i] : right[i]), 2);
  }
  return out;
}

// Which SwitchXMB icon every PS3 icon replaces (romfs/icons).
constexpr std::array<std::pair<const char*, const char*>, 23> kIcons{{
    {"icon_user", "categories/icon_category_users"},
    {"icon_setting", "categories/icon_category_settings"},
    {"icon_photo", "categories/icon_category_photo"},
    {"icon_music", "categories/icon_category_music"},
    {"icon_game", "categories/icon_category_game"},
    {"icon_network", "categories/icon_category_network"},
    {"icon_tv", "xmb/apps"},
    {"icon_poweroff", "items/icon_action_poweroff"},
    {"icon_newuser", "ps3/add"},
    {"icon_user", "ps3/menu_user"},
    {"icon_theme_setting", "xmb/palette"},
    {"icon_accessory", "xmb/controller"},
    {"icon_display_setting", "ps3/menu_brightness"},
    {"icon_sound_setting", "xmb/sound"},
    {"icon_datetime_setting", "xmb/clock"},
    {"icon_powersave_setting", "xmb/moon"},
    {"icon_network_setting", "xmb/globe"},
    {"icon_system_setting", "items/icon_switch_settings"},
    {"icon_setting_item", "ps3/menu_drivers"},
    {"icon_browser", "theme/icon_browser"},
    {"icon_video", "ps3/movies"},
    {"icon_music", "ps3/music"},
    {"icon_photo", "ps3/images"},
}};

constexpr std::array<std::pair<const char*, const char*>, 6> kSounds{{
    {"se_cursor", "up"},
    {"se_cursor", "down"},
    {"se_decide", "ok"},
    {"se_cancel", "cancel"},
    {"se_system_ok", "launch"},
    {"se_optionmenu", "notice"},
}};

Rgb average(const Picture& picture, float from, float to) {
  const auto first = static_cast<std::size_t>(from * static_cast<float>(picture.height));
  const auto last = static_cast<std::size_t>(to * static_cast<float>(picture.height));
  std::array<double, 3> sum{};
  double count = 0.0;
  for (std::size_t y = first; y < last; y += 2) {
    for (std::size_t x = 0; x < picture.width; x += 2) {
      for (std::size_t c = 0; c < 3; ++c) sum[c] += picture.rgba[(y * picture.width + x) * 4 + c];
      count += 255.0;
    }
  }
  Rgb out{};
  for (std::size_t c = 0; c < 3 && count > 0.0; ++c) out[c] = static_cast<float>(sum[c] / count);
  return out;
}

bool is_there(const std::string& path) {
  struct stat info{};
  return stat(path.c_str(), &info) == 0;
}

struct Found {
  std::string file;
  std::string folder;
};

std::vector<Found> unpacked_files() {
  std::vector<Found> out;
  DIR* dir = opendir(kThemeDir);
  if (dir == nullptr) return out;
  while (const dirent* entry = readdir(dir)) {
    const std::string name = entry->d_name;
    const std::size_t dot = name.rfind('.');
    if (dot == std::string::npos || dot == 0 || name.front() == '.') continue;
    std::string ext = name.substr(dot);
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; });
    if (ext != ".p3t") continue;
    const std::string folder =
        std::string(kThemeDir) + "/" + Library::clean_folder_name(name.substr(0, dot));
    if (!is_there(folder + "/theme.txt")) out.push_back({std::string(kThemeDir) + "/" + name, folder});
  }
  closedir(dir);
  return out;
}

}  // namespace

std::string import_p3t(const std::string& path, const std::string& folder) {
  Bytes bytes;
  {
    std::FILE* file = std::fopen(path.c_str(), "rb");
    if (file == nullptr) return "cannot open";
    std::fseek(file, 0, SEEK_END);
    const long size = std::ftell(file);
    std::fseek(file, 0, SEEK_SET);
    const bool fits = size > 0 && static_cast<std::size_t>(size) <= kMaxFile;
    if (fits) bytes.resize(static_cast<std::size_t>(size));
    const bool ok = fits && std::fread(bytes.data(), 1, bytes.size(), file) == bytes.size();
    std::fclose(file);
    if (!ok) return "cannot read";
  }
  Archive archive;
  if (!archive.open({bytes.data(), bytes.size()})) return "not a PS3 theme";
  const std::vector<Archive::Element> elements = archive.elements();

  mkdir(kThemeDir, 0777);
  mkdir(folder.c_str(), 0777);
  std::string name;
  std::string name_ru;
  std::string author;
  Rgb top{0.10f, 0.11f, 0.13f};
  Rgb bottom{0.42f, 0.44f, 0.48f};
  bool background = false;
  bool animated = false;
  int icons = 0;
  int sounds = 0;
  for (const Archive::Element& element : elements) {
    if (element.name == "info") {
      name = archive.text(element, "name");
      author = archive.text(element, "author");
      if (const auto preview = read_gim(archive.file(element, "preview"))) {
        top = average(*preview, 0.0f, 0.4f);
        bottom = average(*preview, 0.6f, 1.0f);
        if (!write_file(folder + "/preview.png", make_png(*preview))) return "cannot write";
      }
    } else if (element.name == "localizedinfo") {
      if (archive.text(element, "locale") == "ru") name_ru = archive.text(element, "name");
    } else if (element.name == "bgimage") {
      animated = animated || archive.attribute(element, "anim") != 0;
      for (const char* size : {"hd", "sd"}) {
        if (background) break;
        const Bytes picture = archive.file(element, size);
        if (picture.size() < 4) continue;
        const bool png = picture[0] == 0x89 && picture[1] == 'P';
        if (!png && (picture[0] != 0xFF || picture[1] != 0xD8)) continue;
        background = write_file(folder + (png ? "/background.png" : "/background.jpg"), picture);
        if (!background) return "cannot write";
      }
    } else if (element.name == "icon") {
      const std::string id = archive.text(element, "id");
      std::optional<Picture> picture;
      for (const auto& [from, to] : kIcons) {
        if (id != from) continue;
        if (!picture) picture = read_gim(archive.file(element, "src"));
        if (!picture) break;
        const std::string target = folder + "/icons/" + to + ".png";
        mkdir((folder + "/icons").c_str(), 0777);
        mkdir(target.substr(0, target.rfind('/')).c_str(), 0777);
        if (!write_file(target, make_png(*picture))) return "cannot write";
        ++icons;
      }
    } else if (element.name == "se") {
      const std::string id = archive.text(element, "id");
      for (const auto& [from, to] : kSounds) {
        if (id != from) continue;
        std::uint32_t rate = 0;
        Bytes one = archive.file(element, "left");
        if (one.empty()) one = archive.file(element, "src");
        const std::vector<std::int16_t> left = read_vag(one, rate);
        const std::vector<std::int16_t> right = read_vag(archive.file(element, "right"), rate);
        if (left.empty()) break;
        mkdir((folder + "/sounds").c_str(), 0777);
        if (!write_file(folder + "/sounds/" + to + ".wav", make_wav(left, right, rate))) {
          return "cannot write";
        }
        ++sounds;
      }
    }
  }
  if (name.empty()) name = folder.substr(folder.rfind('/') + 1);

  // theme.txt is written last: a folder without it counts as unfinished.
  std::FILE* file = std::fopen((folder + "/theme.txt").c_str(), "w");
  if (file == nullptr) return "cannot write";
  const auto hex = [&](const char* key, Rgb c, float light) {
    for (float& v : c) v = std::clamp(v * light, 0.0f, 1.0f);
    std::fprintf(file, "%s=#%02x%02x%02x\n", key, static_cast<unsigned>(std::lround(c[0] * 255.0f)),
                 static_cast<unsigned>(std::lround(c[1] * 255.0f)),
                 static_cast<unsigned>(std::lround(c[2] * 255.0f)));
  };
  std::fprintf(file, "name=%s\n", name.c_str());
  if (!name_ru.empty()) std::fprintf(file, "name_ru=%s\n", name_ru.c_str());
  if (!author.empty()) std::fprintf(file, "author=%s\n", author.c_str());
  std::fprintf(file, "source=ps3\n");
  hex("top", top, 0.5f);
  hex("bottom", bottom, 0.9f);
  // Pictures of PS3 themes are shown without the wave, as the PS3 does.
  std::fprintf(file, "waves=%s\nsparks=%d\nstatus=frame\n", background ? "none" : "ribbon",
               background ? 0 : 1);
  if (icons > 0) std::fprintf(file, "icons=color\n");
  if (animated && !background) std::fprintf(file, "# the animated PS3 scene is not supported\n");
  if (std::fclose(file) != 0) return "cannot write";
  log_line("[theme] %s: background %s, %d icons, %d sounds%s", path.c_str(),
           background ? "yes" : "no", icons, sounds, animated ? ", animated scene skipped" : "");
  return {};
}

bool new_p3t_files() { return !unpacked_files().empty(); }

P3tImport import_new_p3t() {
  P3tImport out;
  for (const Found& found : unpacked_files()) {
    const std::string problem = import_p3t(found.file, found.folder);
    if (problem.empty()) {
      ++out.added;
      continue;
    }
    log_line("[theme] %s: %s", found.file.c_str(), problem.c_str());
    out.problem = found.file.substr(found.file.rfind('/') + 1) + ": " + problem;
  }
  return out;
}

}  // namespace xmb
