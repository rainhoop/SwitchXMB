#pragma once

#include <string_view>

// Minimal persisted Switch configuration (stages B1/B3).
//
// The file lives next to the log at sdmc:/switch/OpenXMB/config.txt and is read
// once at startup. It stores the blur quality, the background mode and an
// optional fixed month. The parser ignores unknown keys so later stages can
// extend the format without breaking older files.

enum class blur_quality {
  off = 0,
  simplified,
  full,
};

enum class background_choice {
  original = 0,
  wave,
  captured_wave,
  monthly,
};

// Desktop parity: config::config::day_night_mode in src/config.cppm and
// utils::xmb_effective_day_night_hour() in src/utils.cpp. The Switch port keeps
// the same six values and the same fixed local-hour samples so the gradient
// brightness matches the desktop menu.
enum class day_night_choice {
  automatic = 0,
  day,
  morning,
  dusk,
  evening,
  night,
};

// V10.7: status-bar layouts derived from the reference bars. `classic` is the
// existing glass U-frame; the other stops match the transparent references.
enum class status_bar_style {
  classic = 0,
  plain,
  panel,
  weekday,
  icons,
};

[[nodiscard]] const char* status_bar_style_name(status_bar_style style);
[[nodiscard]] bool parse_status_bar_style(std::string_view text,
                                          status_bar_style& out);

[[nodiscard]] const char* blur_quality_name(blur_quality quality);
[[nodiscard]] bool parse_blur_quality(std::string_view text,
                                      blur_quality& out);

[[nodiscard]] const char* background_choice_name(background_choice choice);
[[nodiscard]] bool parse_background_choice(std::string_view text,
                                            background_choice& out);

[[nodiscard]] const char* day_night_choice_name(day_night_choice choice);
[[nodiscard]] bool parse_day_night_choice(std::string_view text,
                                           day_night_choice& out);
// Desktop utils::xmb_effective_day_night_hour(): automatic follows the console
// clock; the fixed modes sample 13.0 / 6.375 / 18.5 / 19.5 / 22.0 hours.
[[nodiscard]] float effective_day_night_hour(day_night_choice choice,
                                             float local_hour) noexcept;

struct app_config {
  // Desktop parity: the root XMB screen is not blurred; the desktop only
  // blurs the background under a submenu (main_menu::background_blur_px()).
  // ZL cycles off -> simplified -> full. Simplified is the first enabled
  // stop because the full-res pass still needs a hardware 720p measurement.
  blur_quality blur = blur_quality::off;

  // Background selection: original (month gradient + procedural ribbon) and
  // waves (PSP-style month-tinted gradient with layered bands).
  // Captured_wave/monthly remain in the file format for old configs but are
  // migrated to original on load.
  background_choice background = background_choice::original;

  // Month selection: -1 for auto (console clock), 0..11 for fixed month.
  int month = -1;

  // Desktop Day/Night setting. `automatic` follows the console clock; the
  // fixed modes make the monthly gradient brightness deterministic.
  day_night_choice day_night = day_night_choice::automatic;

  // Desktop startup intro/warning. On by default for parity; `startup=off`
  // skips directly to the settled XMB (handy on hardware).
  bool startup = true;

  // v0.1 HOME-menu scope: the Photo / Music / Video columns (media apps) are
  // deferred and hidden by default. `media_categories=on` in config.txt
  // restores the three stub columns in BASE_COLUMNS order.
  bool media_categories = false;

  // Automatic quality reduction: if the 60 Hz vblank is missed for two
  // consecutive one-second windows, lower the render scale one step
  // (1.0 -> 0.75 -> 0.5). Reduction only, never raised back automatically, so
  // a slow scene cannot oscillate. `quality=fixed` disables it; physical X
  // also disables it for the session. Default on: at a healthy 60 fps the
  // average frame time stays below the threshold and nothing changes.
  bool auto_quality = true;

  // Anti-aliasing request. The desktop defaults to 4x MSAA
  // (config.cppm sampleCount = e4), so `aa=auto` (0) resolves to 4x when the
  // driver reports GL_MAX_SAMPLES >= 4. `aa=off` (1) keeps the pre-MSAA path;
  // `aa=2`/`aa=4` pin an explicit count (clamped to the driver maximum).
  int aa_samples = 0;

  // Stage V7: optional SteamGridDB artwork provider. The user pastes their own
  // API key into config.txt; an empty key disables the provider. The key is
  // never logged and is preserved when the launcher saves its settings.
  char steamgriddb_key[96] = {};
  // V10.6: the Settings menu exposes the provider and the key entry, so the
  // artwork can be turned off without deleting the saved key.
  bool steamgriddb_artwork = true;

  // V10.2: "reduced motion" slows the simple Waves clock to 30 % and suppresses
  // the category-change pulse. The three wave_* fields are tuning knobs for
  // hardware, readable from config.txt on the SD card.
  bool reduced_motion = false;
  float wave_speed = 1.0f;
  float wave_amplitude = 1.0f;
  int wave_layers = 4;

  // V10.7: Original background composition. Ribbon and sparkles mirror the
  // desktop theme.waves/theme.particles switches; glow is a brightness
  // multiplier (0.6..1.4); speed scales the ribbon clock (0.5..1.5).
  bool original_ribbon = true;
  bool original_sparkles = true;
  float original_glow = 1.0f;
  float original_speed = 1.0f;

  // V10.7: status-bar style. `classic` keeps the existing clock/battery frame.
  status_bar_style status_style = status_bar_style::classic;
};

// Reads sdmc:/switch/OpenXMB/config.txt. Missing file keeps the defaults and
// logs that fact; malformed values keep the previous value.
void load_app_config(app_config& config);

// Writes the current values. Called outside the render loop: immediately from
// hotkeys, on Apply from the options menu, and once on exit for a preview that
// was still staged.
void save_app_config(const app_config& config);
