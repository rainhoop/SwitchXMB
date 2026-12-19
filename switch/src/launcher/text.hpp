#pragma once

namespace xmb {

// The languages of the menu, in the order of the setting (0 there follows the
// console). Russian and English stand in the code side by side, the others are
// files: romfs:/lang/<code>.txt, "English text<TAB>translation" per line.
enum Language {
  kRussian = 1, kEnglish, kSpanish, kFrench, kGerman, kItalian, kPortuguese, kPolish, kUkrainian, kJapanese,
  kLanguages,
};

// "ru", "en", ...; the suffix of name_xx in a theme.txt as well.
const char* language_code(int language);
const char* language_name(int language);  // in the language itself

// Reads the file of the language the first time. Main thread only.
void set_language(int language);
int language();

// The text in the current language; English when a translation is missing. The
// pointer stays valid for good. Safe on any thread, does not allocate.
const char* tr(const char* ru, const char* en);

// "%zu titles" and its forms: which of the three a number takes.
enum class Plural { one, few, many };
Plural plural(unsigned long long n);

}  // namespace xmb
