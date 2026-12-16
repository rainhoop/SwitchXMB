// MaXMB content model: sections and items read from folders.
//
// Mirrors MaXMB's src-tauri/src/sections.rs (list / wrap_loose / walk /
// item_main / find_asset / safe_name) and the parts of library.rs that decide
// what a game folder is and where its title comes from. No third-party JSON
// library is used: the scanner carries a small strict JSON reader/writer that
// keeps unknown item.json members raw, so a rewritten item.json never drops
// what the user put there.

#include "maxmb/content.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace maxmb {
namespace {

namespace fs = std::filesystem;

// ---------------------------------------------------------------- extensions
// MaXMB src-tauri/src/media.rs (exact lists; compared lowercase, no dot).

constexpr std::string_view kPhotoExts[] = {
    "jpg", "jpeg", "png", "gif", "bmp", "webp", "avif", "jfif",
    "pjpeg", "pjp", "apng", "ico", "svg"};
constexpr std::string_view kDocExts[] = {"pdf", "cbz", "cbt"};
constexpr std::string_view kAppExts[] = {
    "exe", "lnk", "url", "bat", "cmd", "ps1", "py", "pyw", "vbs", "vbe",
    "wsf", "js", "jar", "ahk", "msi", "appref-ms", "sh"};
constexpr std::string_view kMusicExts[] = {
    "mp3", "ogg", "opus", "flac", "wav", "m4a", "aac", "wma",
    "dsf", "dff", "at3", "oma", "aa3", "aiff", "aif", "pcm", "cda"};
constexpr std::string_view kVideoExts[] = {
    "mp4", "m4v", "webm", "mkv", "avi", "mov", "wmv", "asf", "flv", "mpg",
    "mpeg", "m2ts", "mts", "ts", "vob", "3gp", "ogv", "divx",
    // played through a converted copy (ffmpeg)
    "3g2", "f4v", "rm", "rmvb", "mxf", "ogm", "dv", "mod", "tod", "m2v",
    "m1v", "mpe", "mpv", "m2t", "trp", "tp", "evo", "vro", "qt", "amv",
    "nsv", "xvid", "h264", "264", "hevc", "265", "y4m", "bik", "nut"};

// sections.rs: asset file stems are never an item's main file.
constexpr std::string_view kAssetStems[] = {
    "icon", "preview", "background", "music", "icon0", "pic1"};

enum class scan_kind { none, video, music, photo, app };

template <std::size_t N>
constexpr bool has_ext(std::string_view ext, const std::string_view (&list)[N]) noexcept {
  for (const std::string_view item : list) {
    if (item == ext) {
      return true;
    }
  }
  return false;
}

scan_kind kind_of_ext(std::string_view ext) noexcept {
  if (has_ext(ext, kVideoExts)) return scan_kind::video;
  if (has_ext(ext, kMusicExts)) return scan_kind::music;
  if (has_ext(ext, kPhotoExts) || has_ext(ext, kDocExts)) return scan_kind::photo;
  if (has_ext(ext, kAppExts)) return scan_kind::app;
  return scan_kind::none;
}

bool is_media(scan_kind kind) noexcept {
  return kind == scan_kind::video || kind == scan_kind::music || kind == scan_kind::photo;
}

item_kind to_item_kind(scan_kind kind) noexcept {
  switch (kind) {
    case scan_kind::video: return item_kind::video;
    case scan_kind::music: return item_kind::music;
    case scan_kind::photo: return item_kind::photo;
    case scan_kind::app:
    case scan_kind::none: break;
  }
  return item_kind::photo;
}

// ------------------------------------------------------------- text helpers

std::string lower_ascii(std::string_view text) {
  std::string out;
  out.reserve(text.size());
  for (const char ch : text) {
    const auto byte = static_cast<unsigned char>(ch);
    out.push_back(byte >= 'A' && byte <= 'Z' ? static_cast<char>(byte + 32) : ch);
  }
  return out;
}

struct utf8_char {
  char32_t cp = 0;
  std::size_t len = 1;
};

// Lenient decoder for names and trimming: invalid bytes come back one by one.
utf8_char decode_utf8(std::string_view text, std::size_t pos) noexcept {
  const auto byte = [&](std::size_t index) -> unsigned char {
    return index < text.size() ? static_cast<unsigned char>(text[index]) : 0;
  };
  const unsigned char first = byte(pos);
  if (first < 0x80) return {first, 1};
  if ((first & 0xE0) == 0xC0 && (byte(pos + 1) & 0xC0) == 0x80) {
    return {static_cast<char32_t>(((first & 0x1F) << 6) | (byte(pos + 1) & 0x3F)), 2};
  }
  if ((first & 0xF0) == 0xE0 && (byte(pos + 1) & 0xC0) == 0x80 &&
      (byte(pos + 2) & 0xC0) == 0x80) {
    return {static_cast<char32_t>(((first & 0x0F) << 12) | ((byte(pos + 1) & 0x3F) << 6) |
                                  (byte(pos + 2) & 0x3F)),
            3};
  }
  if ((first & 0xF8) == 0xF0 && (byte(pos + 1) & 0xC0) == 0x80 &&
      (byte(pos + 2) & 0xC0) == 0x80 && (byte(pos + 3) & 0xC0) == 0x80) {
    return {static_cast<char32_t>(((first & 0x07) << 18) | ((byte(pos + 1) & 0x3F) << 12) |
                                  ((byte(pos + 2) & 0x3F) << 6) | (byte(pos + 3) & 0x3F)),
            4};
  }
  return {first, 1};
}

bool is_unicode_whitespace(char32_t cp) noexcept {
  if (cp == ' ' || (cp >= 0x09 && cp <= 0x0D) || cp == 0x85 || cp == 0xA0 ||
      cp == 0x1680 || (cp >= 0x2000 && cp <= 0x200A) || cp == 0x2028 ||
      cp == 0x2029 || cp == 0x202F || cp == 0x205F || cp == 0x3000) {
    return true;
  }
  return false;
}

// Mirrors Rust str::trim (Unicode White_Space at both ends).
std::string_view trim_ws(std::string_view text) noexcept {
  std::size_t begin = 0;
  while (begin < text.size()) {
    const utf8_char ch = decode_utf8(text, begin);
    if (!is_unicode_whitespace(ch.cp)) break;
    begin += ch.len;
  }
  std::size_t last_end = begin;
  std::size_t pos = begin;
  while (pos < text.size()) {
    const utf8_char ch = decode_utf8(text, pos);
    pos += ch.len;
    if (!is_unicode_whitespace(ch.cp)) last_end = pos;
  }
  return text.substr(begin, last_end - begin);
}

// Rust Path::file_stem / extension semantics (dotfiles keep their name).
std::pair<std::string_view, std::string_view> split_file_name(std::string_view name) noexcept {
  if (name.empty() || name == "." || name == "..") return {name, {}};
  const std::size_t dot = name.rfind('.');
  if (dot == std::string_view::npos || dot == 0) return {name, {}};
  return {name.substr(0, dot), name.substr(dot + 1)};
}

std::string raw_stem_of(const fs::path& p) {
  const std::string name = p.filename().string();
  return std::string(split_file_name(name).first);
}

std::string lower_stem_of(const fs::path& p) {
  const std::string name = p.filename().string();
  return lower_ascii(split_file_name(name).first);
}

std::string lower_ext_of(const fs::path& p) {
  const std::string name = p.filename().string();
  return lower_ascii(split_file_name(name).second);
}

bool is_asset_stem(std::string_view lower_stem) noexcept {
  return has_ext(lower_stem, kAssetStems);
}

bool is_control_cp(char32_t cp) noexcept {
  return cp < 0x20 || (cp >= 0x7F && cp <= 0x9F);
}

// sections.rs::safe_name — make a file / folder name safe, keep it non-empty.
std::string safe_name(std::string_view name) {
  std::string cleaned;
  cleaned.reserve(name.size());
  for (std::size_t pos = 0; pos < name.size();) {
    const utf8_char ch = decode_utf8(name, pos);
    const bool forbidden = is_control_cp(ch.cp) || ch.cp == '<' || ch.cp == '>' ||
                           ch.cp == ':' || ch.cp == '"' || ch.cp == '/' ||
                           ch.cp == '\\' || ch.cp == '|' || ch.cp == '?' || ch.cp == '*';
    if (forbidden) {
      cleaned.push_back('_');
    } else {
      cleaned.append(name.substr(pos, ch.len));
    }
    pos += ch.len;
  }
  std::string_view trimmed = trim_ws(cleaned);
  while (!trimmed.empty() && trimmed.back() == '.') trimmed.remove_suffix(1);
  trimmed = trim_ws(trimmed);
  return trimmed.empty() ? std::string("Section") : std::string(trimmed);
}

// ------------------------------------------------------------- filesystem io

bool path_exists(const fs::path& p) {
  std::error_code ec;
  return fs::exists(p, ec) && !ec;
}

bool is_file_path(const fs::path& p) {
  std::error_code ec;
  return fs::is_regular_file(p, ec) && !ec;
}

bool is_dir_path(const fs::path& p) {
  std::error_code ec;
  return fs::is_directory(p, ec) && !ec;
}

bool path_less(const fs::path& a, const fs::path& b) {
  return a.string() < b.string();
}

std::vector<fs::path> list_files(const fs::path& dir) {
  std::vector<fs::path> files;
  std::error_code ec;
  for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
    if (is_file_path(it->path())) files.push_back(it->path());
  }
  std::sort(files.begin(), files.end(), path_less);
  return files;
}

std::vector<fs::path> list_dirs(const fs::path& dir) {
  std::vector<fs::path> dirs;
  std::error_code ec;
  for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
    if (is_dir_path(it->path())) dirs.push_back(it->path());
  }
  std::sort(dirs.begin(), dirs.end(), path_less);
  return dirs;
}

std::optional<std::string> read_file(const fs::path& p) {
  if (!is_file_path(p)) return std::nullopt;
  std::ifstream in(p, std::ios::binary);
  if (!in) return std::nullopt;
  std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  if (in.bad()) return std::nullopt;
  return data;
}

bool write_whole_file(const fs::path& p, std::string_view data) {
  std::ofstream out(p, std::ios::binary | std::ios::trunc);
  if (!out) return false;
  out.write(data.data(), static_cast<std::streamsize>(data.size()));
  out.flush();
  return static_cast<bool>(out);
}

// -------------------------------------------------------------- JSON reader

bool valid_utf8(std::string_view text) noexcept {
  std::size_t pos = 0;
  while (pos < text.size()) {
    const auto byte = [&](std::size_t index) -> unsigned char {
      return index < text.size() ? static_cast<unsigned char>(text[index]) : 0;
    };
    const unsigned char first = byte(pos);
    if (first < 0x80) {
      ++pos;
      continue;
    }
    std::size_t len = 0;
    char32_t cp = 0;
    if ((first & 0xE0) == 0xC0) {
      len = 2;
      cp = first & 0x1F;
    } else if ((first & 0xF0) == 0xE0) {
      len = 3;
      cp = first & 0x0F;
    } else if ((first & 0xF8) == 0xF0) {
      len = 4;
      cp = first & 0x07;
    } else {
      return false;
    }
    if (pos + len > text.size()) return false;
    for (std::size_t i = 1; i < len; ++i) {
      const unsigned char next = byte(pos + i);
      if ((next & 0xC0) != 0x80) return false;
      cp = (cp << 6) | (next & 0x3F);
    }
    if ((len == 2 && cp < 0x80) || (len == 3 && cp < 0x800) ||
        (len == 4 && cp < 0x10000) || cp > 0x10FFFF ||
        (cp >= 0xD800 && cp <= 0xDFFF)) {
      return false;
    }
    pos += len;
  }
  return true;
}

struct json_member {
  std::string key;          // decoded member name
  std::string key_raw;      // raw JSON string token, quotes included
  std::string value_raw;    // raw value token (leading/trailing space trimmed)
  bool is_string = false;
  std::string string_value; // decoded value when is_string
};

struct json_doc {
  bool readable = false; // file existed and could be read
  bool valid = false;    // parsed as strict JSON
  bool is_object = false;
  std::vector<json_member> members;
};

class json_parser {
 public:
  explicit json_parser(std::string_view text) : text_(text) {}

  bool parse_document(json_doc& doc) {
    skip_ws();
    if (pos_ >= text_.size()) return false;
    if (text_[pos_] == '{') {
      if (!parse_object(0, &doc.members)) return false;
      doc.is_object = true;
    } else {
      if (!parse_value(0, nullptr)) return false;
    }
    skip_ws();
    return pos_ == text_.size();
  }

 private:
  static constexpr unsigned kMaxDepth = 128;

  std::string_view text_;
  std::size_t pos_ = 0;

  bool at_end() const noexcept { return pos_ >= text_.size(); }
  char peek() const noexcept { return pos_ < text_.size() ? text_[pos_] : '\0'; }

  void skip_ws() noexcept {
    while (pos_ < text_.size()) {
      const char c = text_[pos_];
      if (c != ' ' && c != '\t' && c != '\n' && c != '\r') break;
      ++pos_;
    }
  }

  static int hex_digit(char c) noexcept {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
  }

  static void append_utf8(std::string& out, char32_t cp) {
    if (cp < 0x80) {
      out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
      out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
      out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
      out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
  }

  bool read_hex4(char32_t& value) noexcept {
    if (pos_ + 4 > text_.size()) return false;
    char32_t result = 0;
    for (int i = 0; i < 4; ++i) {
      const int digit = hex_digit(text_[pos_ + static_cast<std::size_t>(i)]);
      if (digit < 0) return false;
      result = (result << 4) | static_cast<char32_t>(digit);
    }
    pos_ += 4;
    value = result;
    return true;
  }

  // pos_ is at the opening quote; on success pos_ is just past the closing one.
  bool parse_string(std::string* out) {
    if (peek() != '"') return false;
    ++pos_;
    std::string decoded;
    while (pos_ < text_.size()) {
      const auto byte = static_cast<unsigned char>(text_[pos_]);
      if (byte == '"') {
        ++pos_;
        if (out != nullptr) *out = std::move(decoded);
        return true;
      }
      if (byte < 0x20) return false;
      if (byte != '\\') {
        decoded.push_back(static_cast<char>(byte));
        ++pos_;
        continue;
      }
      ++pos_;
      if (at_end()) return false;
      const char esc = text_[pos_++];
      switch (esc) {
        case '"': decoded.push_back('"'); break;
        case '\\': decoded.push_back('\\'); break;
        case '/': decoded.push_back('/'); break;
        case 'b': decoded.push_back('\b'); break;
        case 'f': decoded.push_back('\f'); break;
        case 'n': decoded.push_back('\n'); break;
        case 'r': decoded.push_back('\r'); break;
        case 't': decoded.push_back('\t'); break;
        case 'u': {
          char32_t cp = 0;
          if (!read_hex4(cp)) return false;
          if (cp >= 0xD800 && cp <= 0xDBFF) {
            if (pos_ + 2 > text_.size() || text_[pos_] != '\\' || text_[pos_ + 1] != 'u') {
              return false;
            }
            pos_ += 2;
            char32_t low = 0;
            if (!read_hex4(low) || low < 0xDC00 || low > 0xDFFF) return false;
            cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
          } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
            return false;
          }
          append_utf8(decoded, cp);
          break;
        }
        default: return false;
      }
    }
    return false;
  }

  bool parse_number() noexcept {
    if (peek() == '-') ++pos_;
    if (at_end()) return false;
    if (peek() == '0') {
      ++pos_;
    } else if (peek() >= '1' && peek() <= '9') {
      while (peek() >= '0' && peek() <= '9') ++pos_;
    } else {
      return false;
    }
    if (peek() == '.') {
      ++pos_;
      if (!(peek() >= '0' && peek() <= '9')) return false;
      while (peek() >= '0' && peek() <= '9') ++pos_;
    }
    if (peek() == 'e' || peek() == 'E') {
      ++pos_;
      if (peek() == '+' || peek() == '-') ++pos_;
      if (!(peek() >= '0' && peek() <= '9')) return false;
      while (peek() >= '0' && peek() <= '9') ++pos_;
    }
    return true;
  }

  bool parse_literal(std::string_view literal) noexcept {
    if (text_.substr(pos_, literal.size()) != literal) return false;
    pos_ += literal.size();
    return true;
  }

  bool parse_array(unsigned depth) {
    ++pos_; // '['
    skip_ws();
    if (peek() == ']') {
      ++pos_;
      return true;
    }
    while (true) {
      if (!parse_value(depth + 1, nullptr)) return false;
      skip_ws();
      if (peek() == ',') {
        ++pos_;
        continue;
      }
      if (peek() == ']') {
        ++pos_;
        return true;
      }
      return false;
    }
  }

  bool parse_object(unsigned depth, std::vector<json_member>* members) {
    ++pos_; // '{'
    skip_ws();
    if (peek() == '}') {
      ++pos_;
      return true;
    }
    while (true) {
      skip_ws();
      if (peek() != '"') return false;
      const std::size_t key_start = pos_;
      std::string key;
      if (!parse_string(&key)) return false;
      std::string key_raw(text_.substr(key_start, pos_ - key_start));
      skip_ws();
      if (peek() != ':') return false;
      ++pos_;
      skip_ws();
      const bool is_string = peek() == '"';
      const std::size_t value_start = pos_;
      std::string string_value;
      if (!parse_value(depth + 1, is_string ? &string_value : nullptr)) return false;
      if (members != nullptr) {
        json_member member;
        member.key = std::move(key);
        member.key_raw = std::move(key_raw);
        member.value_raw = std::string(text_.substr(value_start, pos_ - value_start));
        member.is_string = is_string;
        member.string_value = is_string ? std::move(string_value) : std::string();
        members->push_back(std::move(member));
      }
      skip_ws();
      if (peek() == ',') {
        ++pos_;
        continue;
      }
      if (peek() == '}') {
        ++pos_;
        return true;
      }
      return false;
    }
  }

  bool parse_value(unsigned depth, std::string* out_string) {
    if (depth > kMaxDepth) return false;
    skip_ws();
    if (at_end()) return false;
    const char c = peek();
    if (c == '{') return parse_object(depth, nullptr);
    if (c == '[') return parse_array(depth);
    if (c == '"') return parse_string(out_string);
    if (c == '-' || (c >= '0' && c <= '9')) return parse_number();
    if (c == 't') return parse_literal("true");
    if (c == 'f') return parse_literal("false");
    if (c == 'n') return parse_literal("null");
    return false;
  }
};

json_doc load_json(const fs::path& p) {
  json_doc doc;
  const std::optional<std::string> text = read_file(p);
  if (!text) return doc;
  doc.readable = true;
  if (!valid_utf8(*text)) return doc;
  json_parser parser(*text);
  json_doc parsed;
  parsed.readable = true;
  if (!parser.parse_document(parsed)) {
    parsed.members.clear();
    parsed.is_object = false;
    parsed.valid = false;
  } else {
    parsed.valid = true;
  }
  return parsed;
}

const json_member* find_member(const std::vector<json_member>& members, std::string_view key) noexcept {
  for (auto it = members.rbegin(); it != members.rend(); ++it) {
    if (it->key == key) return &*it;
  }
  return nullptr;
}

std::string json_quote(std::string_view text) {
  static constexpr char kHex[] = "0123456789abcdef";
  std::string out;
  out.reserve(text.size() + 2);
  out.push_back('"');
  for (const char ch : text) {
    const auto byte = static_cast<unsigned char>(ch);
    switch (byte) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\b': out += "\\b"; break;
      case '\f': out += "\\f"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (byte < 0x20) {
          out += "\\u00";
          out.push_back(kHex[(byte >> 4) & 0xF]);
          out.push_back(kHex[byte & 0xF]);
        } else {
          out.push_back(static_cast<char>(byte));
        }
    }
  }
  out.push_back('"');
  return out;
}

// serde_json::to_string_pretty layout; existing members keep their raw tokens.
std::string render_item_json(const std::vector<json_member>& members, bool add_title,
                             std::string_view title, bool add_file, std::string_view file) {
  std::vector<std::string> lines;
  lines.reserve(members.size() + 2);
  for (const json_member& member : members) {
    lines.push_back("  " + member.key_raw + ": " + member.value_raw);
  }
  if (add_title) lines.push_back("  \"title\": " + json_quote(title));
  if (add_file) lines.push_back("  \"file\": " + json_quote(file));
  std::string out = "{\n";
  for (std::size_t i = 0; i < lines.size(); ++i) {
    out += lines[i];
    if (i + 1 < lines.size()) out.push_back(',');
    out.push_back('\n');
  }
  out.push_back('}');
  return out;
}

// --------------------------------------------------------------- asset scan

constexpr std::string_view kImageExts[] = {"png", "jpg", "jpeg", "webp", "gif", "bmp"};
constexpr std::string_view kPreviewExts[] = {"gif", "mp4", "webm", "mov", "m4v"};
constexpr std::string_view kMusicAssetExts[] = {"flac", "wav", "ogg", "mp3", "opus", "m4a", "aac"};

// sections.rs::find_asset — sorted files, stem case-insensitive, ext lowercase.
template <std::size_t N>
std::string find_asset_in(const std::vector<fs::path>& files, std::string_view wanted_stem,
                          const std::string_view (&exts)[N]) {
  for (const fs::path& p : files) {
    if (lower_stem_of(p) != wanted_stem) continue;
    const std::string ext = lower_ext_of(p);
    for (const std::string_view wanted_ext : exts) {
      if (ext == wanted_ext) return p.string();
    }
  }
  return {};
}

item_assets lookup_assets(const fs::path& dir) {
  const std::vector<fs::path> files = list_files(dir);
  item_assets assets;
  assets.icon = find_asset_in(files, "icon", kImageExts);
  if (assets.icon.empty()) assets.icon = find_asset_in(files, "icon0", kImageExts);
  assets.preview = find_asset_in(files, "preview", kPreviewExts);
  assets.background = find_asset_in(files, "background", kImageExts);
  if (assets.background.empty()) assets.background = find_asset_in(files, "pic1", kImageExts);
  assets.music = find_asset_in(files, "music", kMusicAssetExts);
  return assets;
}

// ------------------------------------------------------------- item entries

struct main_file {
  fs::path path;
  scan_kind kind = scan_kind::none;
};

// sections.rs::item_main — item.json's "file" when it names a media file,
// otherwise the first video, then song, then picture (documents included)
// that is not an asset file (icon / preview / background / music / ...).
std::optional<main_file> item_main(const fs::path& dir, const json_doc& json) {
  if (json.valid && json.is_object) {
    if (const json_member* member = find_member(json.members, "file");
        member != nullptr && member->is_string) {
      const std::string_view wanted = trim_ws(member->string_value);
      if (!wanted.empty()) {
        const fs::path candidate = dir / fs::path(std::string(wanted));
        const scan_kind kind = kind_of_ext(lower_ext_of(candidate));
        if (is_file_path(candidate) && is_media(kind)) {
          return main_file{candidate, kind};
        }
      }
    }
  }
  const std::vector<fs::path> files = list_files(dir);
  for (const scan_kind wanted : {scan_kind::video, scan_kind::music, scan_kind::photo}) {
    for (const fs::path& p : files) {
      if (is_asset_stem(lower_stem_of(p))) continue;
      if (kind_of_ext(lower_ext_of(p)) == wanted) return main_file{p, wanted};
    }
  }
  return std::nullopt;
}

// sections.rs::loose_count — media files lying loose, asset files aside.
std::size_t loose_count(const fs::path& dir) {
  std::size_t count = 0;
  for (const fs::path& p : list_files(dir)) {
    if (is_asset_stem(lower_stem_of(p))) continue;
    if (is_media(kind_of_ext(lower_ext_of(p)))) ++count;
  }
  return count;
}

// sections.rs::wrap_loose — every loose media file gets a folder named after
// it ("name", "name (2)", ...) and is moved inside. (MaXMB also wraps programs
// and shortcuts; apps arrive in a later step, so only media is wrapped here.)
void wrap_loose(const fs::path& root) {
  const std::vector<fs::path> files = list_files(root);
  for (const fs::path& file : files) {
    if (!is_media(kind_of_ext(lower_ext_of(file)))) continue;
    const std::string base = safe_name(raw_stem_of(file));
    fs::path folder = root / base;
    unsigned suffix = 2;
    while (path_exists(folder)) {
      folder = root / (base + " (" + std::to_string(suffix) + ")");
      ++suffix;
    }
    std::error_code ec;
    fs::create_directories(folder, ec);
    if (ec) continue;
    fs::rename(file, folder / file.filename(), ec);
    if (ec) {
      std::error_code ignored;
      fs::remove(folder, ignored);
    }
  }
}

// A media file that wrap_loose would move, returned where it lies (strictly
// read-only scan).
content_item make_virtual_item(const fs::path& dir, const fs::path& file, scan_kind kind,
                               const std::string& group) {
  content_item item;
  item.kind = to_item_kind(kind);
  const std::string stem = raw_stem_of(file);
  const std::string_view trimmed = trim_ws(stem);
  item.title = trimmed.empty() ? stem : std::string(trimmed);
  item.group = group;
  item.folder = dir.string();
  item.file = file.string();
  item.file_name = file.filename().string();
  return item;
}

// library.rs::is_game_dir — launch files (.exe / shortcuts / PS3) are not
// detected yet; the metadata markers decide a game folder here.
bool is_game_dir(const fs::path& dir) {
  return path_exists(dir / "game.json") || path_exists(dir / "program.json") ||
         path_exists(dir / "info.txt");
}

// library.rs::parse_game title: program.json when present (meta_path), else
// game.json; trimmed "title" or the folder name.
std::string game_title(const fs::path& dir) {
  const fs::path meta =
      path_exists(dir / "program.json") ? dir / "program.json" : dir / "game.json";
  const json_doc doc = load_json(meta);
  if (doc.valid && doc.is_object) {
    if (const json_member* member = find_member(doc.members, "title");
        member != nullptr && member->is_string) {
      const std::string_view title = trim_ws(member->string_value);
      if (!title.empty()) return std::string(title);
    }
  }
  return dir.filename().string();
}

// -------------------------------------------------------------------- walk

void walk(const fs::path& dir, const std::string& group, unsigned depth,
          const scan_options& options, std::vector<content_item>& out) {
  if (depth > options.max_depth) return;
  for (const fs::path& sub : list_dirs(dir)) {
    if (is_game_dir(sub)) {
      content_item item;
      item.kind = item_kind::game;
      item.title = game_title(sub);
      item.group = group;
      item.folder = sub.string();
      item.assets = lookup_assets(sub);
      out.push_back(std::move(item));
      continue;
    }

    const json_doc json = load_json(sub / "item.json");
    const std::string folder_name = sub.filename().string();
    const std::string inner_group = depth == 0 ? folder_name : group;

    // A folder of several loose media files (and no readable item.json) is an
    // album: its files first get folders of their own, then it is walked as a
    // group named after itself.
    if (!json.valid && loose_count(sub) >= 2) {
      if (options.wrap_loose) {
        wrap_loose(sub);
      } else {
        for (const fs::path& p : list_files(sub)) {
          if (is_asset_stem(lower_stem_of(p))) continue;
          const scan_kind kind = kind_of_ext(lower_ext_of(p));
          if (is_media(kind)) out.push_back(make_virtual_item(sub, p, kind, inner_group));
        }
      }
      walk(sub, inner_group, depth + 1, options, out);
      continue;
    }

    if (const std::optional<main_file> main = item_main(sub, json)) {
      const std::string stem = raw_stem_of(main->path);
      const std::string file_name = main->path.filename().string();
      const bool is_object = json.valid && json.is_object;
      static const std::vector<json_member> kNoMembers;
      const std::vector<json_member>& members = is_object ? json.members : kNoMembers;

      const json_member* title_member = find_member(members, "title");
      const json_member* file_member = find_member(members, "file");
      const bool has_title = title_member != nullptr;
      const bool has_file = file_member != nullptr;

      std::optional<std::string> meta_title;
      if (title_member != nullptr && title_member->is_string) {
        const std::string_view trimmed = trim_ws(title_member->string_value);
        if (!trimmed.empty()) meta_title = std::string(trimmed);
      }

      bool written = false;
      if ((!has_title || !has_file) && options.write_item_json) {
        const std::string content = render_item_json(members, !has_title, stem, !has_file, file_name);
        written = write_whole_file(sub / "item.json", content);
      }

      content_item item;
      item.kind = to_item_kind(main->kind);
      item.title = meta_title ? *meta_title : stem;
      item.group = group;
      item.folder = sub.string();
      item.file = main->path.string();
      item.file_name = file_name;
      item.item_json_found = is_object;
      item.item_json_written = written;
      item.assets = lookup_assets(sub);
      out.push_back(std::move(item));
      continue;
    }

    // A folder of items: shown as a group; its subfolders flatten into it.
    walk(sub, inner_group, depth + 1, options, out);
  }
}

}  // namespace

std::string_view item_kind_name(item_kind kind) noexcept {
  switch (kind) {
    case item_kind::game: return "game";
    case item_kind::video: return "video";
    case item_kind::music: return "music";
    case item_kind::photo: return "photo";
  }
  return "photo";
}

std::vector<content_item> scan_content_folder(const std::string& root, const scan_options& options) {
  std::vector<content_item> out;
  const fs::path root_path(root);
  if (!is_dir_path(root_path)) return out;
  if (options.wrap_loose) {
    wrap_loose(root_path);
  } else {
    // Read-only scan: files wrapping would have moved become virtual items
    // pointing at their current location (folder = the directory holding them).
    for (const fs::path& p : list_files(root_path)) {
      if (is_asset_stem(lower_stem_of(p))) continue;
      const scan_kind kind = kind_of_ext(lower_ext_of(p));
      if (is_media(kind)) out.push_back(make_virtual_item(root_path, p, kind, ""));
    }
  }
  walk(root_path, "", 0, options, out);
  return out;
}

}  // namespace maxmb
