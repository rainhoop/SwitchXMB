#include "launcher/theme.hpp"

#include "launcher/library.hpp"
#include "paths.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <dirent.h>
#include <fstream>
#include <sys/stat.h>

namespace xmb {
namespace {

constexpr std::array<Swatch, 18> kSwatches{{
    {"Золотой", "Gold", {0.36f, 0.25f, 0.03f}, {0.86f, 0.68f, 0.20f}},
    {"Лаймовый", "Lime", {0.13f, 0.25f, 0.03f}, {0.46f, 0.68f, 0.18f}},
    {"Розовый", "Rose", {0.34f, 0.09f, 0.20f}, {0.86f, 0.42f, 0.58f}},
    {"Зелёный", "Green", {0.01f, 0.16f, 0.04f}, {0.11f, 0.50f, 0.13f}},
    {"Фиолетовый", "Violet", {0.11f, 0.05f, 0.25f}, {0.43f, 0.28f, 0.70f}},
    {"Бирюзовый", "Turquoise", {0.01f, 0.13f, 0.12f}, {0.07f, 0.53f, 0.44f}},
    {"Голубой", "Sky", {0.03f, 0.17f, 0.31f}, {0.24f, 0.58f, 0.80f}},
    {"Пурпурный", "Magenta", {0.21f, 0.03f, 0.27f}, {0.66f, 0.28f, 0.72f}},
    {"Янтарный", "Amber", {0.33f, 0.14f, 0.01f}, {0.87f, 0.52f, 0.11f}},
    {"Коричневый", "Brown", {0.10f, 0.05f, 0.02f}, {0.42f, 0.27f, 0.19f}},
    {"Красный", "Red", {0.23f, 0.01f, 0.02f}, {0.77f, 0.12f, 0.15f}},
    {"Серебряный", "Silver", {0.20f, 0.21f, 0.23f}, {0.53f, 0.55f, 0.58f}},
    {"Чёрный", "Black", {0.00f, 0.00f, 0.00f}, {0.10f, 0.10f, 0.11f}},
    {"Синий", "Blue", {0.02f, 0.04f, 0.28f}, {0.16f, 0.29f, 0.86f}},
    {"Изумруд", "Emerald", {0.00f, 0.06f, 0.06f}, {0.00f, 0.33f, 0.27f}},
    {"Полночь", "Midnight", {0.01f, 0.02f, 0.07f}, {0.08f, 0.13f, 0.33f}},
    {"Вишня", "Cherry", {0.09f, 0.00f, 0.05f}, {0.45f, 0.05f, 0.21f}},
    {"Сталь", "Steel", {0.05f, 0.08f, 0.11f}, {0.24f, 0.34f, 0.42f}},
}};

bool is_file(const std::string& path) {
  struct stat info{};
  return stat(path.c_str(), &info) == 0 && !S_ISDIR(info.st_mode);
}

bool is_folder(const std::string& path) {
  struct stat info{};
  return stat(path.c_str(), &info) == 0 && S_ISDIR(info.st_mode);
}

int one_of(const std::string& value, std::initializer_list<const char*> names) {
  int index = 0;
  for (const char* name : names) {
    if (value == name) return index;
    ++index;
  }
  return -1;
}

std::vector<std::string> folders_in(const std::string& root) {
  std::vector<std::string> out;
  DIR* dir = opendir(root.c_str());
  if (dir == nullptr) return out;
  while (const dirent* entry = readdir(dir)) {
    const std::string name = entry->d_name;
    if (!name.empty() && name.front() != '.' && is_file(root + "/" + name + "/theme.txt")) {
      out.push_back(name);
    }
  }
  closedir(dir);
  std::sort(out.begin(), out.end(), [](const std::string& a, const std::string& b) {
    return compare_names(a, b) < 0;
  });
  return out;
}

constexpr std::initializer_list<const char*> kWaves{"ribbon", "silk",  "threads", "aurora",
                                                    "none",   "tide",  "dunes",   "pulse",
                                                    "helix",  "bend",  "smoke",   "breeze"};
constexpr std::initializer_list<const char*> kPanels{"glass", "classic"};
constexpr std::initializer_list<const char*> kStatus{"frame", "clock", "ring", "line"};

}  // namespace

int swatch_count() { return static_cast<int>(kSwatches.size()); }

const Swatch& swatch(int index) {
  return kSwatches[static_cast<std::size_t>(std::clamp(index, 0, swatch_count() - 1))];
}

float night_amount(float hour) {
  hour = std::fmod(std::fmod(hour, 24.0f) + 24.0f, 24.0f);
  if (hour < 5.0f || hour >= 21.0f) return 1.0f;
  if (hour < 8.0f) return 1.0f - (hour - 5.0f) / 3.0f;
  if (hour < 17.0f) return 0.0f;
  return (hour - 17.0f) / 4.0f;
}

Rgb wave_light(const Rgb& bottom) {
  const float strongest = std::max({bottom[0], bottom[1], bottom[2], 0.02f});
  const float weakest = std::min({bottom[0], bottom[1], bottom[2]});
  // Dark and grey backgrounds get a calmer, whiter cloth.
  const float vivid = (strongest - weakest) / strongest;
  Rgb out{};
  for (std::size_t i = 0; i < 3; ++i) {
    const float full = bottom[i] / strongest;
    out[i] = std::min(1.0f, full * (0.80f * vivid) + (1.0f - 0.72f * vivid));
  }
  return out;
}

bool parse_color(const std::string& text, Rgb& out) {
  if (text.size() != 7 || text[0] != '#') return false;
  char* end = nullptr;
  const unsigned long value = std::strtoul(text.c_str() + 1, &end, 16);
  if (*end != '\0') return false;
  out = {static_cast<float>(value >> 16 & 0xFF) / 255.0f,
         static_cast<float>(value >> 8 & 0xFF) / 255.0f, static_cast<float>(value & 0xFF) / 255.0f};
  return true;
}

Theme load_theme(const std::string& folder, const std::string& language) {
  Theme theme;
  if (folder.empty()) return theme;
  std::ifstream file(folder + "/theme.txt");
  if (!file) return theme;
  theme.path = folder;
  theme.name = folder.substr(folder.rfind('/') + 1);
  bool top = false;
  bool bottom = false;
  std::string line;
  while (std::getline(file, line)) {
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
    const std::size_t split = line.find('=');
    if (split == std::string::npos || line[0] == '#') continue;
    const std::string key = line.substr(0, split);
    const std::string value = line.substr(split + 1);
    const auto percent = [&](int low, int high) {
      return std::clamp(std::atoi(value.c_str()), low, high);
    };
    if (key == "name" || key == "name_" + language) theme.name = value;
    if (key == "author") theme.author = value;
    if (key == "top") top = parse_color(value, theme.top);
    if (key == "bottom") bottom = parse_color(value, theme.bottom);
    if (key == "wave") theme.has_wave = parse_color(value, theme.wave);
    if (key == "ink") parse_color(value, theme.ink);
    if (key == "waves") {  // three shapes had other names in 1.3
      const std::string now = value == "grid" ? "pulse" : value == "facets" ? "bend" : value == "petals" ? "breeze" : value;
      theme.waves = one_of(now, kWaves);
    }
    if (key == "speed") theme.speed = percent(0, 200);
    if (key == "brightness") theme.brightness = percent(40, 140);
    if (key == "sparks") theme.sparks = value == "1" ? 1 : 0;
    if (key == "panels") theme.panels = one_of(value, kPanels);
    if (key == "status") theme.status = one_of(value, kStatus);
    if (key == "icons") theme.color_icons = value == "color";
    if (key == "icon_set") theme.icon_set = value;
    if (key == "source") theme.ps3 = value == "ps3";
  }
  theme.has_colors = top && bottom;
  for (const char* name : {"/background.png", "/background.jpg", "/background.jpeg"}) {
    if (theme.picture.empty() && is_file(folder + name)) theme.picture = folder + name;
  }
  theme.preview = is_file(folder + "/preview.png") ? folder + "/preview.png" : theme.picture;
  if (is_file(folder + "/background.anim")) theme.moving = folder + "/background.anim";
  if (is_file(folder + "/background.scene")) theme.scene = folder + "/background.scene";
  theme.icons = is_folder(folder + "/icons");
  theme.sounds = is_folder(folder + "/sounds");
  return theme;
}

std::vector<Theme> list_themes(const std::string& language) {
  std::vector<Theme> out;
  for (const char* root : {"romfs:/themes", kThemeDir}) {
    for (const std::string& name : folders_in(root)) {
      out.push_back(load_theme(std::string(root) + "/" + name, language));
    }
  }
  return out;
}

std::string save_theme(const Theme& theme) {
  const std::string folder = std::string(kThemeDir) + "/" + Library::clean_folder_name(theme.name);
  mkdir(kThemeDir, 0777);
  mkdir(folder.c_str(), 0777);
  std::FILE* file = std::fopen((folder + "/theme.txt").c_str(), "w");
  if (file == nullptr) return {};
  const auto hex = [&](const char* key, const Rgb& c) {
    std::fprintf(file, "%s=#%02x%02x%02x\n", key, static_cast<int>(std::lround(c[0] * 255.0f)),
                 static_cast<int>(std::lround(c[1] * 255.0f)),
                 static_cast<int>(std::lround(c[2] * 255.0f)));
  };
  std::fprintf(file, "name=%s\n", theme.name.c_str());
  hex("top", theme.top);
  hex("bottom", theme.bottom);
  if (theme.has_wave) hex("wave", theme.wave);
  hex("ink", theme.ink);
  const auto word = [&](const char* key, int value, std::initializer_list<const char*> names) {
    if (value >= 0 && value < static_cast<int>(names.size())) {
      std::fprintf(file, "%s=%s\n", key, names.begin()[value]);
    }
  };
  word("waves", theme.waves, kWaves);
  std::fprintf(file, "speed=%d\nbrightness=%d\nsparks=%d\n", theme.speed, theme.brightness,
               theme.sparks);
  word("panels", theme.panels, kPanels);
  word("status", theme.status, kStatus);
  if (!theme.icon_set.empty()) std::fprintf(file, "icon_set=%s\n", theme.icon_set.c_str());
  return std::fclose(file) == 0 ? folder : std::string{};
}

}  // namespace xmb
