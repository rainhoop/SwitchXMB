#include "launcher/text.hpp"

#include "log.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace xmb {
namespace {

struct Table {
  std::string data;  // the texts one after another, each ends with a zero
  std::unordered_map<std::string_view, const char*> texts;
};

constexpr std::array<std::pair<const char*, const char*>, kLanguages> kNames{{
    {"en", "English"}, {"ru", "Русский"}, {"en", "English"}, {"es", "Español"}, {"fr", "Français"},
    {"de", "Deutsch"}, {"it", "Italiano"}, {"pt", "Português (Brasil)"}, {"pl", "Polski"},
    {"uk", "Українська"}, {"ja", "日本語"},
}};

// Tables are never freed: texts of the last language may still be in use.
std::array<std::unique_ptr<Table>, kLanguages> g_tables;
std::atomic<const Table*> g_table{nullptr};
std::atomic<int> g_language{kRussian};

// The files write line breaks and quotes the way the sources do.
void add_text(std::string& out, std::string_view text) {
  for (std::size_t i = 0; i < text.size(); ++i) {
    if (text[i] == '\\' && i + 1 < text.size()) {
      ++i;
      out += text[i] == 'n' ? '\n' : text[i];
    } else {
      out += text[i];
    }
  }
  out += '\0';
}

std::unique_ptr<Table> read_table(const char* code) {
  auto table = std::make_unique<Table>();
  std::ifstream file(std::string("romfs:/lang/") + code + ".txt", std::ios::binary);
  if (!file) {
    log_line("[xmb] no translation file for %s", code);
    return table;
  }
  const std::string all((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  table->data.reserve(all.size() + 1);  // never longer than the file, so nothing moves
  std::size_t at = 0;
  while (at < all.size()) {
    std::size_t end = all.find('\n', at);
    if (end == std::string::npos) end = all.size();
    std::string_view line(all.data() + at, end - at);
    at = end + 1;
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    const std::size_t tab = line.find('\t');
    if (line.empty() || line[0] == '#' || tab == std::string_view::npos || tab + 1 == line.size()) continue;
    const std::size_t key = table->data.size();
    add_text(table->data, line.substr(0, tab));
    const std::size_t value = table->data.size();
    add_text(table->data, line.substr(tab + 1));
    table->texts.emplace(std::string_view(table->data.data() + key, value - key - 1), table->data.data() + value);
  }
  log_line("[xmb] language %s: %zu texts", code, table->texts.size());
  return table;
}

}  // namespace

const char* language_code(int language) {
  return language > 0 && language < kLanguages ? kNames[static_cast<std::size_t>(language)].first : "en";
}

const char* language_name(int language) {
  return language > 0 && language < kLanguages ? kNames[static_cast<std::size_t>(language)].second : "English";
}

void set_language(int language) {
  if (language <= 0 || language >= kLanguages) language = kEnglish;
  const Table* table = nullptr;
  if (language > kEnglish) {
    auto& kept = g_tables[static_cast<std::size_t>(language)];
    if (!kept) kept = read_table(language_code(language));
    table = kept.get();
  }
  g_table.store(table, std::memory_order_release);
  g_language.store(language, std::memory_order_release);
}

int language() { return g_language.load(std::memory_order_acquire); }

const char* tr(const char* ru, const char* en) {
  if (language() == kRussian) return ru;
  const Table* table = g_table.load(std::memory_order_acquire);
  if (table == nullptr) return en;
  const auto found = table->texts.find(std::string_view(en));
  return found == table->texts.end() ? en : found->second;
}

Plural plural(unsigned long long n) {
  const unsigned long long ones = n % 10;
  const unsigned long long tens = n % 100;
  const bool teen = tens >= 11 && tens <= 14;
  switch (language()) {
    case kRussian:
    case kUkrainian:
      if (ones == 1 && !teen) return Plural::one;
      return ones >= 2 && ones <= 4 && !teen ? Plural::few : Plural::many;
    case kPolish:
      if (n == 1) return Plural::one;
      return ones >= 2 && ones <= 4 && !teen ? Plural::few : Plural::many;
    case kFrench:
    case kPortuguese: return n <= 1 ? Plural::one : Plural::many;
    default: return n == 1 ? Plural::one : Plural::many;
  }
}

}  // namespace xmb
