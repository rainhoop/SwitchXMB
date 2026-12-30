#include "launcher/library.hpp"

#include "log.hpp"
#include "paths.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace xmb {
namespace {

constexpr const char* kPath = XMB_DATA_DIR "/library.txt";
constexpr const char* kTemp = XMB_DATA_DIR "/library.tmp";

std::uint32_t next_codepoint(const std::string& text, std::size_t& at) {
  const auto byte = [&](std::size_t i) {
    return i < text.size() ? static_cast<unsigned char>(text[i]) : 0u;
  };
  const unsigned first = byte(at);
  int extra = first >= 0xF0 ? 3 : first >= 0xE0 ? 2 : first >= 0xC0 ? 1 : 0;
  std::uint32_t value = extra == 0 ? first : first & (0x3Fu >> extra);
  ++at;
  while (extra-- > 0 && (byte(at) & 0xC0u) == 0x80u) {
    value = (value << 6) | (byte(at) & 0x3Fu);
    ++at;
  }
  return value;
}

std::uint32_t fold(std::uint32_t c) {
  if (c >= 'A' && c <= 'Z') return c + 32;
  if (c >= 0x410 && c <= 0x42F) return c + 32;        // А..Я
  if (c == 0x401 || c == 0x451) return 0x435;         // Ё sorts with е
  if (c >= 0xC0 && c <= 0xDE && c != 0xD7) return c + 32;
  return c;
}

}  // namespace

int compare_names(const std::string& a, const std::string& b) {
  std::size_t i = 0;
  std::size_t j = 0;
  const auto digit = [](char c) { return c >= '0' && c <= '9'; };
  while (i < a.size() && j < b.size()) {
    if (digit(a[i]) && digit(b[j])) {
      std::size_t ei = i;
      std::size_t ej = j;
      while (i < a.size() && a[i] == '0') ++i;
      while (j < b.size() && b[j] == '0') ++j;
      ei = i;
      ej = j;
      while (ei < a.size() && digit(a[ei])) ++ei;
      while (ej < b.size() && digit(b[ej])) ++ej;
      if (ei - i != ej - j) return ei - i < ej - j ? -1 : 1;
      const int order = a.compare(i, ei - i, b, j, ej - j);
      if (order != 0) return order < 0 ? -1 : 1;
      i = ei;
      j = ej;
      continue;
    }
    const std::uint32_t ca = fold(next_codepoint(a, i));
    const std::uint32_t cb = fold(next_codepoint(b, j));
    if (ca != cb) return ca < cb ? -1 : 1;
  }
  if (i < a.size()) return 1;
  if (j < b.size()) return -1;
  return 0;
}

bool name_contains(const std::string& text, const std::string& part) {
  const auto letters = [](const std::string& from) {
    std::u32string out;
    for (std::size_t at = 0; at < from.size();) out += static_cast<char32_t>(fold(next_codepoint(from, at)));
    return out;
  };
  return letters(text).find(letters(part)) != std::u32string::npos;
}

std::string Library::clean_folder_name(const std::string& name) {
  std::string out;
  for (const char c : name) {
    if (static_cast<unsigned char>(c) >= 0x20 && c != '|') out += c;
  }
  const std::size_t first = out.find_first_not_of(' ');
  if (first == std::string::npos) return {};
  return out.substr(first, out.find_last_not_of(' ') - first + 1);
}

void Library::load() {
  *this = Library{};
  std::FILE* file = std::fopen(kPath, "r");
  if (file == nullptr) return;
  char line[1024];
  while (std::fgets(line, sizeof(line), file) != nullptr) {
    line[std::strcspn(line, "\r\n")] = '\0';
    char* value = std::strchr(line, '=');
    if (value == nullptr) continue;
    *value++ = '\0';
    const std::string key(line);
    if (key == "folder") {
      const std::string name = clean_folder_name(value);
      if (!name.empty() &&
          std::find(folders_.begin(), folders_.end(), name) == folders_.end()) {
        folders_.push_back(name);
      }
      continue;
    }
    if (key == "tab" || key == "on") {
      char* rest = std::strchr(value, '|');
      if (rest == nullptr) continue;
      *rest++ = '\0';
      if (key == "on") {
        set_on_tab(value, rest, true);
      } else if (add_tab(value)) {
        tabs_.back().icon = rest;
      }
      continue;
    }
    char* end = nullptr;
    const std::uint64_t id = std::strtoull(value, &end, 16);
    if (id == 0) continue;
    if (key == "favorite") {
      favorites_.insert(id);
    } else if (key == "hidden") {
      hidden_.insert(id);
    } else if (key == "in" && *end == '|') {
      set_folder(id, end + 1);
    }
  }
  std::fclose(file);
}

bool Library::save() const {
  std::FILE* file = std::fopen(kTemp, "w");
  if (file == nullptr) {
    log_line("[xmb] library: cannot write %s", kTemp);
    return false;
  }
  bool ok = std::fputs("# SwitchXMB library\n", file) >= 0;
  const auto id_line = [&](const char* key, std::uint64_t id) {
    ok = std::fprintf(file, "%s=%016llx\n", key,
                      static_cast<unsigned long long>(id)) > 0 && ok;
  };
  for (const std::uint64_t id : favorites_) id_line("favorite", id);
  for (const std::uint64_t id : hidden_) id_line("hidden", id);
  for (const std::string& name : folders_) {
    ok = std::fprintf(file, "folder=%s\n", name.c_str()) > 0 && ok;
  }
  for (const auto& [id, name] : folder_of_) {
    ok = std::fprintf(file, "in=%016llx|%s\n",
                      static_cast<unsigned long long>(id), name.c_str()) > 0 && ok;
  }
  for (const Tab& tab : tabs_) {
    ok = std::fprintf(file, "tab=%s|%s\n", tab.name.c_str(), tab.icon.c_str()) > 0 && ok;
    for (const std::string& row : tab.rows) {
      ok = std::fprintf(file, "on=%s|%s\n", tab.name.c_str(), row.c_str()) > 0 && ok;
    }
  }
  ok = std::fclose(file) == 0 && ok;
  if (!ok) {
    std::remove(kTemp);
    return false;
  }
  std::remove(kPath);
  return std::rename(kTemp, kPath) == 0;
}

std::string Library::folder_of(std::uint64_t id) const {
  const auto found = folder_of_.find(id);
  return found == folder_of_.end() ? std::string{} : found->second;
}

void Library::set_favorite(std::uint64_t id, bool value) {
  value ? (void)favorites_.insert(id) : (void)favorites_.erase(id);
}

void Library::set_hidden(std::uint64_t id, bool value) {
  value ? (void)hidden_.insert(id) : (void)hidden_.erase(id);
}

void Library::set_folder(std::uint64_t id, const std::string& raw) {
  const std::string name = clean_folder_name(raw);
  if (name.empty()) {
    folder_of_.erase(id);
    return;
  }
  if (std::find(folders_.begin(), folders_.end(), name) == folders_.end()) {
    folders_.push_back(name);
  }
  folder_of_[id] = name;
}

bool Library::rename_folder(const std::string& from, const std::string& raw) {
  const std::string to = clean_folder_name(raw);
  const auto found = std::find(folders_.begin(), folders_.end(), from);
  if (to.empty() || found == folders_.end() ||
      std::find(folders_.begin(), folders_.end(), to) != folders_.end()) {
    return false;
  }
  *found = to;
  for (auto& [id, name] : folder_of_) {
    if (name == from) name = to;
  }
  return true;
}

void Library::remove_folder(const std::string& name) {
  std::erase(folders_, name);
  std::erase_if(folder_of_, [&](const auto& entry) { return entry.second == name; });
}

bool Library::Tab::has(const std::string& row) const {
  return std::find(rows.begin(), rows.end(), row) != rows.end();
}

Library::Tab* Library::find_tab(const std::string& name) {
  const auto found = std::find_if(tabs_.begin(), tabs_.end(), [&](const Tab& tab) { return tab.name == name; });
  return found == tabs_.end() ? nullptr : &*found;
}

bool Library::add_tab(const std::string& raw) {
  const std::string name = clean_folder_name(raw);
  if (name.empty() || find_tab(name) != nullptr) return false;
  tabs_.push_back({name, "icon_files_folder", {}});
  return true;
}

bool Library::rename_tab(const std::string& from, const std::string& raw) {
  const std::string to = clean_folder_name(raw);
  Tab* tab = find_tab(from);
  if (tab == nullptr || to.empty() || find_tab(to) != nullptr) return false;
  tab->name = to;
  return true;
}

void Library::remove_tab(const std::string& name) {
  std::erase_if(tabs_, [&](const Tab& tab) { return tab.name == name; });
}

void Library::set_tab_icon(const std::string& name, const std::string& icon) {
  if (Tab* tab = find_tab(name)) tab->icon = icon;
}

void Library::set_on_tab(const std::string& name, const std::string& row, bool value) {
  Tab* tab = find_tab(name);
  if (tab == nullptr || row.empty() || tab->has(row) == value) return;
  value ? tab->rows.push_back(row) : (void)std::erase(tab->rows, row);
}

void Library::sort(std::vector<TitleInfo>& titles, int mode) const {
  std::stable_sort(titles.begin(), titles.end(),
                   [&](const TitleInfo& a, const TitleInfo& b) {
    const bool fa = favorite(a.id);
    const bool fb = favorite(b.id);
    if (fa != fb) return fa;
    if (mode == 0 && a.last_played != b.last_played) return a.last_played > b.last_played;
    if (mode == 2 && a.play_seconds != b.play_seconds) return a.play_seconds > b.play_seconds;
    if (mode == 3) {
      const int order = compare_names(a.author, b.author);
      if (order != 0) return order < 0;
    }
    const int order = compare_names(a.name, b.name);
    return order != 0 ? order < 0 : a.id < b.id;
  });
}

}  // namespace xmb
