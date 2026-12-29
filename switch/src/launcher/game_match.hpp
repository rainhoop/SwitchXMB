#pragma once

#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace xmb {

// How the name of a game in a store or an artwork site fits the wanted one.
enum class GameMatch {
  same,     // the same name
  edition,  // the same game, sold with more words: "Deluxe Edition"
  related,  // one name begins with the other: usually another game of the series
  other,
};

namespace match {

// Lower-case words; signs only separate them, "II" is 2, other scripts stay as they are.
inline std::vector<std::string> words(std::string_view name) {
  static constexpr std::array<std::string_view, 3> kMarks{"™", "®", "©"};
  static constexpr std::array<std::string_view, 9> kRoman{"ii", "iii", "iv", "v", "vi", "vii", "viii", "ix", "xii"};
  static constexpr std::array<std::string_view, 9> kArabic{"2", "3", "4", "5", "6", "7", "8", "9", "12"};
  std::vector<std::string> out;
  std::string word;
  const auto close = [&] {
    if (word.empty()) return;
    // A name of one word is not a number: "V", "IX".
    if (!out.empty()) {
      for (std::size_t n = 0; n < kRoman.size(); ++n) {
        if (word == kRoman[n]) word = kArabic[n];
      }
    }
    out.push_back(std::move(word));
    word.clear();
  };
  for (std::size_t at = 0; at < name.size();) {
    const auto mark = std::find_if(kMarks.begin(), kMarks.end(), [&](std::string_view m) { return name.substr(at).starts_with(m); });
    if (mark != kMarks.end()) {
      at += mark->size();
      continue;
    }
    // Typographic dashes and quotes, U+2010..U+201F.
    if (name.substr(at).starts_with("\xE2\x80") && at + 2 < name.size()) {
      const auto last = static_cast<unsigned char>(name[at + 2]);
      if (last < 0x98 || last > 0x99) close();  // an apostrophe does not end a word
      at += 3;
      continue;
    }
    const char c = name[at++];
    if (c >= 'A' && c <= 'Z') {
      word += static_cast<char>(c + 32);
    } else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || (static_cast<unsigned char>(c) & 0x80U) != 0) {
      word += c;
    } else if (c == '&') {
      close();
      out.emplace_back("and");
    } else if (c != '\'') {
      close();
    }
  }
  close();
  return out;
}

inline std::string joined(const std::vector<std::string>& words) {
  std::string out;
  for (const std::string& word : words) out += word;
  return out;
}

// Words that only say how the same game is sold.
inline bool names_an_edition(const std::vector<std::string>& words, std::size_t from) {
  static constexpr std::array<std::string_view, 7> kLast{"edition", "version", "remastered", "remaster", "hd", "goty", "bundle"};
  static constexpr std::array<std::string_view, 17> kAny{
      "for", "nintendo", "switch", "deluxe", "complete", "definitive", "ultimate", "enhanced", "special",
      "standard", "digital", "gold", "premium", "the", "and", "game", "collectors"};
  if (from >= words.size()) return false;
  if (std::find(kLast.begin(), kLast.end(), words.back()) != kLast.end()) return true;
  return std::all_of(words.begin() + static_cast<std::ptrdiff_t>(from), words.end(), [](const std::string& word) {
    return std::find(kAny.begin(), kAny.end(), word) != kAny.end();
  });
}

}  // namespace match

inline GameMatch match_games(std::string_view wanted, std::string_view found) {
  const std::vector<std::string> a = match::words(wanted);
  const std::vector<std::string> b = match::words(found);
  if (a.empty() || b.empty()) return GameMatch::other;
  if (match::joined(a) == match::joined(b)) return GameMatch::same;
  const std::vector<std::string>& shorter = a.size() < b.size() ? a : b;
  const std::vector<std::string>& longer = a.size() < b.size() ? b : a;
  if (!std::equal(shorter.begin(), shorter.end(), longer.begin(), longer.begin() + static_cast<std::ptrdiff_t>(shorter.size()))) {
    // Both are editions of one game: "X Deluxe Edition" and "X Complete Edition".
    std::size_t common = 0;
    while (common < shorter.size() && shorter[common] == longer[common]) ++common;
    if (common > 0 && match::names_an_edition(a, common) && match::names_an_edition(b, common)) return GameMatch::edition;
    return common * 2 > shorter.size() ? GameMatch::related : GameMatch::other;
  }
  if (shorter.size() == longer.size()) return GameMatch::other;
  return match::names_an_edition(longer, shorter.size()) ? GameMatch::edition : GameMatch::related;
}

}  // namespace xmb
