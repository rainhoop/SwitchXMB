#pragma once

#include "install.hpp"
#include "protocol.hpp"

#include <cstdint>
#include <ctime>
#include <functional>
#include <string>
#include <vector>

// Everything the launcher asks from the console. platform_switch.cpp talks to
// libnx; the host tests provide a deterministic stand-in, so the same UI code
// runs on both.
namespace xmb {

struct TitleInfo {
  std::uint64_t id = 0;
  std::string name;
  std::string author;
  std::string version;
  std::string icon;             // cached JPEG, "" = none
  std::uint64_t play_seconds = 0;
  std::uint64_t last_played = 0;  // POSIX time, 0 = never
  std::uint32_t launches = 0;
};

struct UserInfo {
  std::string id;  // 32 hex digits
  std::string name;
  std::string avatar;
};

struct HomebrewInfo {
  std::string path;
  std::string name;
  std::string author;
  std::string version;
  std::string icon;
  std::int64_t changed = 0;  // of the file
};

struct DeviceStatus {
  int battery = -1;  // percent, -1 = unknown
  bool charging = false;
  int network = 0;   // 0 offline, 1 Wi-Fi, 2 cable
  int signal = 0;    // 0..3
};

struct SystemInfo {
  std::string firmware;
  std::string nickname;
  std::string ip;
  std::string network;  // name of the connection in use
  std::string gateway;
  std::string dns;
  std::uint64_t sd_free = 0, sd_total = 0;
  std::uint64_t nand_free = 0, nand_total = 0;
  std::string model;
  std::string serial;  // for the eyes of the user only, never logged
};

enum class Sound { cursor, category, ok, cancel, option, launch, leave, arrive, trophy };

// One value of the console's own settings. system_get() returns the value or
// -1 when this console or firmware does not offer it.
enum class SystemOption {
  volume,            // 0..100 % of the current output
  auto_brightness,   // 0 / 1
  wireless,          // 0 / 1, Wi-Fi and everything else on the air
  bluetooth,         // 0 / 1
  nfc,               // 0 / 1
  sleep_handheld,    // SetSysHandheldSleepPlan: 1, 3, 5, 10, 30 min, never
  sleep_docked,      // SetSysConsoleSleepPlan: 1, 2, 3, 6, 12 h, never
  sleep_saver,       // 0 / 1, see set_sleep_saver() in home/install.hpp
  system_theme,      // 0 light, 1 dark
  album_storage,     // 0 console memory, 1 SD card
  auto_clock,        // 0 / 1, set the clock from the internet
  auto_download,     // 0 / 1, download game updates
  auto_firmware,     // 0 / 1, download system updates
  error_reports,     // 0 / 1
  lock_screen,       // 0 / 1
  usb3,              // 0 / 1
  vibration,         // 0..100 %
  tv_resolution,     // 0 auto, 1 1080p, 2 720p, 3 480p
  tv_range,          // 0 auto, 1 full, 2 limited RGB
  tv_cec,            // 0 / 1, the TV follows the console
  tv_burn_in,        // 0 / 1, dims a still picture
  tv_sound,          // 1 mono, 2 stereo, 3 surround, 4 auto
  speaker_sound,     // 1 mono, 2 stereo
  headphone_sound,   // 1 mono, 2 stereo
  mute_unplugged,    // 0 / 1, speakers stay silent when headphones come out
  wired_pads,        // 0 / 1, Pro Controller talks over its cable
  touch_mode,        // 0 stylus, 1 finger
  notice_volume,     // 0 silent, 1 low, 2 high
  notice_downloads,  // 0 / 1
  notice_news,       // 0 / 1
  language,          // SetLanguage
  region,            // SetRegion
  battery_percent,   // 0 / 1, in the status bar of the console's own windows
  zoom,              // 0 / 1, magnifier on two presses of HOME
  keyboard_layout,   // SetKeyboardLayout, of a USB keyboard
  parental_pin,      // 0 / 1, read only
};

// Lists only the console knows. Reading one may take a while: worker threads.
enum class SystemList {
  networks,     // saved Wi-Fi networks
  nearby,       // Wi-Fi networks on the air, strongest first; takes seconds
  headphones,   // paired Bluetooth sound devices, then the ones found nearby
  pads,         // connected controllers, `value` = battery 0..4 or -1
  software,     // installed games, `size`
  saves,        // save data, `title`, `user`, `size`
  time_zones,   // "Europe/Moscow"
};
inline constexpr std::size_t kSystemLists = 7;

struct SystemEntry {
  std::string id;
  std::string name;
  std::string user;          // saves: UserInfo::id, "" = shared; pads: player number
  std::uint64_t title = 0;
  std::uint64_t size = 0;
  int value = -1;            // nearby: signal 0..3
  bool active = false;       // connected, in use, charging
  bool known = true;         // headphones: paired before; nearby: saved
  bool secured = false;      // nearby: asks for a password
  bool operator==(const SystemEntry&) const = default;
};

// What can be done with an entry of those lists.
enum class SystemCommand {
  headphones_search,
  headphones_stop,
  headphones_connect,
  headphones_disconnect,
  headphones_forget,
  pads_forget,      // all wireless controllers
  archive_title,    // the icon and the saves stay
  delete_save,
  time_zone,
  clock,            // "18.12.2026 15:25"
};

// Of the motion sensors of a controller, by the console itself: the values are kept in the controller.
// It refuses the same for sticks (2202-0161), attached or not.
struct Calibration {
  enum class State { working, saving, done, failed };
  State state = State::working;
  std::string error;
};

enum class ArtKind { icon, background, video, theme, startup };

struct ArtItem {
  ArtKind kind = ArtKind::background;
  std::string source;  // "Steam"
  std::string label;   // game or trailer name
  std::string thumb;   // local file
  std::string url;     // what to download; "" = no picture, only the name of a similar game
  std::string large;   // themes: the preview in full size, to download
  std::string id;      // themes: of the catalogue
  int total = 0;       // themes: how many there are in all; startup films: seconds
};

// Trophies from retroachievements.org, only with the user's own key.
enum class TrophyAsk {
  games,   // the games played last
  game,    // the achievements of one game
  recent,  // earned in the last hours
};
struct TrophyRow {
  int id = 0;
  std::string title;
  std::string text;  // console of a game, what to do for a trophy, game of a recent one
  std::string icon;  // local file, "" = still on its way
  std::string when;  // "2026-12-30 18:04:11" UTC, "" = not earned
  int earned = 0;    // of a game
  int total = 0;
  int points = 0;
};
struct TrophyPage {
  enum class State { failed, denied, ready };
  TrophyAsk ask = TrophyAsk::games;
  int game = 0;
  State state = State::failed;
  int points = 0;  // of the user, with `games`
  std::vector<TrophyRow> rows;
};

// One page of the theme catalogue, see artwork.hpp.
struct ThemeQuery {
  enum class Order { downloads, trending, newest, updated };
  std::string text;    // part of the name, "" = all
  Order order = Order::downloads;
  int dynamic = 0;     // 0 all, 1 only moving ones, 2 only still ones
  int page = 1;
};
inline constexpr int kThemesPerPage = 20;
inline constexpr int kStartupsPerPage = 18;

struct ArtDownload {
  enum class State { idle, running, done, failed };
  State state = State::idle;
  int percent = 0;
};

// SwitchXMB on GitHub, see updates.hpp.
struct UpdateStatus {
  enum class State {
    idle,
    asking,
    newest,   // there is nothing newer
    found,
    failed,   // no answer
    loading,
    ready,    // the file is on the card
    broken,   // the download failed
  };
  State state = State::idle;
  std::string version;
  std::string notes;
  std::string url;
  std::string digest;  // "sha256:…"
  std::uint64_t size = 0;
  int percent = 0;
};

enum class SystemAction {
  shutdown,
  reboot,
  sleep,
  album,
  controllers,
  create_user,
  edit_user_icon,
  edit_user_name,  // argument: the 32 letters of the profile, then the new name
  browser,
  internet,   // network setup window
  mii,
  remap_buttons,
  update_pads,
  change_pin,    // of the parental controls
  amiibo_owner,
  amiibo_erase,
  amiibo_restore,
  restart_menu,  // SwitchXMB itself; the launcher leaves afterwards
};

// What the service should know, in place of the HOME menu only.
struct HomeOptions {
  bool lock_in_games = false;
  bool power_to_menu = false;  // music plays: the power button only turns the screen off
  bool dark = false;           // it is off
  bool operator==(const HomeOptions&) const = default;
};

// SwitchXMB in the place of the HOME menu, see switch/home.
struct HomeMenu {
  bool active = false;
  bool first = false;         // the console has just been switched on
  std::uint64_t running = 0;  // suspended game
  std::string error;          // why the last request failed
  std::string app;            // the suspended "game" is this .nro
  bool locked = false;        // the console woke up in a game: lock screen first
  bool old_service = false;   // of another version, knows less
  std::uint32_t power_keys = 0;  // presses of the power button, with power_to_menu
  home::Music music = home::Music::none;  // what the service does with ours
};

// The user closed a system window: nothing happened and nothing to report.
inline constexpr const char* kCancelled = "cancelled";

// A cover of a game of an older console, see ArtService::covers().
struct CoverWanted {
  std::uint64_t id = 0;
  std::string file;   // without its type
  std::string boxes;  // "a|b", folders of libretro
};

class Platform {
 public:
  virtual ~Platform() = default;

  // Called first on every worker thread: moves it off the UI core.
  virtual void prepare_worker() {}

  // Memory the program can still get.
  virtual std::size_t free_memory() { return SIZE_MAX; }
  // Opened as the HOME menu or from the album: a tenth of what a game gets.
  virtual bool small_memory() { return false; }
  // Only a test says yes: as if there was no memory for the picture.
  virtual bool refuses_picture(const std::string& /*path*/) { return false; }

  // Loader-thread calls: may take seconds, never touch GL.
  virtual std::vector<TitleInfo> load_titles(const std::string& user) = 0;
  virtual std::vector<UserInfo> load_users() = 0;
  virtual std::vector<HomebrewInfo> load_homebrew() = 0;
  // Folders that hold YYYY/MM/DD with the screenshots and videos.
  virtual std::vector<std::string> album_folders() = 0;

  // Main-thread calls. They return "" on success or an error code to show.
  virtual std::string launch_title(std::uint64_t id, const std::string& user) = 0;
  virtual std::string launch_homebrew(const std::string& path, const std::string& file) = 0;
  virtual std::string run(SystemAction action, const std::string& argument) = 0;
  // In place of the HOME menu only: with the memory of a game, in place of the
  // installed game `host`, which is closed if it runs.
  virtual std::string launch_homebrew_app(const std::string& path, const std::string& file, std::uint64_t host,
                                          const std::string& user) = 0;
  virtual const HomeMenu& home() = 0;
  virtual void resume_title() = 0;
  virtual void close_title() = 0;  // returns at once, home() tells when it is gone
  virtual void home_options(const HomeOptions& options) = 0;
  virtual void take_music_back() = 0;  // home().music tells when
  // Compares megabytes on the card: on a worker thread.
  virtual home::InstallState home_install_state() = 0;
  // Takes effect at the next start of the console.
  virtual std::string install_home_menu() = 0;
  virtual std::string remove_home_menu() = 0;
  // The .nro at `path` takes the place of this one once the launcher has left.
  // Returns why not: an incomplete copy, for one. Then SwitchXMB opens again.
  virtual std::string apply_update(const std::string& path) = 0;
  // The releases of SwitchXMB on the internet. Both return at once.
  virtual void update_check() = 0;
  virtual void update_fetch(const std::string& path) = 0;
  virtual void update_stop() = 0;
  virtual UpdateStatus update_status() = 0;
  // Is this the first start after that? Asked once.
  virtual bool just_updated() = 0;

  // At most `most` characters.
  virtual bool keyboard(const std::string& header, std::string& text, unsigned most = 120) = 0;

  virtual DeviceStatus status() = 0;
  virtual SystemInfo system_info() = 0;
  virtual std::uint64_t title_size(std::uint64_t id) = 0;
  // Screen brightness 0..100; -1 = not available.
  virtual int brightness() = 0;
  virtual void set_brightness(int percent) = 0;
  virtual int system_get(SystemOption option) = 0;
  virtual std::string system_set(SystemOption option, int value) = 0;
  // Seconds without a button after which the console should sleep, 0 = never.
  virtual int sleep_after() = 0;
  // On a worker thread.
  virtual std::vector<SystemEntry> system_list(SystemList list) = 0;
  virtual std::string system_do(SystemCommand command, const std::string& id) = 0;
  // Main thread. `pad` = SystemEntry::id of SystemList::pads. One at a time.
  virtual std::string calibration_start(const std::string& pad) = 0;
  virtual Calibration calibration() = 0;
  virtual void calibration_stop() = 0;  // also after it is done
  virtual std::string calibration_reset(const std::string& pad) = 0;
  virtual std::string set_nickname(const std::string& name) = 0;
  // Removes the game from the console. Saves stay.
  virtual std::string delete_title(std::uint64_t id) = 0;
  virtual std::tm local_time() = 0;
  virtual int language() = 0;  // of the console, see text.hpp
  virtual bool application_mode() = 0;

  virtual void play(Sound sound) = 0;
  virtual void set_volumes(int ui, int music) = 0;
  // Interface sounds of a theme; files it lacks come from the standard set.
  virtual void load_sounds(const std::string& folder) = 0;
  // Sound::leave and Sound::arrive: romfs:/sounds/NAME_go.ogg, NAME_home.ogg; empty = none.
  virtual void load_way(const std::string& name) = 0;
  virtual void music_play(const std::string& path, bool loop) = 0;
  virtual void music_stop() = 0;
  virtual bool music_playing() = 0;
  // `mixer` adds 48 kHz stereo sound to what is already playing. It runs on
  // the audio thread; once this call returns, the previous one is not running.
  virtual void set_mixer(std::function<void(std::int16_t*, std::size_t)> mixer) = 0;

  // No dimming and no sleep while something is watched or listened to.
  virtual void keep_awake(bool on) = 0;
  virtual void backlight(bool on) = 0;

  // Artwork from the internet, see artwork.hpp.
  virtual void art_key(const std::string& key) = 0;
  virtual void art_search(ArtKind kind, const std::string& name) = 0;
  virtual void theme_search(const ThemeQuery& query) = 0;  // art_results() has the answer
  virtual void startup_search(const std::string& text, int page) = 0;  // the same; "" = the popular ones
  virtual void art_cancel() = 0;
  virtual bool art_results(std::vector<ArtItem>& out) = 0;
  virtual void art_fetch(const ArtItem& item, const std::string& stem) = 0;
  virtual ArtDownload art_download() = 0;
  virtual void art_stop_download() = 0;  // themes only
  // `everywhere`: also ask the stores when SteamGridDB has nothing.
  virtual void art_request(std::uint64_t id, const std::string& name, const std::string& stem,
                           bool everywhere) = 0;
  virtual std::uint64_t art_poll() = 0;
  virtual void trophy_ask(TrophyAsk what, int game, const std::string& user, const std::string& key) = 0;
  virtual bool trophy_page(TrophyPage& page) = 0;  // true once for every answer
  virtual bool trophy_icon(int& id, std::string& path) = 0;  // a picture that came after its page
  // Covers of roms, one after another when nothing else is downloaded. The list replaces the one before.
  virtual void cover_request(std::vector<CoverWanted> list) = 0;
  virtual bool cover_poll(std::uint64_t& id, std::string& path) = 0;  // false = none came
};

}  // namespace xmb
