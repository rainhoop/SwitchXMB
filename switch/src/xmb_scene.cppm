// Pure XMB scene state and layout for the Switch port (step 5c-1).
//
// This is the root_scene logic from src/xmb/presentation/root_scene.cppm,
// generalised to the eight desktop categories. It contains no rendering, no
// Vulkan/GL names and no platform dependencies: the crossbar/rail math, easing
// and transition timings are the desktop values copied as-is.
//
// Stage A3: the Games rail is fed by a deterministic fake installed-title
// provider (0/1/5/50/500 titles, long and multilingual names). Real title
// enumeration replaces the fake entries in stage C1. The effect-heavy desktop
// layers (glass, blur, captured wave, monthly background) are not part of this
// module; scene sampling only produces flat quads and text anchors.

module;

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <limits>
#include <span>
#include <string_view>

export module openxmb.switch_scene;

export namespace openxmb::switch_port {

// Desktop root_scene constants (logical 1920x1080 coordinates).
inline constexpr double kCategoryBaselineY = 289.0;
inline constexpr double kActiveCategoryX = 566.0;
inline constexpr double kCategorySpacing = 203.0;
inline constexpr double kActiveCategoryIconExtent = 180.0;
inline constexpr double kInactiveCategoryIconExtent = 117.0;
inline constexpr double kCategoryLabelY = 342.0;
inline constexpr double kCategoryLabelSize = 20.0;
inline constexpr double kItemFocusY = 515.0;
inline constexpr double kItemPitch = 80.0;
inline constexpr double kSelectedToNextPadding = 87.0;
inline constexpr double kItemIconX = 566.0;
// PS3 inactive row icons read about half the focused tile height. The bundled
// icon PNGs keep a 128 px canvas around a 60-110 px glyph, so 104 extent draws
// a ~70 px glyph, matching the reference rail.
inline constexpr double kInactiveItemIconExtent = 104.0;
inline constexpr double kActiveItemIconExtent = 180.0;
inline constexpr double kItemLabelX = 683.0;
inline constexpr double kInactiveItemLabelSize = 30.0;
inline constexpr double kActiveItemLabelSize = 34.0;
inline constexpr double kActiveItemScaleTier = 1.3;
inline constexpr double kInactiveItemScaleTier = 0.833;
inline constexpr double kFocusAlpha = 1.0;
// PS3 reference (20_users_rail.png): the focused row is pure white while every
// other label, icon and value sits near two-thirds opacity. The earlier 1.0
// made every row read as focused; 0.62 restores the XMB depth without the
// washed-out look the old 0.48 had over the grey wallpaper.
inline constexpr double kInactiveItemAlpha = 0.62;
inline constexpr double kCategoryTransitionSeconds = 0.250;
inline constexpr double kItemTransitionSeconds = 0.200;

// Stage V6: restore the original XMB category order, but only publish rails
// that have a real Switch action. Users/Settings/Photo/Music/Video/Game/Network
// match the desktop root; TV / Video Services is omitted because the Switch has
// no TV tuner or video-service applet.
inline constexpr std::size_t kMaxCategories = 8;
// Catalogue capacity, not the number of rows drawn in one frame. The Games
// rail holds up to 500 installed titles; scene_snapshot only carries the
// visible window (kMaxVisibleItems) so sampling stays cheap.
inline constexpr std::size_t kMaxItems = 512;
inline constexpr std::size_t kMaxVisibleItems = 10;
inline constexpr std::size_t kUsersCategoryIndex = 0;
inline constexpr std::size_t kSettingsCategoryIndex = 1;
// V10.7: the PS3-style "Theme Settings" rail holds every theme/display value.
inline constexpr std::size_t kThemeCategoryIndex = 2;
inline constexpr std::size_t kPhotoCategoryIndex = 3;
inline constexpr std::size_t kMusicCategoryIndex = 4;
inline constexpr std::size_t kVideoCategoryIndex = 5;
inline constexpr std::size_t kGamesCategoryIndex = 6;
inline constexpr std::size_t kNetworkCategoryIndex = 7;
// Rows above the focused item that can be visible: the rail anchors the
// focused row at kItemFocusY and the two rows above it sit at 120/40 px.
inline constexpr std::size_t kVisibleRowsAbove = 2;

// Real action performed when the user activates an item. `none` is used by the
// installed-title rail, whose launch path waits for real title enumeration.
enum class item_action {
  none = 0,
  cycle_background,
  cycle_blur,
  cycle_day_night,
  cycle_render_scale,
  cycle_month,
  toggle_status_bar,
  toggle_hints,
  toggle_glass,
  launch_title,
  exit_app,
  // Stage V6: Switch-specific library applets and profile actions. New values
  // are appended so the V4 harness keeps its stable launch_title action number.
  open_album,
  open_controller_settings,
  launch_home,
  select_user,
  create_user,
  edit_user_icon,
  edit_user_nickname,
  play_track,
  open_browser,
  // V10.2: simple-Waves "reduced motion" toggle.
  toggle_motion,
  // V10.6: user-facing customisation of the simple Waves background and the
  // optional SteamGridDB artwork provider.
  cycle_wave_speed,
  cycle_wave_amplitude,
  cycle_wave_layers,
  toggle_steamgriddb,
  set_steamgriddb_key,
  // V10.7: Theme Settings rail, background-specific original-wave knobs, the
  // XMB settings shortcut and the status-bar style selector.
  open_theme_settings,
  cycle_original_glow,
  cycle_original_speed,
  toggle_original_ribbon,
  toggle_original_sparkles,
  cycle_status_style,
};

// Stage V8: number of values in `item_action` (none .. cycle_status_style).
// Kept in sync with the enum above and asserted below.
inline constexpr std::size_t kItemActionCount = 32;
static_assert(static_cast<std::size_t>(item_action::cycle_status_style) + 1 ==
                  kItemActionCount,
              "kItemActionCount must match the item_action enum");

// Right-side context menu ("Options" in the PS3 XMB). Cycles and toggles expose
// every value; one-shot actions expose a single verb. Background exposes only
// the two user-facing modes: Original and simple XMB waves. Labels are English
// keys and go through translate() at startup, never in the render loop.
[[nodiscard]] std::size_t action_option_count(item_action action) noexcept;
[[nodiscard]] std::string_view action_option_label(item_action action,
                                                   std::size_t index) noexcept;
// True for cycles and toggles whose current option is a visible value (the
// PS3 XMB prints it right-aligned on the row); one-shot verbs return false.
[[nodiscard]] bool item_action_has_value(item_action action) noexcept;

// UI language. On the console the port follows the system language (stage
// V3); the headless harness can force either table. Only English and Russian
// have strings today, and every other system language falls back to English.
enum class ui_language { english, russian };

[[nodiscard]] ui_language current_ui_language() noexcept;
void set_ui_language(ui_language language) noexcept;
// Startup-only dictionary lookup (linear, no allocation). Unknown keys return
// the English text unchanged, so game titles and future labels stay safe.
[[nodiscard]] std::string_view translate(std::string_view english) noexcept;

// V10.7: some Theme Settings rows only make sense for one background. The
// scene filters the theme rail on this flag, so switching Background removes
// the other mode's rows instead of leaving dead knobs on screen.
enum class item_visibility {
  always = 0,
  original_only,
  waves_only,
};

struct item_definition {
  std::string_view label;
  std::string_view description;
  std::string_view icon_path;
  item_action action = item_action::none;
  item_visibility visibility = item_visibility::always;
};

struct category_definition {
  std::string_view label;
  std::string_view icon_path;
  std::span<const item_definition> items;
};

// --- Fake installed-title provider (stage A3, replaced in C1) --------------
//
// The Switch HOME replacement lists installed titles. Until title enumeration
// lands, this fixed-capacity catalogue produces deterministic entries with
// long and multilingual names. It uses static storage only: no heap, and the
// render loop only reads string_views that were created during startup.
inline constexpr std::size_t kTitleCapacity = 500;
// Real NACP names can be 0x200 bytes each; a full 500-title board with author
// and cached-icon paths needs roughly 400 KB of static arena.
inline constexpr std::size_t kTitleArenaBytes = 1024 * 1024;
inline constexpr std::size_t kDefaultFakeTitleCount = 12;

struct installed_title {
  item_definition item;
  std::string_view cover_path;
  std::uint64_t application_id = 0;
};

// Platform-neutral description of a real installed application. main.cpp fills
// it from libnx ns/NACP; the scene copies every string into its own arena.
struct installed_title_input {
  std::string_view name;
  std::string_view author;
  std::string_view icon_path;
  std::uint64_t application_id = 0;
};

struct fake_title_template {
  std::string_view name;
  std::string_view description;
};

inline constexpr std::array<fake_title_template, 12> kFakeTitleTemplates{{
    {"Astral Drift", "Pilot a light sail through the outer ring"},
    {"Северный ветер", "Приключение на краю полярной ночи"},
    {"星の旅人 ～Hoshi no Tabibito～", "星の海を渡る小さな冒険"},
    {"The Incredibly Long Adventure of Captain Mira and the Clockwork Moon",
     "A very long title used to test label overflow and clipping in the rail"},
    {"Lumen Vale", "Build a quiet village under the aurora"},
    {"Космическая одиссея «Восток»",
     "Исследуйте заброшенную орбитальную станцию"},
    {"月光下的旅店", "在安静的湖边经营一家旅店"},
    {"Pixel Harvest", "Grow, trade and cook on a tiny island"},
    {"Neon Comet", "Race through the city's light trails"},
    {"Звёздный сад", "Выращивайте сад на маленькой планете"},
    {"こんにちは、宇宙！", "日本語の長いタイトルと説明のサンプルです"},
    {"Orbit & Ember", "A cooperative survival story in low gravity"},
}};

inline constexpr std::array<std::string_view, 8> kFakeTitleIcons{{
    "romfs:/icons/homebrew/icon_homebrew_0.png",
    "romfs:/icons/homebrew/icon_homebrew_1.png",
    "romfs:/icons/homebrew/icon_homebrew_2.png",
    "romfs:/icons/homebrew/icon_homebrew_3.png",
    "romfs:/icons/homebrew/icon_homebrew_4.png",
    "romfs:/icons/homebrew/icon_homebrew_5.png",
    "romfs:/icons/homebrew/icon_homebrew_6.png",
    "romfs:/icons/homebrew/icon_homebrew_7.png",
}};

inline constexpr std::array<std::string_view, 8> kFakeTitleCovers{{
    "romfs:/covers/cover_0.png", "romfs:/covers/cover_1.png",
    "romfs:/covers/cover_2.png", "romfs:/covers/cover_3.png",
    "romfs:/covers/cover_4.png", "romfs:/covers/cover_5.png",
    "romfs:/covers/cover_6.png", "romfs:/covers/cover_7.png",
}};

class title_board {
 public:
  title_board() noexcept { reset_fake(kDefaultFakeTitleCount); }

  // Real installed titles replace the deterministic fake board. Called once at
  // startup before any label is shaped.
  void begin_real() noexcept {
    real_mode_ = true;
    count_ = 0;
    arena_used_ = 0;
  }

  [[nodiscard]] bool add_real(const installed_title_input &input) noexcept {
    if (!real_mode_ || count_ >= kTitleCapacity || input.name.empty()) {
      return false;
    }
    const std::string_view name = store(input.name);
    const std::string_view author = store(input.author);
    const std::string_view icon = store(input.icon_path);
    if (name.empty() || (!input.author.empty() && author.empty()) ||
        (!input.icon_path.empty() && icon.empty())) {
      return false;
    }
    titles_[count_] = {
        .item = {name, author, icon,
                 input.application_id != 0 ? item_action::launch_title
                                           : item_action::none},
        .cover_path = {},
        .application_id = input.application_id,
    };
    ++count_;
    return true;
  }

  void reset_fake(std::size_t count) noexcept {
    real_mode_ = false;
    count_ = std::min(count, kTitleCapacity);
    arena_used_ = 0;
    for (std::size_t index = 0; index < count_; ++index) {
      const fake_title_template &entry =
          kFakeTitleTemplates[index % kFakeTitleTemplates.size()];
      char name[192] = {};
      char description[224] = {};
      if (index < kFakeTitleTemplates.size()) {
        std::snprintf(name, sizeof(name), "%.*s",
                      static_cast<int>(entry.name.size()), entry.name.data());
        std::snprintf(description, sizeof(description), "%.*s",
                      static_cast<int>(entry.description.size()),
                      entry.description.data());
      } else {
        std::snprintf(name, sizeof(name), "%.*s %03zu",
                      static_cast<int>(entry.name.size()), entry.name.data(),
                      index + 1);
        std::snprintf(description, sizeof(description), "%.*s · %03zu",
                      static_cast<int>(entry.description.size()),
                      entry.description.data(), index + 1);
      }
      const std::string_view name_view = store(name);
      const std::string_view description_view = store(description);
      if (name_view.empty() || description_view.empty()) {
        // Arena exhausted: keep the entries that were already generated.
        count_ = index;
        break;
      }
      const std::size_t icon = index % kFakeTitleIcons.size();
      titles_[index] = {
          .item = {name_view, description_view, kFakeTitleIcons[icon]},
          .cover_path = kFakeTitleCovers[icon],
      };
    }
  }

  [[nodiscard]] std::size_t count() const noexcept { return count_; }
  [[nodiscard]] const installed_title &at(std::size_t index) const noexcept {
    return titles_[index];
  }

 private:
  [[nodiscard]] std::string_view store(std::string_view text) noexcept {
    if (text.empty() || arena_used_ + text.size() > arena_.size()) {
      return {};
    }
    char *destination = arena_.data() + arena_used_;
    std::memcpy(destination, text.data(), text.size());
    arena_used_ += text.size();
    return std::string_view(destination, text.size());
  }

  [[nodiscard]] std::string_view store(const char *text) noexcept {
    return text == nullptr ? std::string_view{} : store(std::string_view(text));
  }

  std::array<installed_title, kTitleCapacity> titles_{};
  std::array<char, kTitleArenaBytes> arena_{};
  std::size_t arena_used_ = 0;
  std::size_t count_ = kDefaultFakeTitleCount;
  bool real_mode_ = false;
};

[[nodiscard]] inline title_board &title_catalogue() noexcept {
  static title_board catalogue;
  return catalogue;
}

[[nodiscard]] inline std::size_t installed_title_count() noexcept {
  return title_catalogue().count();
}

// Headless/testing hook: deterministic fake titles (PNG icons from romfs).
inline void set_fake_title_count(std::size_t count) noexcept {
  title_catalogue().reset_fake(count);
}

// Real console path: clear the board, then append one entry per installed
// application before xmb_screen::initialize() shapes labels and icons.
inline void begin_installed_titles() noexcept {
  title_catalogue().begin_real();
}

[[nodiscard]] inline bool add_installed_title(
    const installed_title_input &title) noexcept {
  return title_catalogue().add_real(title);
}

// Stage V6: SD-card music rail. The board has the same static-storage shape as
// title_board: the Switch build fills it from sdmc:/switch/OpenXMB/music at
// startup, while the headless harness can inject deterministic fake tracks.
inline constexpr std::size_t kTrackCapacity = 128;
inline constexpr std::size_t kTrackArenaBytes = 64 * 1024;

struct music_track {
  item_definition item;
  std::string_view path;
};

class music_board {
 public:
  music_board() noexcept { reset_fake(0); }

  void begin_real() noexcept {
    count_ = 0;
    arena_used_ = 0;
  }

  [[nodiscard]] bool add(std::string_view path, std::string_view title) noexcept {
    if (count_ >= kTrackCapacity || path.empty() || title.empty()) {
      return false;
    }
    const std::string_view stored_path = store(path);
    const std::string_view stored_title = store(title);
    if (stored_path.empty() || stored_title.empty()) {
      return false;
    }
    tracks_[count_] = {
        .item = {stored_title, "Play this track from the SD card",
                 "romfs:/icons/ps3/music.png",
                 item_action::play_track},
        .path = stored_path,
    };
    ++count_;
    return true;
  }

  void reset_fake(std::size_t count) noexcept {
    count_ = std::min(count, kTrackCapacity);
    arena_used_ = 0;
    for (std::size_t index = 0; index < count_; ++index) {
      char title[64] = {};
      char path[512] = {};
      std::snprintf(title, sizeof(title), "Track %03zu", index + 1);
      std::snprintf(path, sizeof(path),
                    "sdmc:/switch/OpenXMB/music/track_%03zu.ogg", index + 1);
      const std::string_view stored_title = store(title);
      const std::string_view stored_path = store(path);
      if (stored_title.empty() || stored_path.empty()) {
        count_ = index;
        break;
      }
      tracks_[index] = {
          .item = {stored_title, "Play this track from the SD card",
                   "romfs:/icons/ps3/music.png",
                   item_action::play_track},
          .path = stored_path,
      };
    }
  }

  // readdir() order is filesystem-dependent; insertion-sort the stored
  // string_views once at startup so the rail is stable for users.
  void sort() noexcept {
    for (std::size_t index = 1; index < count_; ++index) {
      const music_track key = tracks_[index];
      std::size_t position = index;
      while (position > 0 &&
             tracks_[position - 1].item.label > key.item.label) {
        tracks_[position] = tracks_[position - 1];
        --position;
      }
      tracks_[position] = key;
    }
  }

  [[nodiscard]] std::size_t count() const noexcept { return count_; }
  [[nodiscard]] const music_track &at(std::size_t index) const noexcept {
    return tracks_[index];
  }

 private:
  [[nodiscard]] std::string_view store(std::string_view text) noexcept {
    if (text.empty() || arena_used_ + text.size() > arena_.size()) {
      return {};
    }
    char *destination = arena_.data() + arena_used_;
    std::memcpy(destination, text.data(), text.size());
    arena_used_ += text.size();
    return std::string_view(destination, text.size());
  }

  std::array<music_track, kTrackCapacity> tracks_{};
  std::array<char, kTrackArenaBytes> arena_{};
  std::size_t arena_used_ = 0;
  std::size_t count_ = 0;
};

[[nodiscard]] inline music_board &music_catalogue() noexcept {
  static music_board catalogue;
  return catalogue;
}

inline void begin_music_tracks() noexcept { music_catalogue().begin_real(); }

inline bool add_music_track(std::string_view path,
                            std::string_view title) noexcept {
  return music_catalogue().add(path, title);
}

inline void set_fake_music_track_count(std::size_t count) noexcept {
  music_catalogue().reset_fake(count);
}

// Stage V6: every published item must have a real Switch action. Settings holds
// the port's live option cycles and the system controller/HOME applets; Users
// opens the profile-selector/editor applets; Photo and Video open the system
// Album; Network opens the web applet; Music is the SD-card track board.
inline constexpr item_definition kUsersItems[] = {
    {"Select User", "Choose the active console profile",
     "romfs:/icons/categories/icon_category_users.png",
     item_action::select_user},
    {"Create User", "Create a new console profile",
     "romfs:/icons/items/icon_category_application.png",
     item_action::create_user},
    {"Change User Icon", "Edit the selected profile icon",
     "romfs:/icons/xmb_icon_040.png", item_action::edit_user_icon},
    {"Change Nickname", "Edit the selected profile name",
     "romfs:/icons/xmb_icon_040.png", item_action::edit_user_nickname},
    {"Exit SwitchXMB", "Close SwitchXMB and return to the system",
     "romfs:/icons/items/icon_action_poweroff.png", item_action::exit_app},
};

inline constexpr item_definition kSettingsItems[] = {
    {"Blur Quality", "Cycle off / simplified / full",
     "romfs:/icons/ps3/menu_ui.png", item_action::cycle_blur},
    {"Render Scale", "Cycle the offscreen resolution",
     "romfs:/icons/ps3/menu_video.png", item_action::cycle_render_scale},
    {"Button Hints", "Toggle the bottom button legend",
     "romfs:/icons/ps3/menu_osd.png", item_action::toggle_hints},
    {"SteamGridDB Artwork", "Download hero artwork for game rows",
     "romfs:/icons/ps3/image.png", item_action::toggle_steamgriddb},
    {"SteamGridDB API Key", "Enter your SteamGridDB API key",
     "romfs:/icons/ps3/menu_ui.png", item_action::set_steamgriddb_key},
    {"Controller Settings", "Open the system controller applet",
     "romfs:/icons/ps3/menu_drivers.png",
     item_action::open_controller_settings},
    // V10.7: the gear row no longer opens qlaunch. The launcher is meant to
    // replace HOME, so this is the entry to the XMB's own theme/display rail.
    {"XMB Settings", "Open the XMB theme and display settings",
     "romfs:/icons/items/icon_switch_settings.png",
     item_action::open_theme_settings},
};

// PS3 "Theme Settings" column. Colour is the reference screen: its value list
// is drawn as month-colour swatches. Background-specific rows are filtered by
// item_visibility, so Original and Waves never show each other's knobs.
inline constexpr item_definition kThemeItems[] = {
    {"Colour", "Sets the background and menu colour",
     "romfs:/icons/ps3/menu_brightness.png", item_action::cycle_month},
    {"Background", "Original or simple XMB waves",
     "romfs:/icons/ps3/image.png", item_action::cycle_background},
    {"Day / Night", "Cycle auto / day / morning / dusk / evening / night",
     "romfs:/icons/ps3/menu_brightness.png",
     item_action::cycle_day_night},
    {"Original Ribbon", "Show or hide the original silk ribbon",
     "romfs:/icons/ps3/menu_ui.png", item_action::toggle_original_ribbon,
     item_visibility::original_only},
    {"Original Sparkles", "Show or hide the original dust particles",
     "romfs:/icons/ps3/menu_ui.png", item_action::toggle_original_sparkles,
     item_visibility::original_only},
    {"Original Glow", "Cycle the original ribbon brightness",
     "romfs:/icons/ps3/menu_brightness.png",
     item_action::cycle_original_glow, item_visibility::original_only},
    {"Original Speed", "Cycle the original ribbon animation speed",
     "romfs:/icons/ps3/menu_ui.png", item_action::cycle_original_speed,
     item_visibility::original_only},
    {"Wave Speed", "Cycle the simple waves animation speed",
     "romfs:/icons/ps3/menu_ui.png", item_action::cycle_wave_speed,
     item_visibility::waves_only},
    {"Wave Amplitude", "Cycle the simple waves height",
     "romfs:/icons/ps3/menu_ui.png", item_action::cycle_wave_amplitude,
     item_visibility::waves_only},
    {"Wave Layers", "Cycle the number of simple wave bands",
     "romfs:/icons/ps3/menu_ui.png", item_action::cycle_wave_layers,
     item_visibility::waves_only},
    {"Motion", "Normal or reduced background movement",
     "romfs:/icons/ps3/menu_ui.png", item_action::toggle_motion,
     item_visibility::waves_only},
    {"Status Bar", "Toggle the clock and battery bar",
     "romfs:/icons/ps3/menu_osd.png", item_action::toggle_status_bar},
    {"Status Bar Style", "Cycle the clock and battery layout",
     "romfs:/icons/ps3/menu_osd.png", item_action::cycle_status_style},
    {"Glass Effect", "Toggle liquid-glass icons",
     "romfs:/icons/ps3/menu_ui.png", item_action::toggle_glass},
};

inline constexpr item_definition kPhotoItems[] = {
    {"Album", "Browse screenshots and videos in the system Album",
     "romfs:/icons/ps3/images.png",
     item_action::open_album},
};

inline constexpr item_definition kVideoItems[] = {
    {"Video Album", "Browse videos and screenshots in the system Album",
     "romfs:/icons/ps3/movies.png",
     item_action::open_album},
};

inline constexpr item_definition kNetworkItems[] = {
    {"Internet Browser", "Open the web applet",
     "romfs:/icons/ps3/wifi.png",
     item_action::open_browser},
};

inline constexpr std::array<category_definition, kMaxCategories> kCategories{{
    {"Users", "romfs:/icons/categories/icon_category_users.png", kUsersItems},
    {"Settings", "romfs:/icons/ps3/settings.png", kSettingsItems},
    {"Theme Settings", "romfs:/icons/ps3/menu_brightness.png", kThemeItems},
    {"Photo", "romfs:/icons/ps3/images.png", kPhotoItems},
    // Filled by category_item()/category_item_count() from music_catalogue().
    {"Music", "romfs:/icons/ps3/music.png", {}},
    {"Video", "romfs:/icons/ps3/movies.png", kVideoItems},
    // Filled by category_item()/category_item_count() from title_catalogue().
    {"Game", "romfs:/icons/ps3/default.png", {}},
    {"Network", "romfs:/icons/ps3/wifi.png", kNetworkItems},
}};

static_assert(std::size(kUsersItems) >= 1);
static_assert(std::size(kUsersItems) <= kMaxItems);
static_assert(std::size(kSettingsItems) >= 1);
static_assert(std::size(kSettingsItems) <= kMaxItems);
static_assert(std::size(kThemeItems) >= 1);
static_assert(std::size(kThemeItems) <= kMaxItems);
static_assert(std::size(kPhotoItems) >= 1);
static_assert(std::size(kPhotoItems) <= kMaxItems);
static_assert(std::size(kVideoItems) >= 1);
static_assert(std::size(kVideoItems) <= kMaxItems);
static_assert(std::size(kNetworkItems) >= 1);
static_assert(std::size(kNetworkItems) <= kMaxItems);
static_assert(kCategories.size() == kMaxCategories);
static_assert(kGamesCategoryIndex < kCategories.size());
static_assert(kSettingsCategoryIndex < kCategories.size());
static_assert(kThemeCategoryIndex < kCategories.size());
static_assert(kMusicCategoryIndex < kCategories.size());

struct scene_state {
  std::size_t active_category = 0;
  std::size_t previous_category = 0;
  double category_transition_started_seconds = 0.0;

  std::array<std::size_t, kMaxCategories> selected_items{};
  std::array<std::size_t, kMaxCategories> previous_items{};
  double item_transition_started_seconds = 0.0;
};

struct scene_reveal {
  double ui = 1.0;
  double label = 1.0;
  double icons = 1.0;
};

struct scene_point {
  double x = 0.0;
  double y = 0.0;
};

struct category_visual {
  std::string_view label;
  std::string_view icon_path;
  scene_point center;
  double icon_extent = 0.0;
  double alpha = 0.0;
  double label_y = kCategoryLabelY;
  double label_size = kCategoryLabelSize;
  double label_alpha = 0.0;
  bool active = false;
};

struct item_visual {
  std::string_view label;
  std::string_view description;
  std::string_view icon_path;
  item_action action = item_action::none;
  scene_point icon_center;
  scene_point label_anchor;
  double icon_extent = 0.0;
  double label_size = 0.0;
  double alpha = 0.0;
  double scale_tier = 1.0;
  // Index of this row inside the category's raw catalogue. Theme Settings
  // filters rows by background, so visible slot != raw index there; text ids
  // are shaped per raw row and looked up through this value.
  std::size_t raw_index = 0;
  bool focused = false;
};

struct scene_snapshot {
  std::array<category_visual, kMaxCategories> categories{};
  std::array<item_visual, kMaxVisibleItems> items{};
  std::size_t category_count = 0;
  // Absolute index of items[0] inside the category catalogue. Static rails
  // start at 0; the 500-title Games rail carries the visible window only.
  std::size_t first_item_index = 0;
  std::size_t item_count = 0;
  double category_transition_progress = 1.0;
  double item_transition_progress = 1.0;
};

// Number of visible entries in a category. Games returns the current title
// count; Theme Settings returns only the rows valid for the current
// background; every other category returns its compile-time array size.
[[nodiscard]] std::size_t category_item_count(
    std::size_t category_index) noexcept;
[[nodiscard]] const item_definition &category_item(
    std::size_t category_index, std::size_t item_index) noexcept;

// Raw catalogue access for Theme Settings. `category_raw_item_count` ignores
// the background filter; `category_item_raw_index` maps a visible row to its
// raw index so pre-shaped text ids stay stable when rows appear/disappear.
[[nodiscard]] std::size_t category_raw_item_count(
    std::size_t category_index) noexcept;
[[nodiscard]] const item_definition &category_raw_item(
    std::size_t category_index, std::size_t raw_index) noexcept;
[[nodiscard]] std::size_t category_item_raw_index(
    std::size_t category_index, std::size_t item_index) noexcept;

// V10.7: the Theme rail only lists the rows that belong to the active
// background. main.cpp calls this whenever config.background changes and then
// clamps the selection so a removed row cannot leave a dangling cursor.
enum class theme_background {
  original = 0,
  waves,
};
void set_theme_background(theme_background background) noexcept;
[[nodiscard]] theme_background theme_background_mode() noexcept;
void clamp_selection(scene_state &state) noexcept;

[[nodiscard]] scene_state make_scene_state() noexcept;

[[nodiscard]] bool select_category(scene_state &state,
                                   std::size_t category_index,
                                   double now_seconds) noexcept;
[[nodiscard]] bool select_item(scene_state &state, std::size_t item_index,
                               double now_seconds) noexcept;
[[nodiscard]] bool select_item_delta(scene_state &state, int delta,
                                     double now_seconds) noexcept;

[[nodiscard]] std::size_t selected_item_index(const scene_state &state) noexcept;
[[nodiscard]] std::string_view active_category_label(
    const scene_state &state) noexcept;
[[nodiscard]] std::string_view selected_item_label(
    const scene_state &state) noexcept;

// Action attached to an item, or item_action::none when out of range.
[[nodiscard]] item_action category_item_action(
    std::size_t category_index, std::size_t item_index) noexcept;
// Action of the item currently under the cursor.
[[nodiscard]] item_action selected_item_action(
    const scene_state &state) noexcept;

// ApplicationId of an installed-title row (0 for Settings/Power and for the
// fake headless catalogue).
[[nodiscard]] std::uint64_t category_item_application_id(
    std::size_t category_index, std::size_t item_index) noexcept;
[[nodiscard]] std::uint64_t selected_application_id(
    const scene_state &state) noexcept;

// Stage V6: full SD-card path of a Music row (empty for every other rail).
[[nodiscard]] std::string_view category_item_track_path(
    std::size_t category_index, std::size_t item_index) noexcept;
[[nodiscard]] std::string_view selected_track_path(
    const scene_state &state) noexcept;

// Stage V6: automatic "eShop-like" background art for a Game row. Real titles
// return their cached NACP icon; the deterministic fake catalogue returns its
// cover. The path is only a fallback: user background files stay authoritative.
[[nodiscard]] std::string_view category_item_art_path(
    std::size_t category_index, std::size_t item_index) noexcept;
[[nodiscard]] std::string_view selected_art_path(
    const scene_state &state) noexcept;

[[nodiscard]] scene_snapshot sample_scene(const scene_state &state,
                                          double now_seconds,
                                          scene_reveal reveal = {}) noexcept;

} // namespace openxmb::switch_port

namespace openxmb::switch_port {
namespace {

[[nodiscard]] constexpr double saturate(double value) noexcept {
  return std::clamp(value, 0.0, 1.0);
}

[[nodiscard]] constexpr double ease_out_cubic(double value) noexcept {
  const auto t = saturate(value);
  const auto inverse = 1.0 - t;
  return 1.0 - inverse * inverse * inverse;
}

[[nodiscard]] constexpr double smooth(double value) noexcept {
  const auto t = saturate(value);
  return t * t * (3.0 - 2.0 * t);
}

[[nodiscard]] constexpr double item_slot_y(std::size_t item,
                                           std::size_t selected) noexcept {
  if (item == selected) {
    return kItemFocusY;
  }
  if (item < selected) {
    constexpr auto above_base_y = 120.0;
    return above_base_y - static_cast<double>(selected - item - 1) * kItemPitch;
  }
  return kItemFocusY + kSelectedToNextPadding +
         static_cast<double>(item - selected) * kItemPitch;
}

[[nodiscard]] constexpr double interpolate(double from, double to,
                                           double progress) noexcept {
  return from + (to - from) * progress;
}

// English key -> Russian. Covers every published category, item and the game
// library panel. Game titles are not translated: they are content, not UI.
struct translation_entry {
  std::string_view english;
  std::string_view russian;
};

// The array is deliberately unsized: stage V6 appends strings and the compiler
// counts them, so the table cannot drift out of sync with its size.
inline constexpr translation_entry kRussianTranslations[] = {
    {"Game", "Игра"},
    {"Settings", "Настройки"},
    {"Users", "Пользователи"},
    {"Photo", "Фото"},
    {"Music", "Музыка"},
    {"Video", "Видео"},
    {"Network", "Сеть"},
    {"Background", "Фон"},
    {"Original or simple XMB waves",
     "Оригинал или простые волны XMB"},
    {"Blur Quality", "Качество размытия"},
    {"Cycle off / simplified / full", "Выкл / упрощённое / полное"},
    {"Day / Night", "День / ночь"},
    {"Cycle auto / day / morning / dusk / evening / night",
     "Авто / день / утро / закат / вечер / ночь"},
    {"Render Scale", "Масштаб рендера"},
    {"Cycle the offscreen resolution", "Переключить разрешение offscreen"},
    {"Status Bar", "Строка состояния"},
    {"Toggle the clock and battery bar", "Показать/скрыть часы и батарею"},
    {"Button Hints", "Подсказки кнопок"},
    {"Toggle the bottom button legend", "Показать/скрыть легенду кнопок"},
    {"Glass Effect", "Стеклянный эффект"},
    {"Toggle liquid-glass icons", "Вкл/выкл стеклянные иконки"},
    {"Motion", "Движение"},
    {"Normal or reduced background movement",
     "Обычное или уменьшенное движение фона"},
    {"Normal", "Обычное"},
    {"Reduced", "Уменьшенное"},
    {"Wave Speed", "Скорость волн"},
    {"Cycle the simple waves animation speed",
     "Скорость анимации простых волн"},
    {"Wave Amplitude", "Амплитуда волн"},
    {"Cycle the simple waves height", "Высота простых волн"},
    {"Wave Layers", "Слои волн"},
    {"Cycle the number of simple wave bands",
     "Количество полос простых волн"},
    {"SteamGridDB Artwork", "Обложки SteamGridDB"},
    {"Download hero artwork for game rows",
     "Загружать обложки для игр"},
    {"SteamGridDB API Key", "Ключ API SteamGridDB"},
    {"Enter your SteamGridDB API key", "Введите ключ API SteamGridDB"},
    {"Set", "Задать"},
    {"Theme Month", "Месяц темы"},
    {"Cycle the calendar month palette", "Переключить палитру месяца"},
    {"Theme Settings", "Настройки темы"},
    {"Colour", "Цвет"},
    {"Sets the background and menu colour", "Задаёт цвет фона и меню"},
    {"Original Ribbon", "Оригинальная лента"},
    {"Show or hide the original silk ribbon",
     "Показать/скрыть оригинальную шёлковую ленту"},
    {"Original Sparkles", "Оригинальные искры"},
    {"Show or hide the original dust particles",
     "Показать/скрыть оригинальные частицы"},
    {"Original Glow", "Свечение оригинала"},
    {"Cycle the original ribbon brightness", "Яркость оригинальной ленты"},
    {"Original Speed", "Скорость оригинала"},
    {"Cycle the original ribbon animation speed",
     "Скорость анимации оригинальной ленты"},
    {"Status Bar Style", "Стиль строки состояния"},
    {"Cycle the clock and battery layout", "Раскладка часов и батареи"},
    {"XMB Settings", "Настройки XMB"},
    {"Open the XMB theme and display settings",
     "Открыть настройки темы и экрана XMB"},
    {"Classic", "Классический"},
    {"Plain", "Простой"},
    {"Panel", "Панель"},
    {"Weekday", "С днём недели"},
    {"Icons", "С иконками"},
    {"Exit", "Выход"},
    {"Exit SwitchXMB", "Выход из SwitchXMB"},
    {"Close SwitchXMB and return to the system", "Закрыть SwitchXMB и вернуться"},
    {"Controller Settings", "Настройки контроллера"},
    {"Open the system controller applet", "Открыть системное меню контроллера"},
    {"Nintendo Switch Settings", "Настройки Nintendo Switch"},
    {"Open HOME, then choose System Settings",
     "Открыть HOME и выбрать системные настройки"},
    {"Select User", "Выбрать пользователя"},
    {"Choose the active console profile", "Выбрать активный профиль консоли"},
    {"Create User", "Создать пользователя"},
    {"Create a new console profile", "Создать новый профиль консоли"},
    {"Change User Icon", "Сменить значок пользователя"},
    {"Edit the selected profile icon", "Изменить значок выбранного профиля"},
    {"Change Nickname", "Сменить имя пользователя"},
    {"Edit the selected profile name", "Изменить имя выбранного профиля"},
    {"Album", "Альбом"},
    {"Browse screenshots and videos in the system Album",
     "Снимки экрана и видео в системном альбоме"},
    {"Video Album", "Видеоальбом"},
    {"Browse videos and screenshots in the system Album",
     "Видео и снимки экрана в системном альбоме"},
    {"Internet Browser", "Интернет-браузер"},
    {"Open the web applet", "Открыть веб-апплет"},
    {"Play this track from the SD card", "Воспроизвести трек с SD-карты"},
    {"Profile: Default", "Профиль: по умолчанию"},
    {"Game library", "Библиотека игр"},
    {"No installed titles", "Нет установленных игр"},
    {"Navigate", "Навигация"},
    {"Select", "Выбрать"},
    {"Back", "Назад"},
    {"Menu", "Меню"},
    {"Category", "Категория"},
    {"A  Select      B  Back", "A  Выбрать      B  Назад"},
    // Stage V8: right-side Options menu values and verbs.
    {"Wave", "Волна"},
    {"Waves", "Волны"},
    {"Original", "Оригинал"},
    {"Captured wave", "Захват"},
    {"Monthly", "Месяц"},
    {"Off", "Выкл"},
    {"On", "Вкл"},
    {"Simplified", "Упрощённое"},
    {"Full", "Полное"},
    {"Auto", "Авто"},
    {"Day", "День"},
    {"Morning", "Утро"},
    {"Dusk", "Закат"},
    {"Evening", "Вечер"},
    {"Night", "Ночь"},
    {"January", "Январь"},
    {"February", "Февраль"},
    {"March", "Март"},
    {"April", "Апрель"},
    {"May", "Май"},
    {"June", "Июнь"},
    {"July", "Июль"},
    {"August", "Август"},
    {"September", "Сентябрь"},
    {"October", "Октябрь"},
    {"November", "Ноябрь"},
    {"December", "Декабрь"},
    {"Play", "Играть"},
    {"Open", "Открыть"},
    {"Select", "Выбрать"},
    {"Create", "Создать"},
    {"Edit", "Изменить"},
    // V10.10: pending-changes footer of the options column.
    {"A: Apply    B: Cancel", "A: Применить    B: Отмена"},
    {"Unsaved changes", "Есть неприменённые изменения"},
};

ui_language g_ui_language = ui_language::english;
theme_background g_theme_background = theme_background::original;

[[nodiscard]] bool theme_row_visible(const item_definition &item) noexcept {
  switch (item.visibility) {
    case item_visibility::original_only:
      return g_theme_background == theme_background::original;
    case item_visibility::waves_only:
      return g_theme_background == theme_background::waves;
    case item_visibility::always:
      break;
  }
  return true;
}

} // namespace

scene_state make_scene_state() noexcept { return {}; }

ui_language current_ui_language() noexcept { return g_ui_language; }

void set_ui_language(ui_language language) noexcept {
  g_ui_language = language;
}

theme_background theme_background_mode() noexcept { return g_theme_background; }

void set_theme_background(theme_background background) noexcept {
  g_theme_background = background;
}

void clamp_selection(scene_state &state) noexcept {
  const std::size_t category = state.active_category;
  const std::size_t total = category_item_count(category);
  if (total == 0) {
    state.selected_items[category] = 0;
    state.previous_items[category] = 0;
    return;
  }
  if (state.selected_items[category] >= total) {
    state.selected_items[category] = total - 1;
  }
  if (state.previous_items[category] >= total) {
    state.previous_items[category] = total - 1;
  }
}

std::string_view translate(std::string_view english) noexcept {
  if (g_ui_language != ui_language::russian) {
    return english;
  }
  for (const translation_entry &entry : kRussianTranslations) {
    if (entry.english == english) {
      return entry.russian;
    }
  }
  return english;
}

std::size_t category_raw_item_count(std::size_t category_index) noexcept {
  if (category_index >= kCategories.size()) {
    return 0;
  }
  if (category_index == kGamesCategoryIndex) {
    return installed_title_count();
  }
  if (category_index == kMusicCategoryIndex) {
    return music_catalogue().count();
  }
  return kCategories[category_index].items.size();
}

std::size_t category_item_count(std::size_t category_index) noexcept {
  if (category_index == kThemeCategoryIndex) {
    std::size_t count = 0;
    for (const item_definition &item : kThemeItems) {
      if (theme_row_visible(item)) {
        ++count;
      }
    }
    return count;
  }
  return category_raw_item_count(category_index);
}

std::size_t category_item_raw_index(std::size_t category_index,
                                    std::size_t item_index) noexcept {
  if (category_index != kThemeCategoryIndex) {
    return item_index;
  }
  std::size_t visible = 0;
  for (std::size_t raw = 0; raw < std::size(kThemeItems); ++raw) {
    if (!theme_row_visible(kThemeItems[raw])) {
      continue;
    }
    if (visible == item_index) {
      return raw;
    }
    ++visible;
  }
  return 0;
}

const item_definition &category_raw_item(std::size_t category_index,
                                         std::size_t raw_index) noexcept {
  if (category_index == kGamesCategoryIndex) {
    return title_catalogue().at(raw_index).item;
  }
  if (category_index == kMusicCategoryIndex) {
    return music_catalogue().at(raw_index).item;
  }
  return kCategories[category_index].items[raw_index];
}

const item_definition &category_item(std::size_t category_index,
                                     std::size_t item_index) noexcept {
  if (category_index == kThemeCategoryIndex) {
    return kThemeItems[category_item_raw_index(category_index, item_index)];
  }
  return category_raw_item(category_index, item_index);
}

bool select_category(scene_state &state, std::size_t category_index,
                     double now_seconds) noexcept {
  if (category_index >= kCategories.size() ||
      category_index == state.active_category) {
    return false;
  }
  state.previous_category = state.active_category;
  state.active_category = category_index;
  state.category_transition_started_seconds = now_seconds;
  // Entering a category must not animate its old vertical selection; the
  // crossbar itself is the transition.
  state.previous_items[category_index] = state.selected_items[category_index];
  return true;
}

bool select_item(scene_state &state, std::size_t item_index,
                 double now_seconds) noexcept {
  if (item_index >= category_item_count(state.active_category) ||
      item_index == state.selected_items[state.active_category]) {
    return false;
  }
  const std::size_t category = state.active_category;
  state.previous_items[category] = state.selected_items[category];
  state.selected_items[category] = item_index;
  state.item_transition_started_seconds = now_seconds;
  return true;
}

bool select_item_delta(scene_state &state, int delta,
                       double now_seconds) noexcept {
  if (delta == 0) {
    return false;
  }
  const std::size_t item_total = category_item_count(state.active_category);
  if (item_total == 0) {
    return false;
  }
  const auto current = state.selected_items[state.active_category];
  long long target = static_cast<long long>(current) + delta;
  if (target < 0) {
    target = 0;
  }
  if (target >= static_cast<long long>(item_total)) {
    target = static_cast<long long>(item_total) - 1;
  }
  return select_item(state, static_cast<std::size_t>(target), now_seconds);
}

std::size_t selected_item_index(const scene_state &state) noexcept {
  return state.selected_items[state.active_category];
}

std::string_view active_category_label(const scene_state &state) noexcept {
  return kCategories[state.active_category].label;
}

std::string_view selected_item_label(const scene_state &state) noexcept {
  if (category_item_count(state.active_category) == 0) {
    return {};
  }
  return category_item(state.active_category,
                       state.selected_items[state.active_category])
      .label;
}

item_action category_item_action(std::size_t category_index,
                                 std::size_t item_index) noexcept {
  if (category_index >= kCategories.size() ||
      item_index >= category_item_count(category_index)) {
    return item_action::none;
  }
  return category_item(category_index, item_index).action;
}

item_action selected_item_action(const scene_state &state) noexcept {
  const std::size_t category = state.active_category;
  if (category_item_count(category) == 0) {
    return item_action::none;
  }
  return category_item(category, state.selected_items[category]).action;
}

std::size_t action_option_count(item_action action) noexcept {
  switch (action) {
    case item_action::none:
      return 0;
    case item_action::cycle_background:
      return 2;
    case item_action::cycle_blur:
      return 3;
    case item_action::cycle_day_night:
      return 6;
    case item_action::cycle_render_scale:
      return 3;
    case item_action::cycle_month:
      return 13;
    case item_action::cycle_wave_speed:
    case item_action::cycle_wave_amplitude:
    case item_action::cycle_original_glow:
    case item_action::cycle_original_speed:
      return 5;
    case item_action::cycle_wave_layers:
      return 3;
    case item_action::cycle_status_style:
      return 5;
    case item_action::toggle_status_bar:
    case item_action::toggle_hints:
    case item_action::toggle_glass:
    case item_action::toggle_motion:
    case item_action::toggle_steamgriddb:
    case item_action::toggle_original_ribbon:
    case item_action::toggle_original_sparkles:
      return 2;
    default:
      return 1;
  }
}

bool item_action_has_value(item_action action) noexcept {
  switch (action) {
    case item_action::cycle_background:
    case item_action::cycle_blur:
    case item_action::cycle_day_night:
    case item_action::cycle_render_scale:
    case item_action::cycle_month:
    case item_action::toggle_status_bar:
    case item_action::toggle_hints:
    case item_action::toggle_glass:
    case item_action::toggle_motion:
    case item_action::cycle_wave_speed:
    case item_action::cycle_wave_amplitude:
    case item_action::cycle_wave_layers:
    case item_action::toggle_steamgriddb:
    case item_action::cycle_original_glow:
    case item_action::cycle_original_speed:
    case item_action::toggle_original_ribbon:
    case item_action::toggle_original_sparkles:
    case item_action::cycle_status_style:
      return true;
    default:
      return false;
  }
}

std::string_view action_option_label(item_action action,
                                     std::size_t index) noexcept {
  static constexpr std::string_view kBackground[] = {"Original", "Waves"};
  static constexpr std::string_view kBlur[] = {"Off", "Simplified", "Full"};
  static constexpr std::string_view kDayNight[] = {"Auto",  "Day",   "Morning",
                                                   "Dusk",  "Evening", "Night"};
  static constexpr std::string_view kRenderScale[] = {"1.0x", "0.75x", "0.5x"};
  static constexpr std::string_view kMonths[] = {
      "Auto",     "January", "February", "March",    "April",   "May",
      "June",     "July",    "August",   "September", "October", "November",
      "December"};
  static constexpr std::string_view kOnOff[] = {"On", "Off"};
  static constexpr std::string_view kMotion[] = {"Normal", "Reduced"};
  static constexpr std::string_view kWaveSpeed[] = {"0.5x", "0.75x", "1.0x",
                                                    "1.25x", "1.5x"};
  static constexpr std::string_view kWaveAmplitude[] = {
      "0.6x", "0.8x", "1.0x", "1.2x", "1.4x"};
  static constexpr std::string_view kWaveLayers[] = {"2", "3", "4"};
  static constexpr std::string_view kOriginalGlow[] = {"40%", "60%", "80%",
                                                      "100%", "120%"};
  static constexpr std::string_view kOriginalSpeed[] = {"0.5x", "0.75x", "1.0x",
                                                        "1.25x", "1.5x"};
  static constexpr std::string_view kStatusStyle[] = {
      "Classic", "Plain", "Panel", "Weekday", "Icons"};

  const auto at = [index](const auto &labels) -> std::string_view {
    constexpr std::size_t count =
        sizeof(labels) / sizeof(labels[0]);
    return index < count ? labels[index] : std::string_view{};
  };

  switch (action) {
    case item_action::none:
      return {};
    case item_action::cycle_background:
      return at(kBackground);
    case item_action::cycle_blur:
      return at(kBlur);
    case item_action::cycle_day_night:
      return at(kDayNight);
    case item_action::cycle_render_scale:
      return at(kRenderScale);
    case item_action::cycle_month:
      return at(kMonths);
    case item_action::cycle_wave_speed:
      return at(kWaveSpeed);
    case item_action::cycle_wave_amplitude:
      return at(kWaveAmplitude);
    case item_action::cycle_wave_layers:
      return at(kWaveLayers);
    case item_action::cycle_original_glow:
      return at(kOriginalGlow);
    case item_action::cycle_original_speed:
      return at(kOriginalSpeed);
    case item_action::cycle_status_style:
      return at(kStatusStyle);
    case item_action::toggle_status_bar:
    case item_action::toggle_hints:
    case item_action::toggle_glass:
    case item_action::toggle_steamgriddb:
    case item_action::toggle_original_ribbon:
    case item_action::toggle_original_sparkles:
      return at(kOnOff);
    case item_action::toggle_motion:
      return at(kMotion);
    case item_action::launch_title:
    case item_action::play_track:
      return index == 0 ? std::string_view{"Play"} : std::string_view{};
    case item_action::open_album:
    case item_action::open_controller_settings:
    case item_action::open_theme_settings:
    case item_action::launch_home:
    case item_action::open_browser:
      return index == 0 ? std::string_view{"Open"} : std::string_view{};
    case item_action::set_steamgriddb_key:
      return index == 0 ? std::string_view{"Set"} : std::string_view{};
    case item_action::select_user:
      return index == 0 ? std::string_view{"Select"} : std::string_view{};
    case item_action::create_user:
      return index == 0 ? std::string_view{"Create"} : std::string_view{};
    case item_action::edit_user_icon:
    case item_action::edit_user_nickname:
      return index == 0 ? std::string_view{"Edit"} : std::string_view{};
    case item_action::exit_app:
      return index == 0 ? std::string_view{"Exit"} : std::string_view{};
  }
  return {};
}

std::uint64_t category_item_application_id(std::size_t category_index,
                                           std::size_t item_index) noexcept {
  if (category_index != kGamesCategoryIndex ||
      item_index >= category_item_count(category_index)) {
    return 0;
  }
  return title_catalogue().at(item_index).application_id;
}

std::uint64_t selected_application_id(const scene_state &state) noexcept {
  return category_item_application_id(
      state.active_category, state.selected_items[state.active_category]);
}

std::string_view category_item_track_path(std::size_t category_index,
                                          std::size_t item_index) noexcept {
  if (category_index != kMusicCategoryIndex ||
      item_index >= category_item_count(category_index)) {
    return {};
  }
  return music_catalogue().at(item_index).path;
}

std::string_view selected_track_path(const scene_state &state) noexcept {
  return category_item_track_path(
      state.active_category, state.selected_items[state.active_category]);
}

std::string_view category_item_art_path(std::size_t category_index,
                                        std::size_t item_index) noexcept {
  if (category_index != kGamesCategoryIndex ||
      item_index >= category_item_count(category_index)) {
    return {};
  }
  const installed_title &title = title_catalogue().at(item_index);
  return title.cover_path.empty() ? title.item.icon_path : title.cover_path;
}

std::string_view selected_art_path(const scene_state &state) noexcept {
  return category_item_art_path(
      state.active_category, state.selected_items[state.active_category]);
}

scene_snapshot sample_scene(const scene_state &state, double now_seconds,
                            scene_reveal reveal) noexcept {
  scene_snapshot result{};
  result.category_count = kCategories.size();

  const auto category_linear =
      state.active_category == state.previous_category
          ? 1.0
          : saturate((now_seconds -
                      state.category_transition_started_seconds) /
                     kCategoryTransitionSeconds);
  const auto item_linear =
      state.selected_items[state.active_category] ==
              state.previous_items[state.active_category]
          ? 1.0
          : saturate((now_seconds - state.item_transition_started_seconds) /
                     kItemTransitionSeconds);
  result.category_transition_progress = category_linear;
  result.item_transition_progress = item_linear;

  const auto category_eased = ease_out_cubic(category_linear);
  const auto item_eased = ease_out_cubic(item_linear);
  const auto visual_category =
      interpolate(static_cast<double>(state.previous_category),
                  static_cast<double>(state.active_category), category_eased);

  reveal.ui = saturate(reveal.ui);
  reveal.label = saturate(reveal.label);
  reveal.icons = saturate(reveal.icons);

  for (std::size_t index = 0; index < kCategories.size(); ++index) {
    const auto active = index == state.active_category;
    const auto distance = index > state.active_category
                              ? index - state.active_category
                              : state.active_category - index;
    const auto base_alpha = active ? 0.98 : 0.54;

    auto icon_reveal = reveal.icons;
    if (icon_reveal < 0.999) {
      const auto stagger = std::min(1.0, static_cast<double>(distance) * 0.18);
      icon_reveal =
          smooth((icon_reveal - stagger) / std::max(0.001, 1.0 - stagger));
    }

    result.categories[index] = {
        .label = kCategories[index].label,
        .icon_path = kCategories[index].icon_path,
        .center =
            {
                kActiveCategoryX +
                    (static_cast<double>(index) - visual_category) *
                        kCategorySpacing,
                kCategoryBaselineY + (active ? -10.0 : 0.0) +
                    (1.0 - icon_reveal) * 14.0,
            },
        .icon_extent =
            active ? kActiveCategoryIconExtent : kInactiveCategoryIconExtent,
        .alpha = base_alpha * icon_reveal,
        .label_y = kCategoryLabelY,
        .label_size = kCategoryLabelSize,
        .label_alpha = active ? 1.0 * reveal.label : 0.0,
        .active = active,
    };
  }

  const std::size_t item_total = category_item_count(state.active_category);
  const auto selected = state.selected_items[state.active_category];
  const auto previous = state.previous_items[state.active_category];

  // Long rails (the 500-title Games catalogue) sample only the rows that can
  // be visible around the focused item. Static rails are shorter than the
  // window and use the whole array.
  std::size_t first = 0;
  std::size_t visible = item_total;
  if (item_total > kMaxVisibleItems) {
    first = selected > kVisibleRowsAbove ? selected - kVisibleRowsAbove : 0;
    if (first + kMaxVisibleItems > item_total) {
      first = item_total - kMaxVisibleItems;
    }
    visible = kMaxVisibleItems;
  }
  result.first_item_index = first;
  result.item_count = visible;

  for (std::size_t slot = 0; slot < visible; ++slot) {
    const std::size_t index = first + slot;
    const item_definition &entry = category_item(state.active_category, index);
    const auto focused = index == selected;
    const auto old_y = item_slot_y(index, previous);
    const auto new_y = item_slot_y(index, selected);
    const auto y = interpolate(old_y, new_y, item_eased);
    const auto alpha =
        (focused ? kFocusAlpha : kInactiveItemAlpha) * reveal.ui * reveal.icons;

    result.items[slot] = {
        .label = entry.label,
        .description = entry.description,
        .icon_path = entry.icon_path,
        .action = entry.action,
        .icon_center = {kItemIconX, y},
        .label_anchor = {kItemLabelX, y},
        .icon_extent =
            focused ? kActiveItemIconExtent : kInactiveItemIconExtent,
        .label_size = focused ? kActiveItemLabelSize : kInactiveItemLabelSize,
        .alpha = alpha,
        .scale_tier = focused ? kActiveItemScaleTier : kInactiveItemScaleTier,
        .raw_index = category_item_raw_index(state.active_category, index),
        .focused = focused,
    };
  }

  return result;
}

} // namespace openxmb::switch_port
