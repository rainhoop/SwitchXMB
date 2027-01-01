#pragma once

#include <string>

namespace xmb {

// Persisted launcher settings (sdmc:/switch/SwitchXMB/config.txt, key=value).
// Everything is an int so one table drives loading, saving and defaults.
struct Settings {
  // Theme
  int language = 0;        // 0 system, then as in text.hpp
  int color = -1;          // -1 follows the month, 0..17 fixed, 100 from the theme
  int waves = 0;           // 0 ribbon, 1 silk, 2 threads, 3 aurora, 4 none, 5 tide, 6 dunes, 7 grid,
                           // 8 helix, 9 facets, 10 smoke, 11 petals
  int waves_over = 1;      // waves in front of pictures
  int picture = 0;         // 1 = picture under the waves, see `wallpaper`
  int panels = 0;          // 0 frosted glass, 1 classic
  int day_night = 0;       // 0 clock, 1 day, 2 morning, 3 dusk, 4 evening, 5 night
  int wave_brightness = 100;  // percent
  int wave_speed = 100;       // percent
  int particles = 1;
  int system_font = 1;     // 1 console font (close to the PS3 one), 0 Play, 2.. see TextRenderer
  // Display
  int render_scale = 0;    // 0 auto, else percent (100 / 75 / 50)
  int antialias = 1;
  int status_style = 0;    // 0 frame, 1 large clock, 2 charge ring, 3 charge line
  int battery_percent = 1;
  int hints = 1;
  int startup = 1;         // 0 off, 1 short, 2 full with the warning
  int launch_motion = 1;   // into a game and back: 0 fade, else flight::Kind
  // Date and time
  int clock_24h = 1;
  int date_format = 0;     // 0 D/M, 1 M/D, 2 off
  // Sound (0..3)
  int ui_volume = 2;
  int music_volume = 2;
  int game_music = 1;
  int music_shuffle = 0;
  int music_repeat = 0;    // 0 off, 1 the queue, 2 one song
  int music_in_games = 1;  // goes on in a game, in place of the HOME menu only
  int music_dark = 2;      // with the screen off: 0 no, then at most 1 half an hour, 2 an hour, 3 three, 4 without end
  // Games
  int sort = 0;            // 0 recent, 1 name, 2 play time, 3 publisher
  int app_sort = 1;        // homebrew: 0 last started, 1 name, 2 author, 3 newest file
  int game_view = 1;       // "All games": 0 list, 1 grid, 2 cover flow, 3 small grid, 4 large grid, 5 shelf, 6 names
  int folder_view = 0;     // 0 as above, else the same numbers + 1
  int icon_size = 1;       // of games in lists: 0 small, 1 normal, 2 large
  int game_line = 1;       // under a game: 0 nothing, 1 publisher and time, 2 publisher, 3 time
  int game_art = 1;
  int game_video = 1;      // 0 off, 1 on the right, 2 behind the menu
  int focus_blur = 1;      // 0 off, 1 the other rows step back a little, 2 they fade and the background blurs
  int video_sound = 2;     // 0..3
  int big_cover = 1;       // cover of the focused game on the right: 0 off, 1 large, 2 small
  int auto_art = 1;        // 0 never, 1 SteamGridDB, 2 all sources
  // In place of the HOME menu
  int homebrew_memory = 1; // 1 the memory of a game, 0 of a system window
  int lock_screen = 1;     // after sleep: 0 off, 1 over the menu, 2 over games too
  std::string homebrew_title;  // the game homebrew runs in place of, "" = choose
  // Optional columns
  int menu_scale = 0;      // 1 = large icons and letters, as on the PSP
  int show_photo = 1;
  int show_music = 1;
  int show_apps = 1;
  int rom_tabs = 0;           // tabs of older consoles, for the files in /roms
  int show_trophies = 1;      // the column, once there is an account
  int trophy_news = 1;        // new trophies are shown on the way back to the menu
  int rom_covers = 1;         // looked for on the internet when there is none
  std::string rom_off;        // consoles without a tab, "nes,psp"
  std::string rom_emulators;  // chosen ones, "snes=snes9x,gba=mgba.nro"
  int logs = 1;            // files in logs/, see log_files.hpp
  std::string steamgriddb_key;
  std::string trophy_user;  // retroachievements.org
  std::string trophy_key;
  std::string active_user;
  std::string theme;       // folder of the chosen theme, "" = standard look
  std::string icons;       // "" = of the theme, "standard", or a theme folder
  int update_auto = 1;        // looks for a new version once a day
  int update_day = 0;         // when it last did, in days since 1970
  std::string update_known;   // the newer version it found
  std::string update_later;   // updates that were put off
  std::string wallpaper;   // picture file, "" = background.png in the data folder
};

// Every folder the launcher reads or writes, so that files have a place to go.
void make_folders();

void load_settings(Settings& out);
bool save_settings(const Settings& settings);

// Copies config.txt from the folder of older builds when the
// new folder does not have one yet. Never deletes or overwrites anything.
void migrate_legacy_data();

}  // namespace xmb
