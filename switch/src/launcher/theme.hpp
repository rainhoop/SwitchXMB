#pragma once

#include <array>
#include <string>
#include <vector>

namespace xmb {

using Rgb = std::array<float, 3>;

// One background colour: the light at the bottom and the dark it fades into.
struct Swatch {
  const char* ru;
  const char* en;
  Rgb top;
  Rgb bottom;
};

// The first twelve follow the months (index 0 = January), the rest are extra.
int swatch_count();
const Swatch& swatch(int index);

constexpr int kColorByMonth = -1;
constexpr int kColorOfTheme = 100;

// 0 = day, 1 = night, with soft changes in the morning and the evening.
float night_amount(float hour);
// Cloth colour that suits a background.
Rgb wave_light(const Rgb& bottom);
bool parse_color(const std::string& text, Rgb& out);

// A theme is a folder with theme.txt (key=value) and optional files:
//   background.png|jpg, preview.png, icons/<name>.png, sounds/<name>.ogg
// Values left out of theme.txt do not change the user's settings.
struct Theme {
  std::string path;     // folder, "" = no theme
  std::string name;
  std::string author;
  bool has_colors = false;
  Rgb top{};
  Rgb bottom{};
  bool has_wave = false;
  Rgb wave{};
  Rgb ink{1.0f, 1.0f, 1.0f};  // text and icons
  int waves = -1;       // Settings::waves
  int speed = -1;       // percent
  int brightness = -1;  // percent
  int sparks = -1;
  int panels = -1;
  int status = -1;
  std::string picture;  // full path, "" = none
  std::string preview;  // picture for the theme list, "" = none
  bool ps3 = false;     // unpacked from a .p3t file
  bool icons = false;
  bool color_icons = false;  // the icons are full-colour pictures, not white glyphs
  std::string icon_set;      // icons of another theme folder, "standard", "" = own
  std::string moving;        // moving background of a PS3 theme, "" = none
  std::string scene;         // 3D scene of a PS3 theme, "" = none
  bool sounds = false;
};

Theme load_theme(const std::string& folder, const std::string& language);
// Built-in themes first, then the user's folders.
std::vector<Theme> list_themes(const std::string& language);
// Writes a theme folder; returns its path or "" on failure.
std::string save_theme(const Theme& theme);

}  // namespace xmb
