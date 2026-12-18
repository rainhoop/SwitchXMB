#pragma once

#include <string>

namespace xmb {

// Persisted launcher settings (sdmc:/switch/SwitchXMB/config.txt, key=value).
// Everything is an int so one table drives loading, saving and defaults.
struct Settings {
  // Theme
  int language = 0;        // 0 system, 1 Russian, 2 English
  int color = -1;          // -1 follows the month, 0..11 fixed
  int background = 0;      // 0 Original wave, 1 simple waves, 2 gradient, 3 picture
  int day_night = 0;       // 0 clock, 1 day, 2 morning, 3 dusk, 4 evening, 5 night
  int wave_brightness = 100;  // percent
  int wave_speed = 100;       // percent
  int particles = 1;
  int system_font = 1;     // 1 console font (close to the PS3 one), 0 Play
  // Display
  int render_scale = 0;    // 0 auto, else percent (100 / 75 / 50)
  int antialias = 1;
  int status_style = 0;    // 0 frame, 1 plain, 2 strip
  int battery_percent = 1;
  int hints = 1;
  int startup = 1;         // 0 off, 1 short, 2 full with the warning
  // Date and time
  int clock_24h = 1;
  int date_format = 0;     // 0 D/M, 1 M/D, 2 off
  // Sound (0..3)
  int ui_volume = 2;
  int music_volume = 2;
  int game_music = 1;
  // Games
  int sort = 0;            // 0 recent, 1 name, 2 play time, 3 publisher
  int game_view = 1;       // "All games": 0 list, 1 grid, 2 cover flow
  int game_art = 1;
  int steamgriddb = 1;
  // Optional columns
  int show_photo = 0;
  int show_music = 0;
  std::string steamgriddb_key;
  std::string active_user;
};

void load_settings(Settings& out);
bool save_settings(const Settings& settings);

// Copies config / library / lines.qrc from the folder of older builds when the
// new folder does not have them yet. Never deletes or overwrites anything.
void migrate_legacy_data();

}  // namespace xmb
