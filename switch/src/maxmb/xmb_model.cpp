// MaXMB XMB column/category model (Switch port). See xmb_model.hpp for the
// specification references and the scope notes.

#include "maxmb/xmb_model.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdio>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace maxmb {
namespace {

// ------------------------------------------------------------ UTF-8 helpers

std::vector<char32_t> decode_utf8(std::string_view text) {
  std::vector<char32_t> out;
  out.reserve(text.size());
  const auto byte = [&](std::size_t i) {
    return static_cast<unsigned char>(text[i]);
  };
  for (std::size_t i = 0; i < text.size();) {
    const unsigned char c = byte(i);
    if (c < 0x80) {
      out.push_back(c);
      ++i;
    } else if ((c & 0xE0) == 0xC0 && i + 1 < text.size() &&
               (byte(i + 1) & 0xC0) == 0x80) {
      out.push_back(static_cast<char32_t>(((c & 0x1F) << 6) |
                                          (byte(i + 1) & 0x3F)));
      i += 2;
    } else if ((c & 0xF0) == 0xE0 && i + 2 < text.size() &&
               (byte(i + 1) & 0xC0) == 0x80 &&
               (byte(i + 2) & 0xC0) == 0x80) {
      out.push_back(static_cast<char32_t>(((c & 0x0F) << 12) |
                                          ((byte(i + 1) & 0x3F) << 6) |
                                          (byte(i + 2) & 0x3F)));
      i += 3;
    } else if ((c & 0xF8) == 0xF0 && i + 3 < text.size() &&
               (byte(i + 1) & 0xC0) == 0x80 &&
               (byte(i + 2) & 0xC0) == 0x80 &&
               (byte(i + 3) & 0xC0) == 0x80) {
      out.push_back(static_cast<char32_t>(
          ((c & 0x07) << 18) | ((byte(i + 1) & 0x3F) << 12) |
          ((byte(i + 2) & 0x3F) << 6) | (byte(i + 3) & 0x3F)));
      i += 4;
    } else {
      out.push_back(c);  // invalid byte: keep its value
      ++i;
    }
  }
  return out;
}

void append_utf8(std::string& out, char32_t cp) {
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

bool is_ascii_space(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' ||
         c == '\v';
}

std::string_view trim_ascii(std::string_view text) {
  while (!text.empty() && is_ascii_space(text.front())) text.remove_prefix(1);
  while (!text.empty() && is_ascii_space(text.back())) text.remove_suffix(1);
  return text;
}

bool has_non_space(std::string_view text) {
  for (char c : text) {
    if (!is_ascii_space(c)) return true;
  }
  return false;
}

// Base-sensitivity fold for natural order: ASCII upper to lower and Latin-1
// letters (with accents) to their plain lowercase letter.
char32_t fold_base(char32_t c) {
  if (c >= 'A' && c <= 'Z') return c - 'A' + 'a';
  if (c >= 0xC0 && c <= 0xC5) return 'a';   // À..Å
  if (c == 0xC6) return 'a';                // Æ
  if (c == 0xC7) return 'c';                // Ç
  if (c >= 0xC8 && c <= 0xCB) return 'e';   // È..Ë
  if (c >= 0xCC && c <= 0xCF) return 'i';   // Ì..Ï
  if (c == 0xD0) return 'd';                // Ð
  if (c == 0xD1) return 'n';                // Ñ
  if (c >= 0xD2 && c <= 0xD6) return 'o';   // Ò..Ö
  if (c == 0xD8) return 'o';                // Ø
  if (c >= 0xD9 && c <= 0xDC) return 'u';   // Ù..Ü
  if (c == 0xDD) return 'y';                // Ý
  if (c == 0xDE) return 't';                // Þ
  if (c == 0xDF) return 's';                // ß
  if (c >= 0xE0 && c <= 0xE5) return 'a';   // à..å
  if (c == 0xE6) return 'a';                // æ
  if (c == 0xE7) return 'c';                // ç
  if (c >= 0xE8 && c <= 0xEB) return 'e';   // è..ë
  if (c >= 0xEC && c <= 0xEF) return 'i';   // ì..ï
  if (c == 0xF0) return 'd';                // ð
  if (c == 0xF1) return 'n';                // ñ
  if (c >= 0xF2 && c <= 0xF6) return 'o';   // ò..ö
  if (c == 0xF8) return 'o';                // ø
  if (c >= 0xF9 && c <= 0xFC) return 'u';   // ù..ü
  if (c == 0xFD) return 'y';                // ý
  if (c == 0xFE) return 't';                // þ
  if (c == 0xFF) return 'y';                // ÿ
  if (c >= 0x410 && c <= 0x42F) return c - 0x410 + 0x430;  // А..Я
  if (c == 0x401) return 0x451;                            // Ё
  return c;
}

char32_t lower_case_cp(char32_t c) {
  if (c >= 'A' && c <= 'Z') return c - 'A' + 'a';
  if (c >= 0xC0 && c <= 0xD6) return c + 0x20;
  if (c >= 0xD8 && c <= 0xDE) return c + 0x20;
  if (c >= 0x410 && c <= 0x42F) return c + 0x20;
  if (c == 0x401) return 0x451;
  return c;
}

char32_t upper_case_cp(char32_t c) {
  if (c >= 'a' && c <= 'z') return c - 'a' + 'A';
  if (c >= 0xE0 && c <= 0xF6) return c - 0x20;
  if (c >= 0xF8 && c <= 0xFE) return c - 0x20;
  if (c == 0xFF) return 0x178;  // ÿ -> Ÿ
  if (c >= 0x430 && c <= 0x44F) return c - 0x20;
  if (c == 0x451) return 0x401;
  return c;
}

std::string lower_utf8(std::string_view text) {
  std::string out;
  out.reserve(text.size());
  for (char32_t cp : decode_utf8(text)) append_utf8(out, lower_case_cp(cp));
  return out;
}

std::string upper_first_utf8(std::string_view title) {
  const std::string_view trimmed = trim_ascii(title);
  if (trimmed.empty()) return "#";
  const std::vector<char32_t> cps = decode_utf8(trimmed);
  std::string out;
  append_utf8(out, upper_case_cp(cps.front()));
  return out;
}

bool is_digit(char32_t c) { return c >= '0' && c <= '9'; }

std::string fold_text(std::string_view text) {
  std::string out;
  out.reserve(text.size());
  for (char32_t cp : decode_utf8(text)) append_utf8(out, fold_base(cp));
  return out;
}

// File name without its extension (Rust Path::file_stem: a leading-dot name
// has no extension).
std::string file_stem(std::string_view name) {
  const std::size_t slash = name.find_last_of("/\\");
  const std::string_view base =
      slash == std::string_view::npos ? name : name.substr(slash + 1);
  const std::size_t dot = base.find_last_of('.');
  if (dot == std::string_view::npos || dot == 0) return std::string(base);
  return std::string(base.substr(0, dot));
}

std::string extension_upper(std::string_view name) {
  const std::size_t slash = name.find_last_of("/\\");
  const std::string_view base =
      slash == std::string_view::npos ? name : name.substr(slash + 1);
  const std::size_t dot = base.find_last_of('.');
  if (dot == std::string_view::npos || dot == 0) return {};
  std::string ext(base.substr(dot + 1));
  for (char& c : ext) {
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
  }
  return ext;
}

bool has_file_ext(std::string_view suffix_lower) {
  static constexpr std::string_view kExts[] = {
      "jpeg", "jpg", "jfif", "pjpeg", "pjp", "png", "apng", "gif", "webp",
      "bmp", "tif", "tiff", "avif", "heic", "heif", "ico", "svg", "mp4",
      "m4v", "mkv", "webm", "avi", "mov", "wmv", "flv", "mpeg", "mpg", "ts",
      "m2ts", "mts", "3gp", "ogv", "vob", "divx", "pdf", "cbz", "cbt", "cbr",
      "exe", "lnk", "url", "bat", "cmd", "ps1", "py", "pyw", "vbs", "vbe",
      "wsf", "js", "jar", "ahk", "msi", "appref-ms", "sh", "iso", "bin",
      "cue", "chd", "cso", "pbp", "pkg", "elf", "self", "zip", "7z", "rar"};
  for (std::string_view ext : kExts) {
    if (ext == suffix_lower) return true;
  }
  return false;
}

// --------------------------------------------------------- item helpers

icon_ref sys_icon(std::string name) {
  icon_ref icon;
  icon.type = icon_ref::kind::sys;
  icon.path = std::move(name);
  return icon;
}

icon_ref art_icon(std::string path) {
  icon_ref icon;
  icon.type = icon_ref::kind::art;
  icon.path = std::move(path);
  return icon;
}

icon_ref custom_icon(std::string path) {
  icon_ref icon;
  icon.type = icon_ref::kind::custom;
  icon.path = std::move(path);
  return icon;
}

item_kind kind_from_type(std::string_view type) {
  if (type == "music") return item_kind::music;
  if (type == "photo") return item_kind::photo;
  if (type == "video") return item_kind::video;
  return item_kind::game;
}

std::string_view display_name(item_kind kind) {
  switch (kind) {
    case item_kind::game: return "Game";
    case item_kind::video: return "Video";
    case item_kind::music: return "Music";
    case item_kind::photo: return "Photo";
  }
  return "Unknown";
}

xmb_item make_placeholder(std::string title, std::string sub, icon_ref icon) {
  xmb_item item;
  item.kind = xmb_item_kind::placeholder;
  item.title = std::move(title);
  item.sub = std::move(sub);
  item.icon = std::move(icon);
  return item;
}

xmb_item make_action(std::string action, std::string title, std::string sub,
                     icon_ref icon) {
  xmb_item item = make_placeholder(std::move(title), std::move(sub),
                                   std::move(icon));
  item.kind = xmb_item_kind::action;
  item.action = std::move(action);
  return item;
}

xmb_item media_servers_item() {
  return make_placeholder("Search for Media Servers", "",
                          sys_icon("icon_mediaserver_search.png"));
}

xmb_item store_item(std::string background) {
  xmb_item item = make_placeholder(
      "PlayStation\u00AEStore",
      "FREE* to access, PlayStation\u00AEStore is the only place to download "
      "new and exclusive PS3\u2122 games, FREE playable demos, add-on packs, "
      "and high-definition videos.\n\nGet more for your PS3\u2122 and visit "
      "PlayStation\u00AEStore today.\n\n* Broadband Internet connection "
      "required.",
      sys_icon("store.png"));
  item.background = std::move(background);
  return item;
}

xmb_item playlists_drill() {
  xmb_item item;
  item.kind = xmb_item_kind::drill;
  item.title = "Playlists";
  item.icon = sys_icon("icon_playlist.png");
  return item;
}

// ------------------------------------------------- custom-section builders

struct build_context {
  std::string type;   // folder type ("music" / "photo" / "video" / "game")
  std::string sec_icon;  // section picture path ("" = none)
  section_noun noun;
  section_mode mode = section_mode::album;
};

icon_ref sub_icon(const section_node& node, const build_context& ctx) {
  const std::string& picture = !node.icon.empty() ? node.icon : ctx.sec_icon;
  if (!picture.empty()) return custom_icon(picture);
  icon_ref icon;
  icon.type = icon_ref::kind::folder;
  icon.folder = kind_from_type(ctx.type);
  return icon;
}

xmb_item nested_item(const section_node& node, const build_context& ctx) {
  xmb_item item;
  item.title = node.title.empty() ? "Subsection" : node.title;
  item.sub = node.desc;
  item.icon = sub_icon(node, ctx);
  item.children.reserve(node.children.size());
  for (const section_node& child : node.children) {
    item.children.push_back(nested_item(child, ctx));
  }
  item.kind = item.children.empty() ? xmb_item_kind::placeholder
                                    : xmb_item_kind::drill;
  return item;
}

// One recognised content entry as an XMB row (_sectionItem).
xmb_item section_item(const content_item& entry, bool loose,
                      const build_context& ctx) {
  xmb_item item;
  if (entry.kind == item_kind::game) {
    item.kind = xmb_item_kind::game;
    const std::string title = !entry.title.empty()
                                  ? entry.title
                                  : file_stem(entry.file_name);
    item.title = no_ext(title);
    item.sub = "";
    item.icon.type = icon_ref::kind::art;
    item.icon.path = entry.assets.icon;
    item.icon.preview = entry.assets.preview;
    item.background = entry.assets.background;
    item.music = entry.assets.music;
    if (item.icon.path.empty() && loose) {
      item.icon.path = "./assets/icons/system/default_game.png";
      item.icon.no_icon = true;
    }
    item.section_item = true;
    item.app_mode = ctx.type != "game";
    return item;
  }

  switch (entry.kind) {
    case item_kind::photo: item.kind = xmb_item_kind::photo; break;
    case item_kind::music: item.kind = xmb_item_kind::music; break;
    case item_kind::video: item.kind = xmb_item_kind::video; break;
    case item_kind::game: break;  // handled above
  }
  const std::string stem_title =
      !entry.title.empty() ? entry.title : file_stem(entry.file_name);
  if (entry.kind == item_kind::music) {
    item.title = stem_title;
    item.icon = sys_icon("icon_music_default.png");
    item.sub = extension_upper(entry.file_name);  // no duration read yet
  } else if (entry.kind == item_kind::photo) {
    item.title = no_ext(stem_title);
    item.icon = art_icon(entry.file);
    item.icon.full = entry.file;
    item.sub = extension_upper(entry.file_name);  // no dimensions read yet
  } else {  // video
    item.title = no_ext(stem_title);
    item.icon = sys_icon("icon_default_h.png");
    item.sub = "";  // date, time and duration are not read yet
  }

  // Folder meta (sections.rs ItemMeta):
  //   title  -> the folder's title (music keeps its extension, others drop it)
  //   icon   -> replaces the thumbnail (system icon / clip cleared)
  //   preview (gif/video) -> animated preview; with background/music it makes
  //            the item play its background and music while selected
  if (!entry.title.empty()) {
    item.title = entry.kind == item_kind::music ? entry.title
                                                : no_ext(entry.title);
  }
  if (!entry.assets.icon.empty()) {
    item.icon.type = icon_ref::kind::art;
    item.icon.path = entry.assets.icon;
  }
  if (!entry.assets.preview.empty()) {
    item.icon.preview = entry.assets.preview;
  }
  if (!entry.assets.preview.empty() || !entry.assets.background.empty() ||
      !entry.assets.music.empty()) {
    item.background = entry.assets.background;
    item.music = entry.assets.music;
  }
  return item;
}

bool by_title(const xmb_item& a, const xmb_item& b) {
  return compare_natural(a.title, b.title) < 0;
}

void sort_by_title(std::vector<xmb_item>& items) {
  std::stable_sort(items.begin(), items.end(), by_title);
}

xmb_item make_folder(std::string name, std::vector<xmb_item> kids,
                     const build_context& ctx) {
  xmb_item folder;
  folder.kind = xmb_item_kind::drill;
  folder.title = std::move(name);
  const std::size_t count = kids.size();
  folder.sub = std::to_string(count) + " " +
               (count == 1 ? ctx.noun.one : ctx.noun.many);
  folder.icon.type = icon_ref::kind::folder;
  folder.icon.folder = kind_from_type(ctx.type);
  if (!kids.empty()) {
    const icon_ref& first = kids.front().icon;
    if (!first.no_icon && first.type == icon_ref::kind::art) {
      folder.icon.folder_art = first.path;
    }
  }
  folder.children = std::move(kids);
  return folder;
}

// The group key of an entry under a section order (_sectionChildren's `key`).
std::string group_key(section_mode mode, const content_item& entry,
                      const xmb_item& item) {
  switch (mode) {
    case section_mode::title:
      return upper_first_utf8(item.title);
    case section_mode::format:
      if (entry.kind == item_kind::game) return "PS3";  // default console
      return std::string(display_name(entry.kind));
    case section_mode::artist:
    case section_mode::genre:
    case section_mode::ryear:
    case section_mode::year:
    case section_mode::month:
      // Media tags and file/game dates are not read by content_item yet.
      return "Unknown";
    case section_mode::all:
    case section_mode::album:
    case section_mode::track:
      break;
  }
  return "Unknown";
}

std::vector<xmb_item> section_children(const build_context& ctx,
                                       const std::vector<content_item>& entries) {
  std::vector<xmb_item> result;
  if (entries.empty()) return result;

  if (ctx.mode == section_mode::all || ctx.mode == section_mode::track) {
    // "By Track" has no track numbers yet: every track is 0, so the title
    // decides (MaXMB's fallback order).
    result.reserve(entries.size());
    for (const content_item& entry : entries) {
      result.push_back(section_item(entry, true, ctx));
    }
    sort_by_title(result);
    return result;
  }

  if (ctx.mode == section_mode::album) {
    std::vector<xmb_item> loose;
    std::vector<std::pair<std::string, std::vector<xmb_item>>> groups;
    for (const content_item& entry : entries) {
      if (entry.group.empty()) {
        loose.push_back(section_item(entry, true, ctx));
        continue;
      }
      auto it = std::find_if(groups.begin(), groups.end(),
                             [&](const auto& group) {
                               return group.first == entry.group;
                             });
      if (it == groups.end()) {
        groups.emplace_back(entry.group, std::vector<xmb_item>{});
        it = std::prev(groups.end());
      }
      it->second.push_back(section_item(entry, false, ctx));
    }
    std::stable_sort(groups.begin(), groups.end(),
                     [](const auto& a, const auto& b) {
                       return compare_natural(a.first, b.first) < 0;
                     });
    result.reserve(groups.size() + loose.size());
    for (auto& group : groups) {
      sort_by_title(group.second);
      result.push_back(make_folder(group.first, std::move(group.second), ctx));
    }
    sort_by_title(loose);
    for (xmb_item& item : loose) result.push_back(std::move(item));
    return result;
  }

  // Grouped orders: by first title character, tag, date or format.
  std::vector<std::pair<std::string, std::vector<xmb_item>>> groups;
  for (const content_item& entry : entries) {
    xmb_item item = section_item(entry, false, ctx);
    const std::string key = group_key(ctx.mode, entry, item);
    auto it = std::find_if(groups.begin(), groups.end(),
                           [&](const auto& group) { return group.first == key; });
    if (it == groups.end()) {
      groups.emplace_back(key, std::vector<xmb_item>{});
      it = std::prev(groups.end());
    }
    it->second.push_back(std::move(item));
  }
  std::stable_sort(groups.begin(), groups.end(),
                   [](const auto& a, const auto& b) {
                     return compare_natural(a.first, b.first) < 0;
                   });
  result.reserve(groups.size());
  for (auto& group : groups) {
    sort_by_title(group.second);
    result.push_back(make_folder(group.first, std::move(group.second), ctx));
  }
  return result;
}

xmb_item sub_item(const section_node& node, const build_context& ctx,
                  const std::vector<content_item>& files) {
  xmb_item item;
  item.title = node.title.empty() ? "Subsection" : node.title;
  item.sub = node.desc;
  item.icon = sub_icon(node, ctx);
  item.children.reserve(node.children.size() + files.size());
  for (const section_node& child : node.children) {
    item.children.push_back(nested_item(child, ctx));
  }
  std::vector<xmb_item> file_items = section_children(ctx, files);
  for (xmb_item& file_item : file_items) {
    item.children.push_back(std::move(file_item));
  }
  item.kind = item.children.empty() ? xmb_item_kind::placeholder
                                    : xmb_item_kind::drill;
  return item;
}

}  // namespace

// ------------------------------------------------------------ public helpers

std::string no_ext(std::string_view name) {
  const std::size_t dot = name.find_last_of('.');
  if (dot != std::string_view::npos) {
    std::string suffix;
    suffix.reserve(name.size() - dot - 1);
    for (char c : name.substr(dot + 1)) {
      suffix.push_back(c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a')
                                            : c);
    }
    if (!suffix.empty() && has_file_ext(suffix)) {
      const std::string_view without = name.substr(0, dot);
      if (has_non_space(without)) return std::string(without);
    }
  }
  return std::string(name);
}

int compare_natural(std::string_view a, std::string_view b) {
  const std::string fa = fold_text(a);
  const std::string fb = fold_text(b);
  const std::vector<char32_t> ca = decode_utf8(fa);
  const std::vector<char32_t> cb = decode_utf8(fb);
  std::size_t i = 0;
  std::size_t j = 0;
  while (i < ca.size() && j < cb.size()) {
    if (is_digit(ca[i]) && is_digit(cb[j])) {
      std::size_t ai = i;
      while (ai < ca.size() && is_digit(ca[ai])) ++ai;
      std::size_t bj = j;
      while (bj < cb.size() && is_digit(cb[bj])) ++bj;
      std::size_t as = i;
      while (as < ai && ca[as] == '0') ++as;
      std::size_t bs = j;
      while (bs < bj && cb[bs] == '0') ++bs;
      const std::size_t alen = ai - as;
      const std::size_t blen = bj - bs;
      if (alen != blen) return alen < blen ? -1 : 1;
      for (std::size_t k = 0; k < alen; ++k) {
        if (ca[as + k] != cb[bs + k]) return ca[as + k] < cb[bs + k] ? -1 : 1;
      }
      i = ai;
      j = bj;
      continue;
    }
    if (ca[i] != cb[j]) return ca[i] < cb[j] ? -1 : 1;
    ++i;
    ++j;
  }
  if (i < ca.size()) return 1;
  if (j < cb.size()) return -1;
  return 0;
}

std::string_view xmb_item_kind_name(xmb_item_kind kind) noexcept {
  switch (kind) {
    case xmb_item_kind::action: return "action";
    case xmb_item_kind::placeholder: return "ph";
    case xmb_item_kind::drill: return "drill";
    case xmb_item_kind::game: return "game";
    case xmb_item_kind::music: return "music";
    case xmb_item_kind::photo: return "photo";
    case xmb_item_kind::video: return "video";
    case xmb_item_kind::user: return "user";
    case xmb_item_kind::new_user: return "newuser";
    case xmb_item_kind::empty: return "empty";
  }
  return "ph";
}

// -------------------------------------------------------------- base columns

const std::vector<std::string>& base_column_ids() noexcept {
  static const std::vector<std::string> kIds = {
      "settings", "photo", "music", "video", "tvvideo",
      "game", "network", "psn", "friends"};
  return kIds;
}

std::vector<xmb_column> build_base_columns(const base_columns_options& options) {
  {
    xmb_column users;
    users.id = "users";
    users.label = options.logged_in_once ? "Users" : "Log In";
    users.icon = sys_icon("tex_user.png");
    users.items.push_back(make_action("turnoff", "Turn Off System", "",
                                      sys_icon("icon_poweroff.png")));
    xmb_item create;
    create.kind = xmb_item_kind::new_user;
    create.title = "Create New User";
    create.sub = "";
    create.icon = sys_icon("icon_newuser.png");
    users.items.push_back(std::move(create));
    for (const user_profile& profile : options.users) {
      xmb_item row;
      row.kind = xmb_item_kind::user;
      row.title = profile.name;
      row.sub = "";
      row.icon.type = icon_ref::kind::avatar;
      row.icon.path = profile.avatar;
      users.items.push_back(std::move(row));
    }
    if (options.locked) return {std::move(users)};

    std::vector<xmb_column> columns;
    columns.reserve(base_column_ids().size() + 1);
    columns.push_back(std::move(users));

    for (const std::string& id : base_column_ids()) {
      if (!options.media_categories &&
          (id == "photo" || id == "music" || id == "video")) {
        continue;
      }
      xmb_column column;
      column.id = id;
      if (id == "settings") {
        column.label = "Settings";
        column.icon = sys_icon("tex_sysconf.png");
        // _settingsItems (the Settings menu tree) waits for the settings step.
      } else if (id == "photo") {
        column.label = "Photo";
        column.icon = sys_icon("tex_photo.png");
        column.items.push_back(media_servers_item());
        xmb_item gallery = make_action(
            "photo_gallery", "Photo Gallery",
            "Create a space to enjoy and enhance your photos.\nTurn the "
            "photos on your PS3\u2122 system into great albums in minutes.\n"
            "You can sort your photos by themes, add music to enhance a "
            "slideshow or add custom frames to your photos. The more photos "
            "you add, the more fun you can have \u2013 the possibilities are "
            "endless!",
            sys_icon("photo_gallery.png"));
        gallery.background = "cinfo-bg-photogallery.jpg";
        column.items.push_back(std::move(gallery));
        column.items.push_back(playlists_drill());
        // _mediaSectionItems("photo") and the playlist children come with the
        // Photo library.
      } else if (id == "music") {
        column.label = "Music";
        column.icon = sys_icon("icon_music.png");
        column.items.push_back(media_servers_item());
        column.items.push_back(playlists_drill());
        // _musicItems (the music library and playlist children) come with
        // the Music library.
      } else if (id == "video") {
        column.label = "Video";
        column.icon = sys_icon("icon_video.png");
        column.items.push_back(make_placeholder("BD Data Utility", "",
                                                sys_icon("icon_gamedata.png")));
        column.items.push_back(media_servers_item());
        column.items.push_back(make_placeholder(
            "Video Editor & Uploader", "", sys_icon("icon_video_upload.png")));
        column.items.push_back(store_item("cinfo-bg-storevideo.jpg"));
        // _mediaSectionItems("video") comes with the Video library.
      } else if (id == "game") {
        column.label = "Game";
        column.icon = sys_icon("tex_game.png");
        // Installed titles from the ns provider: one "game" row each, with
        // the NACP name as title, author as the sub line and the cached
        // control-data JPEG as art (no icon = the frame-backdrop placeholder).
        column.items.reserve(options.installed_titles.size());
        for (const installed_title& title : options.installed_titles) {
          xmb_item row;
          row.kind = xmb_item_kind::game;
          row.title = title.name;
          if (row.title.empty()) {
            char fallback[32] = {};
            std::snprintf(fallback, sizeof(fallback), "Title %016llx",
                          static_cast<unsigned long long>(title.application_id));
            row.title = fallback;
          }
          row.sub = title.author;
          row.application_id = title.application_id;
          row.icon.type = icon_ref::kind::art;
          row.icon.path = title.icon_path;
          row.icon.no_icon = title.icon_path.empty();
          column.items.push_back(std::move(row));
        }
        std::stable_sort(column.items.begin(), column.items.end(),
                         [](const xmb_item& a, const xmb_item& b) {
                           const int order = compare_natural(a.title, b.title);
                           if (order != 0) return order < 0;
                           return a.application_id < b.application_id;
                         });
      } else if (id == "network") {
        column.label = "Network";
        column.icon = sys_icon("icon_network.png");
        column.items.push_back(make_placeholder(
            "Online Instruction Manuals", "",
            sys_icon("icon_onlinemanual.png")));
        column.items.push_back(make_placeholder(
            "Remote Play",
            "Use a device that supports remote play (such as a PS Vita or a "
            "PSP\u2122 system) to operate this system over a network. Go to "
            "[Settings] > [Remote Play Settings] > [Register Device] and "
            "register the remote play device.",
            sys_icon("icon_remoteplay.png")));
        column.items.push_back(make_action("inet_browser", "Internet Browser",
                                           "",
                                           sys_icon("icon_browser.png")));
        column.items.push_back(make_action("inet_search", "Internet Search",
                                           "",
                                           sys_icon("icon_inet_search.png")));
        column.items.push_back(make_placeholder(
            "Download Management", "", sys_icon("icon_download.png")));
      } else if (id == "tvvideo") {
        column.label = "TV/Video Services";
        column.icon = sys_icon("icon_tv.png");
        xmb_item channels = make_placeholder("My Channels", "",
                                             sys_icon("mychannels.png"));
        channels.background = "cinfo-bg-whatsnew.jpg";
        column.items.push_back(std::move(channels));
        xmb_item youtube = make_action("youtube", "YouTube", "",
                                       art_icon("./assets/icons/system/youtube.png"));
        youtube.icon.game_art = true;
        youtube.icon.plain_label = true;
        youtube.icon.art_class = "yt-art";
        column.items.push_back(std::move(youtube));
      } else if (id == "psn") {
        column.label = "PlayStation\u00AE\nNetwork";
        if (options.psn_modern) {
          column.cat_label = "PlayStation\u2122Network";
          column.icon = sys_icon("tex_psn.png");
        } else {
          column.cat_label = "PlayStation\u00AE\nNetwork";
          column.icon = sys_icon("psn_sphere.png");
        }
        // _psnItems (auth row, What's New, Trophy Collection, PS Plus, Home,
        // Store) waits for the PSN/account step.
      } else if (id == "friends") {
        column.label = "Friends";
        column.icon = sys_icon("icon_friend.png");
        // _friendsItems (empty until signed in) waits for the PSN step.
      }
      columns.push_back(std::move(column));
    }
    return columns;
  }
}

// ------------------------------------------------------------ custom sections

std::string_view section_mode_id(section_mode mode) noexcept {
  switch (mode) {
    case section_mode::all: return "all";
    case section_mode::album: return "album";
    case section_mode::title: return "title";
    case section_mode::artist: return "artist";
    case section_mode::genre: return "genre";
    case section_mode::track: return "track";
    case section_mode::ryear: return "ryear";
    case section_mode::year: return "year";
    case section_mode::month: return "month";
    case section_mode::format: return "format";
  }
  return "album";
}

std::vector<section_mode> section_type_modes(std::string_view type) {
  if (type == "music") {
    return {section_mode::all, section_mode::album, section_mode::artist,
            section_mode::genre, section_mode::track, section_mode::title,
            section_mode::ryear};
  }
  if (type == "photo") {
    return {section_mode::all, section_mode::month, section_mode::year,
            section_mode::album};
  }
  if (type == "video") {
    return {section_mode::all, section_mode::title, section_mode::month,
            section_mode::album};
  }
  if (type == "game") {
    return {section_mode::all, section_mode::format, section_mode::album};
  }
  return section_type_modes("music");  // TYPE_MODES[type] || TYPE_MODES.music
}

section_mode resolve_section_mode(std::string_view type,
                                  std::string_view requested) {
  for (section_mode mode : section_type_modes(type)) {
    if (section_mode_id(mode) == requested) return mode;
  }
  return section_mode::album;
}

std::string section_type(const section_spec& spec) {
  if (!spec.type.empty()) return spec.type;
  for (const section_node& sub : spec.subs) {
    if (!sub.type.empty()) return sub.type;
  }
  return "game";
}

section_noun section_noun_for(const section_spec& spec) {
  const std::string type = section_type(spec);
  if (!spec.noun.empty()) {
    if (spec.noun.size() == 2) return {spec.noun[0], spec.noun[1]};
  } else {
    for (const section_node& sub : spec.subs) {
      if (sub.noun.size() == 2) return {sub.noun[0], sub.noun[1]};
    }
  }
  if (type == "music") return {"Track", "Tracks"};
  if (type == "photo") return {"Image", "Images"};
  return {"Title", "Titles"};
}

std::vector<content_item> filter_section_entries(const section_spec& spec,
                                                 std::vector<content_item> entries) {
  std::vector<std::string> sub_names;
  for (const section_node& sub : spec.subs) {
    const std::string_view title = trim_ascii(sub.title);
    if (title.empty()) continue;
    sub_names.push_back(lower_utf8(title));
  }
  if (sub_names.empty()) return entries;
  std::vector<content_item> kept;
  kept.reserve(entries.size());
  for (content_item& entry : entries) {
    if (!entry.group.empty()) {
      const std::string group = lower_utf8(entry.group);
      if (std::find(sub_names.begin(), sub_names.end(), group) !=
          sub_names.end()) {
        continue;
      }
    }
    kept.push_back(std::move(entry));
  }
  return kept;
}

xmb_column build_section_column(const section_spec& spec,
                                const section_inputs& inputs,
                                std::string_view requested_mode) {
  build_context ctx;
  ctx.type = section_type(spec);
  ctx.sec_icon = spec.icon;
  ctx.noun = section_noun_for(spec);
  ctx.mode = resolve_section_mode(ctx.type, requested_mode);

  xmb_column column;
  column.id = "sec:" + spec.id;
  column.label = spec.name.empty() ? "Section" : spec.name;
  column.section_id = spec.id;
  column.icon = spec.icon.empty() ? sys_icon("icon_setting.png")
                                  : custom_icon(spec.icon);

  const std::vector<content_item> entries =
      filter_section_entries(spec, inputs.entries);
  column.items.reserve(spec.subs.size() + entries.size());
  for (std::size_t i = 0; i < spec.subs.size(); ++i) {
    static const std::vector<content_item> kNoFiles;
    const std::vector<content_item>& files =
        i < inputs.sub_entries.size() ? inputs.sub_entries[i] : kNoFiles;
    column.items.push_back(sub_item(spec.subs[i], ctx, files));
  }
  std::vector<xmb_item> section_items = section_children(ctx, entries);
  for (xmb_item& item : section_items) {
    column.items.push_back(std::move(item));
  }
  return column;
}

std::vector<xmb_column> apply_sections(
    std::vector<xmb_column> columns,
    const std::vector<placed_section>& sections) {
  if (sections.empty()) return columns;
  std::vector<placed_section> pending = sections;
  for (int guard = 0; !pending.empty() && guard < 30; ++guard) {
    std::vector<placed_section> next;
    for (placed_section& section : pending) {
      if (section.after == "^") {
        columns.insert(columns.begin(), std::move(section.column));
        continue;
      }
      if (section.after.empty()) {
        const std::size_t pos = columns.empty() ? 0 : 1;
        columns.insert(columns.begin() + static_cast<std::ptrdiff_t>(pos),
                       std::move(section.column));
        continue;
      }
      const auto at = std::find_if(
          columns.begin(), columns.end(), [&](const xmb_column& column) {
            return column.id == section.after;
          });
      if (at == columns.end()) {
        next.push_back(std::move(section));
        continue;
      }
      columns.insert(at + 1, std::move(section.column));
    }
    pending = std::move(next);
  }
  for (placed_section& section : pending) {
    columns.push_back(std::move(section.column));
  }
  return columns;
}

}  // namespace maxmb
