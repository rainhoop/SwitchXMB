#include "launcher/p3t.hpp"

#include "launcher/library.hpp"
#include "launcher/scene.hpp"
#include "launcher/theme.hpp"
#include "image_file.hpp"
#include "log.hpp"
#include "paths.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <new>
#include <optional>
#include <string_view>
#include <sys/stat.h>
#include <utility>
#include <vector>

#include <zlib.h>

extern "C" {
#include "puff.h"
}

namespace xmb {
namespace {

using Bytes = std::vector<std::uint8_t>;
constexpr std::uint32_t kNone = 0xFFFFFFFFu;
constexpr std::size_t kMaxFile = 64u << 20;
constexpr std::size_t kMaxTable = 8u << 20;
constexpr std::size_t kMaxPart = 16u << 20;
constexpr std::size_t kMaxScene = 160u << 20;  // unpacked, on the card
constexpr std::size_t kMaxPictures = 40u << 20;  // of a 3D scene, in memory
constexpr std::size_t kMaxMoving = 48u << 20;  // on the card
// Raised when the importer learns something, so old folders are redone.
constexpr const char* kImportMark = "import=4";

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
  [[nodiscard]] float f32(std::size_t at) const {
    const std::uint32_t bits = u32(at);
    float out = 0.0f;
    std::memcpy(&out, &bits, sizeof(out));
    return std::isfinite(out) ? out : 0.0f;
  }
  // For compiled scripts, which are little-endian.
  [[nodiscard]] std::uint32_t le32(std::size_t at) const {
    const std::uint32_t v = u32(at);
    return v >> 24 | (v >> 8 & 0xFF00u) | (v << 8 & 0xFF0000u) | v << 24;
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

// A zlib stream; "" when it is damaged or larger than `limit`.
Bytes unpack(View raw, std::size_t limit) {
  if (raw.size <= 6) return {};
  unsigned long size = 0;
  unsigned long source = static_cast<unsigned long>(raw.size - 2);
  if (puff(nullptr, &size, raw.data + 2, &source) != 0 || size == 0 || size > limit) return {};
  Bytes out(size);
  source = static_cast<unsigned long>(raw.size - 2);
  if (puff(out.data(), &size, raw.data + 2, &source) != 0) return {};
  return out;
}

// A file on the card. Themes unpack to a hundred megabytes, so only the part
// that is looked at is in memory.
class OnCard {
 public:
  OnCard() = default;
  ~OnCard() { close(); }
  OnCard(const OnCard&) = delete;
  OnCard& operator=(const OnCard&) = delete;

  bool open(const std::string& path, std::size_t most) {
    close();
    file_ = std::fopen(path.c_str(), "rb");
    if (file_ == nullptr) return false;
    std::fseek(file_, 0, SEEK_END);
    const long size = std::ftell(file_);
    size_ = size > 0 && static_cast<std::size_t>(size) <= most ? static_cast<std::size_t>(size) : 0;
    return size_ > 0;
  }
  void close() {
    if (file_ != nullptr) std::fclose(file_);
    file_ = nullptr;
    size_ = 0;
  }
  [[nodiscard]] std::size_t size() const { return size_; }
  // As much of the wanted part as there is.
  [[nodiscard]] Bytes read(std::size_t at, std::size_t length, std::size_t most) const {
    if (at >= size_) return {};
    Bytes out(std::min({length, size_ - at, most}));
    if (std::fseek(file_, static_cast<long>(at), SEEK_SET) != 0 ||
        std::fread(out.data(), 1, out.size(), file_) != out.size()) {
      return {};
    }
    return out;
  }
  // Writes a part to another file, unpacked when it is a zlib stream.
  bool spread(std::size_t at, std::size_t length, bool packed, const std::string& path, std::size_t most) const {
    if (at >= size_ || std::fseek(file_, static_cast<long>(at), SEEK_SET) != 0) return false;
    length = std::min(length, size_ - at);
    std::FILE* to = std::fopen(path.c_str(), "wb");
    if (to == nullptr) return false;
    constexpr std::size_t kStep = 128u << 10;
    Bytes in(kStep);
    Bytes out(packed ? kStep : 0);
    z_stream stream{};
    bool good = !packed || inflateInit(&stream) == Z_OK;
    bool end = false;
    std::size_t written = 0;
    while (good && length > 0 && !end) {
      const std::size_t part = std::min(length, in.size());
      good = std::fread(in.data(), 1, part, file_) == part;
      length -= part;
      if (!packed) {
        good = good && std::fwrite(in.data(), 1, part, to) == part;
        written += part;
        continue;
      }
      stream.next_in = in.data();
      stream.avail_in = static_cast<uInt>(part);
      while (good && !end && (stream.avail_in > 0 || stream.avail_out == 0)) {
        stream.next_out = out.data();
        stream.avail_out = static_cast<uInt>(out.size());
        const int result = inflate(&stream, Z_NO_FLUSH);
        if (result == Z_BUF_ERROR) break;
        good = result == Z_OK || result == Z_STREAM_END;
        end = result == Z_STREAM_END;
        const std::size_t made = out.size() - stream.avail_out;
        written += made;
        const bool kept = written <= most && std::fwrite(out.data(), 1, made, to) == made;
        good = good && kept;
      }
    }
    if (packed) inflateEnd(&stream);
    // A wrong checksum at the end does not matter: everything is there by then.
    const bool closed = std::fclose(to) == 0;
    return closed && written > 0 && (good || (packed && stream.avail_in <= 4 && length == 0));
  }

 private:
  std::FILE* file_ = nullptr;
  std::size_t size_ = 0;
};

// The file is a header, a tree of named elements, tables of ids, strings and
// numbers, and the packed files themselves. All numbers are big-endian.
struct Archive {
  OnCard card;
  Bytes tables[4];
  View tree, ids, strings, floats;
  std::size_t files_at = 0;
  std::size_t files_size = 0;

  struct Element {
    std::size_t at = 0;
    std::string name;
  };

  // "" or what is wrong.
  std::string open(const std::string& path, std::size_t most, const char* magic) {
    if (!card.open(path, most)) return "cannot read";
    const Bytes head = card.read(0, 0x40, 0x40);
    const View h{head.data(), head.size()};
    if (h.size < 0x40 || std::memcmp(h.data, magic, 4) != 0) return "wrong kind of file";
    constexpr std::array<std::size_t, 4> kPlaces{0x08, 0x10, 0x18, 0x28};
    const std::array<View*, 4> views{&tree, &ids, &strings, &floats};
    for (std::size_t i = 0; i < kPlaces.size(); ++i) {
      tables[i] = card.read(h.u32(kPlaces[i]), h.u32(kPlaces[i] + 4), kMaxTable);
      *views[i] = {tables[i].data(), tables[i].size()};
    }
    files_at = h.u32(0x30);
    files_size = files_at < card.size() ? std::min<std::size_t>(h.u32(0x34), card.size() - files_at) : 0;
    return tree.size >= 28 ? "" : "damaged";
  }

  // Where the file of an attribute lies: {0, 0} = there is none.
  [[nodiscard]] std::pair<std::size_t, std::size_t> place(const Element& element, std::string_view name) const {
    const std::size_t at = attribute(element, name);
    if (at == 0 || tree.u32(at) != 6 || tree.u32(at + 4) >= files_size) return {0, 0};
    const std::size_t from = tree.u32(at + 4);
    return {files_at + from, std::min<std::size_t>(tree.u32(at + 8), files_size - from)};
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
  [[nodiscard]] int number(const Element& element, std::string_view name, int fallback) const {
    const std::size_t at = attribute(element, name);
    return at != 0 && tree.u32(at) == 1 ? static_cast<int>(tree.u32(at + 4)) : fallback;
  }
  [[nodiscard]] float real(const Element& element, std::string_view name, float fallback) const {
    const std::size_t at = attribute(element, name);
    if (at == 0) return fallback;
    if (tree.u32(at) == 1) return static_cast<float>(static_cast<std::int32_t>(tree.u32(at + 4)));
    return tree.u32(at) == 2 ? tree.f32(at + 4) : fallback;
  }
  void reals(const Element& element, std::string_view name, Four& out) const {
    const std::size_t at = attribute(element, name);
    if (at == 0 || tree.u32(at) != 5) return;
    const std::size_t count = std::min<std::size_t>(tree.u32(at + 8), out.size());
    for (std::size_t i = 0; i < count; ++i) out[i] = floats.f32((tree.u32(at + 4) + i) * 4);
  }
  // Pictures and sounds are zlib streams, photos are stored as they are.
  [[nodiscard]] Bytes file(const Element& element, std::string_view name) const {
    const auto [at, size] = place(element, name);
    Bytes raw = card.read(at, size, kMaxPart);
    const View view{raw.data(), raw.size()};
    if (is_packed(view)) {
      if (Bytes out = unpack(view, kMaxPart); !out.empty()) return out;
    }
    return raw;
  }
  static bool is_packed(View raw) { return raw.size > 6 && (raw.data[0] & 0x0F) == 8 && raw.u16(0) % 31 == 0; }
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

bool write_picture(const std::string& path, const Picture& picture) {
  return write_png(path, static_cast<int>(picture.width), static_cast<int>(picture.height), picture.rgba.data());
}

// ---- the scene of a dynamic theme
//
// A RAF file is the same kind of tree: actors (a model with a material),
// materials, textures and a compiled script. Most dynamic themes made from a
// video are a pack of pictures on one flat model, switched by the script.
// Those are turned into a MovingPicture, real 3D into a file of scene.hpp.

int block_size(int format) { return format == 1 ? 8 : 16; }

struct Frame {
  int width = 0;
  int height = 0;
  int format = -1;
  std::size_t pitch = 0;  // bytes between rows of blocks (or pixels), 0 = swizzled
  std::size_t at = 0;     // where its pixels lie in its file
  std::size_t length = 0;
  int file = -1;
  View pixels;            // once they are read
};

// `file` is the beginning of a file of `whole` bytes.
Frame read_gtf(View file, std::size_t whole, int smallest) {
  Frame out;
  if (file.size < 48 || file.data[27] != 0) return out;
  const int kind = file.data[24] & ~0x60;
  const bool linear = (file.data[24] & 0x20) != 0;
  out.width = static_cast<int>(file.u16(32));
  out.height = static_cast<int>(file.u16(34));
  if (out.width < smallest || out.height < smallest || out.width > 2048 || out.height > 2048) return out;
  const int format = kind == 0x86 ? 1 : kind == 0x87 ? 3 : kind == 0x88 ? 5 : kind == 0x85 ? 0 : -1;
  if (format < 0) return out;
  const auto w = static_cast<std::size_t>(out.width);
  const auto h = static_cast<std::size_t>(out.height);
  const std::size_t tight = format == 0 ? w * 4 : (w + 3) / 4 * static_cast<std::size_t>(block_size(format));
  const std::size_t rows = format == 0 ? h : (h + 3) / 4;
  out.pitch = linear && file.u32(40) >= tight ? file.u32(40) : format == 0 && !linear ? 0 : tight;
  out.at = file.u32(16);
  out.length = out.at < whole ? std::min<std::size_t>(file.u32(20), whole - out.at) : 0;
  const std::size_t need = out.pitch == 0 ? tight * rows : out.pitch * (rows - 1) + tight;
  if (out.length >= need) out.format = format;
  return out;
}

// Rows without gaps; RGBA is put in order (the PS3 keeps ARGB).
void copy_frame(const Frame& frame, std::uint8_t* to) {
  const auto w = static_cast<std::size_t>(frame.width);
  const auto h = static_cast<std::size_t>(frame.height);
  if (frame.format != 0) {
    const std::size_t tight = (w + 3) / 4 * static_cast<std::size_t>(block_size(frame.format));
    for (std::size_t y = 0; y < (h + 3) / 4; ++y) {
      std::memcpy(to + y * tight, frame.pixels.data + y * frame.pitch, tight);
    }
    return;
  }
  const auto spread = [&](std::size_t x, std::size_t y) {  // Morton order
    std::size_t out = 0;
    int shift = 0;
    for (std::size_t bit = 1; bit < std::max(w, h); bit <<= 1) {
      if (bit < w) out |= ((x & bit) != 0 ? std::size_t{1} : 0) << shift++;
      if (bit < h) out |= ((y & bit) != 0 ? std::size_t{1} : 0) << shift++;
    }
    return out * 4;
  };
  for (std::size_t y = 0; y < h; ++y) {
    for (std::size_t x = 0; x < w; ++x) {
      const std::size_t at = frame.pitch == 0 ? spread(x, y) : y * frame.pitch + x * 4;
      if (at + 4 > frame.pixels.size) continue;
      const std::uint8_t* from = frame.pixels.data + at;
      std::uint8_t* px = to + (y * w + x) * 4;
      px[0] = from[1];
      px[1] = from[2];
      px[2] = from[3];
      px[3] = from[0];
    }
  }
}

// The still shown until the pictures are loaded. Transparency is dropped.
Picture decode(int width, int height, int format, const std::uint8_t* data) {
  Picture out;
  out.width = static_cast<std::size_t>(width);
  out.height = static_cast<std::size_t>(height);
  out.rgba.assign(out.width * out.height * 4, 255);
  if (format == 0) {
    for (std::size_t i = 0; i < out.rgba.size(); ++i) out.rgba[i] = i % 4 == 3 ? 255 : data[i];
    return out;
  }
  const auto block = static_cast<std::size_t>(block_size(format));
  for (std::size_t by = 0; by < (out.height + 3) / 4; ++by) {
    for (std::size_t bx = 0; bx < (out.width + 3) / 4; ++bx) {
      const std::uint8_t* b = data + (by * ((out.width + 3) / 4) + bx) * block + (block - 8);
      const int first = b[0] | b[1] << 8;
      const int second = b[2] | b[3] << 8;
      std::array<std::array<int, 3>, 4> colour{};
      const auto expand = [](int v) {
        return std::array<int, 3>{(v >> 11 & 31) * 255 / 31, (v >> 5 & 63) * 255 / 63, (v & 31) * 255 / 31};
      };
      colour[0] = expand(first);
      colour[1] = expand(second);
      const bool four = format != 1 || first > second;
      for (std::size_t c = 0; c < 3; ++c) {
        const int p = colour[0][c];
        const int q = colour[1][c];
        colour[2][c] = four ? (2 * p + q) / 3 : (p + q) / 2;
        colour[3][c] = four ? (p + 2 * q) / 3 : 0;
      }
      for (std::size_t i = 0; i < 16; ++i) {
        const std::size_t x = bx * 4 + i % 4;
        const std::size_t y = by * 4 + i / 4;
        if (x >= out.width || y >= out.height) continue;
        const auto pick = static_cast<std::size_t>(b[4 + i / 4] >> (2 * (i % 4)) & 3);
        for (std::size_t c = 0; c < 3; ++c) {
          out.rgba[(y * out.width + x) * 4 + c] = static_cast<std::uint8_t>(colour[pick][c]);
        }
      }
    }
  }
  return out;
}

// Finds "name = number" in the compiled script (VSMX): the name is pushed by
// its index and followed by the constant. Nothing is run. < 0 = not there.
float script_number(View script, std::string_view name) {
  if (script.size < 52 || std::memcmp(script.data, "VSMX", 4) != 0) return -1.0f;
  const View code = script.part(script.le32(8), script.le32(12));
  const View names = script.part(script.le32(40), script.le32(44));
  std::uint32_t index = 0;
  bool known = false;
  for (std::size_t at = 0; at < names.size && !known; ++index) {
    const std::string entry = names.text(at);
    known = entry == name;
    at += entry.size() + 1;
  }
  if (!known) return -1.0f;
  --index;
  for (std::size_t at = 0; at + 16 <= code.size; at += 8) {
    if ((code.le32(at) & 0xFF) != 0x2E || code.le32(at + 4) != index) continue;
    const std::uint32_t kind = code.le32(at + 8) & 0xFF;
    const std::uint32_t bits = code.le32(at + 12);
    float value = -1.0f;
    if (kind == 0x26) {
      value = static_cast<float>(bits);
    } else if (kind == 0x27) {
      std::memcpy(&value, &bits, sizeof(value));
    } else {
      continue;
    }
    return value >= 0.0f && value < 3600.0f ? value : -1.0f;
  }
  return -1.0f;
}

void put_le(std::FILE* file, int value) {
  for (int i = 0; i < 4; ++i) std::fputc(value >> (8 * i) & 255, file);
}

// A 3D scene stands in front of a painted backdrop: the picture that covers the
// most and hides what is behind it. Empty when there is none.
template <typename Read>
Frame backdrop(const std::vector<Frame>& pictures, Read read) {
  Frame best;
  for (Frame one : pictures) {
    const float aspect = static_cast<float>(one.width) / static_cast<float>(std::max(one.height, 1));
    if (one.format < 0 || one.width < 1024 || one.height < 512 || aspect < 0.95f || aspect > 2.5f) continue;
    if (one.width * one.height <= best.width * best.height) continue;
    Bytes data(MovingPicture{.width = one.width, .height = one.height, .format = one.format}.frame_size());
    const Bytes held = read(one);
    if (held.empty()) continue;
    copy_frame(one, data.data());
    const std::size_t step = one.format == 0 ? 4 : static_cast<std::size_t>(block_size(one.format));
    double solid = 0.0;
    std::size_t count = 0;
    for (std::size_t at = 0; at + step <= data.size(); at += step, ++count) {
      if (one.format == 0) solid += data[at + 3] / 255.0;
      if (one.format == 1) solid += 1.0;
      if (one.format == 3) solid += (data[at] >> 4) / 15.0;
      if (one.format == 5) solid += std::max(data[at], data[at + 1]) / 255.0;
    }
    if (solid < 0.6 * static_cast<double>(count)) continue;
    best = one;
    best.pixels = {};
  }
  return best;
}

// Backdrops are often stored square and stretched over the screen.
Picture to_screen(Picture in) {
  if (in.width * 10 >= in.height * 15 && in.width * 10 <= in.height * 20) return in;
  Picture out;
  out.width = 1280;
  out.height = 720;
  out.rgba.resize(out.width * out.height * 4);
  for (std::size_t y = 0; y < out.height; ++y) {
    for (std::size_t x = 0; x < out.width; ++x) {
      const std::size_t from = (y * in.height / out.height * in.width + x * in.width / out.width) * 4;
      std::memcpy(out.rgba.data() + (y * out.width + x) * 4, in.rgba.data() + from, 4);
    }
  }
  return out;
}

// Runs the script once on a copy of the actors: "" or why it stops.
std::string check_script(const SceneData& scene) {
  SceneData copy;
  copy.actors = scene.actors;
  copy.camera = scene.camera;
  copy.light = scene.light;
  copy.script = scene.script;
  SceneScript script;
  (void)script.start(copy);
  for (int i = 0; i < 60; ++i) script.update(1.0 / 30.0);
  return script.problem();
}

// Collects the models, pictures and places of a real scene. "" or what is
// missing. Animated skeletons stand in the pose of the model.
template <typename Elements, typename Links, typename Look, typename Pixels, typename Content>
std::string build_scene(const Archive& scene, const Elements& elements, const Links& materials, const Links& textures,
                        Look picture, Pixels pixels, Content content, int script, SceneData& out) {
  std::vector<std::string> model_names;
  std::vector<std::pair<std::string, std::string>> effects;  // material -> how it is drawn
  std::vector<int> geometry;
  std::vector<std::pair<int, bool>> repeats;  // file -> tiled
  for (const Archive::Element& e : elements) {
    if (e.name == "model") model_names.push_back(scene.text(e, "id"));
    if (e.name == "geometry" && model_names.size() == geometry.size() + 1) geometry.push_back(scene.number(e, "fileindex", -1));
    if (e.name == "material") effects.emplace_back(scene.text(e, "id"), scene.text(e, "effect"));
    if (e.name == "texture") {
      repeats.emplace_back(scene.number(e, "fileindex", -1), scene.number(e, "wrap_s", 1) == 1 || scene.number(e, "wrap_t", 1) == 1);
    }
    if (e.name == "camera" && out.camera.id.empty()) {
      SceneCamera& c = out.camera;
      c.id = scene.text(e, "id");
      scene.reals(e, "position", c.position);
      scene.reals(e, "direction", c.direction);
      scene.reals(e, "up", c.up);
      c.angle = scene.real(e, "yfov", c.angle);
      c.height = scene.number(e, "type", 0) == 1 ? scene.real(e, "ymag", 0.0f) : 0.0f;
      c.near_plane = scene.real(e, "znear", c.near_plane);
      c.far_plane = scene.real(e, "zfar", c.far_plane);
    }
    if (e.name == "light" && !out.light.on && scene.number(e, "type", 0) == 0) {
      out.light.on = true;
      scene.reals(e, "color", out.light.color);
      scene.reals(e, "position", out.light.position);
      Four fading{1.0f, 0.0f, 0.0f, 0.0f};
      scene.reals(e, "attenuation", fading);
      out.light.fading = std::max(fading[0], 0.01f);
    }
  }
  if (out.camera.id.empty()) return "no camera";
  geometry.resize(model_names.size(), -1);
  std::vector<int> model_of(model_names.size(), -1);
  std::vector<std::pair<int, int>> picture_of;  // file -> place in out.pictures
  (void)textures;
  std::size_t bytes = 0;
  std::size_t corners = 0;
  for (const Archive::Element& e : elements) {
    if (e.name != "actor") continue;
    SceneActor actor;
    actor.id = scene.text(e, "id");
    const auto found = std::find(model_names.begin(), model_names.end(), scene.text(e, "model"));
    const std::string material = scene.text(e, "material");
    if (found == model_names.end()) continue;
    const auto m = static_cast<std::size_t>(found - model_names.begin());
    if (model_of[m] < 0) {
      const Bytes file = content(geometry[m]);
      const std::size_t first = out.meshes.size();
      if (!read_edge_model(file.data(), file.size(), out.meshes)) return "model " + model_names[m] + " not readable";
      std::vector<int> parts;
      for (std::size_t i = first; i < out.meshes.size(); ++i) {
        parts.push_back(static_cast<int>(i));
        corners += out.meshes[i].vertices.size();
      }
      model_of[m] = static_cast<int>(out.models.size());
      out.models.push_back(std::move(parts));
      if (corners > 400'000) return "too many corners";
    }
    actor.model = model_of[m];
    const auto link = std::find_if(materials.begin(), materials.end(), [&](const auto& one) { return one.first == material; });
    const int file = link != materials.end() ? link->second : -1;
    const auto known = std::find_if(picture_of.begin(), picture_of.end(), [&](const auto& one) { return one.first == file; });
    if (known != picture_of.end()) {
      actor.picture = known->second;
    } else if (file >= 0) {
      Frame frame = picture(file, 4);
      if (frame.format < 0) return "a picture of an unknown kind";
      ScenePicture one{.width = frame.width, .height = frame.height, .format = frame.format, .repeat = true, .data = {}};
      const auto tiled = std::find_if(repeats.begin(), repeats.end(), [&](const auto& r) { return r.first == file; });
      one.repeat = tiled == repeats.end() || tiled->second;
      one.data.resize(MovingPicture{.width = frame.width, .height = frame.height, .format = frame.format}.frame_size());
      bytes += one.data.size();
      if (bytes > kMaxPictures) return "too many pictures";
      const Bytes held = pixels(frame);
      if (held.empty()) return "a picture cannot be read";
      copy_frame(frame, one.data.data());
      actor.picture = static_cast<int>(out.pictures.size());
      picture_of.emplace_back(file, actor.picture);
      out.pictures.push_back(std::move(one));
    }
    const auto effect = std::find_if(effects.begin(), effects.end(), [&](const auto& one) { return one.first == material; });
    const std::string how = effect != effects.end() ? effect->second : std::string{};
    actor.lit = how.find("lighting") != how.npos;
    actor.see_through = how.find("alpha_0") == how.npos;
    actor.writes_depth = how.find("depth_0") == how.npos;
    scene.reals(e, "position", actor.position);
    scene.reals(e, "rotation", actor.rotation);
    scene.reals(e, "scale", actor.scale);
    scene.reals(e, "color", actor.color);
    scene.reals(e, "uv_offset", actor.uv_offset);
    scene.reals(e, "uv_scale", actor.uv_scale);
    out.actors.push_back(std::move(actor));
    if (out.actors.size() > 2000) return "too many actors";
  }
  if (out.actors.empty()) return "nothing in it";
  out.script = content(script);
  return {};
}

// Puts the unpacked scene beside the theme.
bool unpack_scene(const Archive& theme, const Archive::Element& element, const std::string& to) {
  const auto [at, size] = theme.place(element, "anim");
  Bytes head = theme.card.read(at, 16, 16);
  if (head.size() < 16) return false;
  const auto is_raf = [](const Bytes& bytes) { return bytes.size() >= 16 && std::memcmp(bytes.data(), "_RAF", 4) == 0; };
  if (is_raf(head)) return theme.card.spread(at + 8, size - 8, true, to, kMaxScene);
  if (!Archive::is_packed({head.data(), head.size()})) return theme.card.spread(at, size, false, to, kMaxScene);
  // packed twice
  const std::string between = to + "2";
  bool good = theme.card.spread(at, size, true, between, kMaxScene);
  {
    OnCard inner;
    good = good && inner.open(between, kMaxScene);
    const bool again = good && is_raf(inner.read(0, 16, 16));
    good = good && inner.spread(again ? 8 : 0, inner.size(), again, to, kMaxScene);
  }
  std::remove(between.c_str());
  return good;
}

// Writes background.anim or background.scene, and a still as background.png.
// `spare` is the still when the scene has no picture for it. Returns "" or why
// the scene cannot be shown.
std::string import_scene(const std::string& unpacked, const std::string& folder, const Picture* spare) {
  Archive scene;
  if (const std::string problem = scene.open(unpacked, kMaxScene, "RAFO"); !problem.empty()) {
    return "scene not readable: " + problem;
  }
  const std::vector<Archive::Element> elements = scene.elements();
  using Links = std::vector<std::pair<std::string, int>>;
  const auto named = [](const Links& list, const std::string& id) {
    const auto found = std::find_if(list.begin(), list.end(), [&](const auto& e) { return e.first == id; });
    return found != list.end() ? found->second : -1;
  };
  Links materials;  // id -> file of its first texture
  Links textures;   // id -> file
  std::vector<const Archive::Element*> files;
  std::vector<std::pair<std::string, std::string>> uses;  // material -> texture id
  struct Actor {
    std::string model, material;
  };
  std::vector<Actor> actors;
  int script = -1;
  std::string material;
  for (const Archive::Element& e : elements) {
    if (e.name == "actor") actors.push_back({scene.text(e, "model"), scene.text(e, "material")});
    if (e.name == "script") script = scene.number(e, "fileindex", -1);
    if (e.name == "material") material = scene.text(e, "id");
    if (e.name == "_texture") uses.emplace_back(material, scene.text(e, "texref"));
    if (e.name == "texture") textures.emplace_back(scene.text(e, "id"), scene.number(e, "fileindex", -1));
    if (e.name == "file") files.push_back(&e);
  }
  for (const auto& [id, texture] : uses) {
    if (named(materials, id) < 0) materials.emplace_back(id, named(textures, texture));
  }
  const auto place = [&](int index) -> std::pair<std::size_t, std::size_t> {
    if (index < 0 || index >= static_cast<int>(files.size())) return {0, 0};
    return scene.place(*files[static_cast<std::size_t>(index)], "src");
  };
  const auto content = [&](int index) {
    const auto [at, size] = place(index);
    return scene.card.read(at, size, kMaxPart);
  };
  const auto picture = [&](int index, int smallest = 16) {  // without its pixels
    const auto [at, size] = place(index);
    const Bytes head = scene.card.read(at, 64, 64);
    Frame out = read_gtf({head.data(), head.size()}, size, smallest);
    out.file = index;
    return out;
  };
  const auto pixels = [&](Frame& frame) {  // the result has to outlive the use of the frame
    Bytes out = scene.card.read(place(frame.file).first + frame.at, frame.length, kMaxPart);
    if (out.size() != frame.length) out.clear();
    frame.pixels = {out.data(), out.size()};
    return out;
  };
  // The model most actors share carries the pictures.
  std::string model;
  std::ptrdiff_t most = 0;
  for (const Actor& actor : actors) {
    const auto same = std::count_if(actors.begin(), actors.end(),
                                    [&](const Actor& a) { return a.model == actor.model; });
    if (same > most) {
      most = same;
      model = actor.model;
    }
    if (most * 2 > static_cast<std::ptrdiff_t>(actors.size())) break;
  }
  std::vector<Frame> frames;
  for (const Actor& actor : actors) {
    if (actor.model != model) continue;
    const Frame frame = picture(named(materials, actor.material));
    if (frame.format < 0 || frame.width < 256 || frame.height < 128) continue;
    if (!frames.empty() && (frame.width != frames[0].width || frame.height != frames[0].height ||
                            frame.format != frames[0].format)) {
      continue;
    }
    frames.push_back(frame);
  }
  std::remove((folder + kMovingFile).c_str());  // of an earlier import
  std::remove((folder + kSceneFile).c_str());
  const bool flip_book = !frames.empty() && frames.size() * 10 >= actors.size() * 6;
  // A few slides with a moving camera are a small scene as well.
  if (!flip_book || frames.size() <= 12) {
    SceneData data;
    std::string problem = build_scene(scene, elements, materials, textures, picture, pixels, content, script, data);
    if (problem.empty() && !write_scene(folder + kSceneFile, data)) problem = "cannot write";
    if (problem.empty()) {
      const std::string script_problem = check_script(data);
      log_line("[theme] 3D scene: %zu actors, %zu models, %zu pictures%s%s", data.actors.size(), data.models.size(),
               data.pictures.size(), script_problem.empty() ? "" : ", script: ", script_problem.c_str());
    } else {
      log_line("[theme] 3D scene stands still: %s", problem.c_str());
    }
    if (!flip_book) {
      data = {};
      std::vector<Frame> all;
      for (const auto& [id, file] : textures) all.push_back(picture(file));
      Frame still = backdrop(all, pixels);
      Picture shown;
      if (still.format >= 0) {
        Bytes tight(MovingPicture{.width = still.width, .height = still.height, .format = still.format}.frame_size());
        const Bytes held = pixels(still);
        if (held.empty()) return "cannot read";
        copy_frame(still, tight.data());
        shown = to_screen(decode(still.width, still.height, still.format, tight.data()));
      } else if (problem.empty() && spare != nullptr) {
        shown = to_screen(*spare);
      } else {
        return "3D scene without a backdrop";
      }
      return write_picture(folder + "/background.png", shown) ? "" : "cannot write";
    }
    if (problem.empty()) {
      Bytes tight(MovingPicture{.width = frames[0].width, .height = frames[0].height, .format = frames[0].format}.frame_size());
      const Bytes held = pixels(frames[0]);
      if (held.empty()) return "cannot read";
      copy_frame(frames[0], tight.data());
      return write_picture(folder + "/background.png", decode(frames[0].width, frames[0].height, frames[0].format, tight.data()))
                 ? ""
                 : "cannot write";
    }
  }

  MovingPicture moving;
  moving.width = frames[0].width;
  moving.height = frames[0].height;
  moving.format = frames[0].format;
  const std::size_t size = moving.frame_size();
  const Bytes script_file = content(script);
  const View code{script_file.data(), script_file.size()};
  const bool slides = frames.size() <= 12;
  float seconds = script_number(code, "duration");
  float fade = script_number(code, "switch_time");
  if (seconds <= 0.0f) seconds = slides ? 6.0f : 0.1f;
  if (fade < 0.0f) fade = slides ? 1.0f : 0.0f;
  std::size_t step = 1;  // a very long film loses every second picture
  while (size * ((frames.size() + step - 1) / step) > kMaxMoving) step *= 2;
  moving.frames = static_cast<int>((frames.size() + step - 1) / step);
  moving.frame_ms = static_cast<int>(std::clamp(seconds * 1000.0f, 16.0f, 120000.0f)) * static_cast<int>(step);
  moving.fade_ms =
      static_cast<int>(std::clamp(fade * 1000.0f, 0.0f, static_cast<float>(moving.frame_ms) * 0.5f));

  Bytes one(size);
  Bytes held = pixels(frames[0]);
  if (held.empty()) return "cannot read";
  copy_frame(frames[0], one.data());
  if (!write_picture(folder + "/background.png", decode(moving.width, moving.height, moving.format, one.data()))) {
    return "cannot write";
  }
  if (moving.frames < 2) return {};
  const std::string path = folder + kMovingFile;
  std::FILE* file = std::fopen(path.c_str(), "wb");
  if (file == nullptr) return "cannot write";
  std::fwrite("XMBA", 1, 4, file);
  for (const int v : {moving.width, moving.height, moving.format, moving.frames, moving.frame_ms, moving.fade_ms}) {
    put_le(file, v);
  }
  bool ok = true;
  for (std::size_t i = 0; ok && i < frames.size(); i += step) {
    held = {};
    held = pixels(frames[i]);
    if (held.empty()) ok = false;
    if (ok) copy_frame(frames[i], one.data());
    ok = ok && std::fwrite(one.data(), 1, size, file) == size;
  }
  ok = std::fclose(file) == 0 && ok;
  if (!ok) {
    std::remove(path.c_str());
    return "cannot write";
  }
  log_line("[theme] moving background: %d pictures %dx%d, %d ms each", moving.frames, moving.width,
           moving.height, moving.frame_ms);
  return {};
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

struct Found {
  std::string file;
  std::string folder;
  bool again = false;
};

// 0 = no theme there, 1 = unpacked by an older version, 2 = up to date. A
// folder made by hand counts as up to date.
int folder_state(const std::string& folder) {
  std::FILE* file = std::fopen((folder + "/theme.txt").c_str(), "r");
  if (file == nullptr) return 0;
  std::array<char, 2048> text{};
  const std::size_t size = std::fread(text.data(), 1, text.size(), file);
  std::fclose(file);
  const std::string_view view(text.data(), size);
  return view.find("source=ps3") != view.npos && view.find(kImportMark) == view.npos ? 1 : 2;
}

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
    if (const int state = folder_state(folder); state < 2) {
      out.push_back({std::string(kThemeDir) + "/" + name, folder, state == 1});
    }
  }
  closedir(dir);
  return out;
}

}  // namespace

std::string import_p3t(const std::string& path, const std::string& folder) {
  Archive archive;
  if (std::string problem = archive.open(path, kMaxFile, "P3TF"); !problem.empty()) {
    return problem == "cannot read" ? problem : "not a PS3 theme";
  }
  const std::vector<Archive::Element> elements = archive.elements();

  mkdir(kThemeDir, 0777);
  mkdir(folder.c_str(), 0777);
  std::string name;
  std::string name_ru;
  std::string author;
  Rgb top{0.10f, 0.11f, 0.13f};
  Rgb bottom{0.42f, 0.44f, 0.48f};
  bool background = false;
  std::string moving;  // why the moving background is missing
  std::optional<Picture> preview;
  int icons = 0;
  int sounds = 0;
  for (const Archive::Element& element : elements) {
    if (element.name == "info") {
      name = archive.text(element, "name");
      author = archive.text(element, "author");
      preview = read_gim(archive.file(element, "preview"));
      if (preview) {
        top = average(*preview, 0.0f, 0.4f);
        bottom = average(*preview, 0.6f, 1.0f);
        if (!write_picture(folder + "/preview.png", *preview)) return "cannot write";
      }
    } else if (element.name == "localizedinfo") {
      if (archive.text(element, "locale") == "ru") name_ru = archive.text(element, "name");
    } else if (element.name == "bgimage") {
      for (const char* size : {"hd", "sd"}) {
        if (background) break;
        const Bytes picture = archive.file(element, size);
        if (picture.size() < 4) continue;
        const bool png = picture[0] == 0x89 && picture[1] == 'P';
        if (!png && (picture[0] != 0xFF || picture[1] != 0xD8)) continue;
        background = write_file(folder + (png ? "/background.png" : "/background.jpg"), picture);
        if (!background) return "cannot write";
      }
      if (!background && archive.attribute(element, "anim") != 0) {
        const std::string unpacked = folder + "/scene.tmp";
        moving = "cannot unpack the scene";
        try {
          if (unpack_scene(archive, element, unpacked)) {
            moving = import_scene(unpacked, folder, preview ? &*preview : nullptr);
          }
        } catch (const std::bad_alloc&) {
          std::remove(unpacked.c_str());
          throw;
        }
        std::remove(unpacked.c_str());
        background = moving.empty();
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
        if (!write_picture(target, *picture)) return "cannot write";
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
  std::fprintf(file, "source=ps3\n%s\n", kImportMark);
  hex("top", top, 0.5f);
  hex("bottom", bottom, 0.9f);
  // Pictures of PS3 themes are shown without the wave, as the PS3 does.
  std::fprintf(file, "waves=%s\nsparks=%d\nstatus=frame\n", background ? "none" : "ribbon",
               background ? 0 : 1);
  if (icons > 0) std::fprintf(file, "icons=color\n");
  if (std::fclose(file) != 0) return "cannot write";
  log_line("[theme] %s: background %s, %d icons, %d sounds%s%s", path.c_str(),
           background ? "yes" : "no", icons, sounds, moving.empty() ? "" : ", ", moving.c_str());
  return {};
}

std::size_t MovingPicture::frame_size() const {
  const auto w = static_cast<std::size_t>(width);
  const auto h = static_cast<std::size_t>(height);
  return format == 0 ? w * h * 4
                     : (w + 3) / 4 * ((h + 3) / 4) * static_cast<std::size_t>(block_size(format));
}

namespace {
constexpr std::size_t kMovingHead = 28;
}

std::FILE* open_moving(const std::string& path, MovingPicture& out) {
  std::FILE* file = std::fopen(path.c_str(), "rb");
  if (file == nullptr) return nullptr;
  std::array<std::uint8_t, kMovingHead> head{};
  bool ok = std::fread(head.data(), 1, head.size(), file) == head.size() &&
            std::memcmp(head.data(), "XMBA", 4) == 0;
  const View view{head.data(), head.size()};
  std::array<int, 6> v{};
  for (std::size_t i = 0; i < v.size(); ++i) v[i] = static_cast<int>(view.le32(4 + i * 4));
  ok = ok && v[0] > 0 && v[1] > 0 && v[0] <= 2048 && v[1] <= 2048 && v[3] > 0 && v[3] < 100000 &&
       v[4] > 0 && v[5] >= 0 && v[5] < v[4] && (v[2] == 0 || v[2] == 1 || v[2] == 3 || v[2] == 5);
  if (ok) {
    out.width = v[0];
    out.height = v[1];
    out.format = v[2];
    out.frames = v[3];
    out.frame_ms = v[4];
    out.fade_ms = v[5];
    const std::size_t size = out.frame_size() * static_cast<std::size_t>(out.frames);
    ok = size <= kMaxMoving && std::fseek(file, 0, SEEK_END) == 0 &&
         std::ftell(file) >= static_cast<long>(kMovingHead + size);
  }
  if (ok) return file;
  std::fclose(file);
  return nullptr;
}

bool read_moving(std::FILE* file, const MovingPicture& picture, int index, std::vector<std::uint8_t>& out) {
  const std::size_t size = picture.frame_size();
  out.resize(size);
  return std::fseek(file, static_cast<long>(kMovingHead + size * static_cast<std::size_t>(index)), SEEK_SET) == 0 &&
         std::fread(out.data(), 1, size, file) == size;
}

bool new_p3t_files() { return !unpacked_files().empty(); }

P3tImport import_new_p3t() {
  P3tImport out;
  for (const Found& found : unpacked_files()) {
    std::string problem;
    try {
      problem = import_p3t(found.file, found.folder);
    } catch (const std::bad_alloc&) {  // tried again at the next start
      problem = "not enough memory";
    }
    if (problem.empty()) {
      if (found.again) {
        out.renewed.push_back(found.folder);
      } else {
        ++out.added;
      }
      continue;
    }
    log_line("[theme] %s: %s", found.file.c_str(), problem.c_str());
    out.problem = found.file.substr(found.file.rfind('/') + 1) + ": " + problem;
  }
  return out;
}

}  // namespace xmb
