// Runs the real launcher on Linux with a stand-in console and a small script.
//
//   launcher_headless --width 1280 --height 720 --out DIR --script FILE
//
// The working directory must contain `romfs:` and `sdmc:` (see run_tests.sh).
// Frames come from Mesa llvmpipe: they prove layout, text and navigation, not
// the speed or the drivers of a real Switch.
//
// Script commands, one per line ('#' starts a comment):
//   press NAME [COUNT]    up down left right l r zl zr a b x y plus minus
//   hold NAME COUNT       one press followed by held repeats
//   tap X Y               touch, 0..1 of the screen
//   wait SECONDS          advance the clock
//   settle                advance until loading and animations are finished
//   shot NAME             write NAME.png
//   expect TEXT           describe() must contain TEXT
//   refute TEXT           describe() must not contain TEXT
//   called TEXT           the console must have received TEXT since last check
//   heard / silent        sound since the last check (or `quiet`): there was some / none
//   fail CODE             console actions return CODE from now on ("-" = ok)
//   type TEXT             answer for the next on-screen keyboard
//   resize W H            change the output resolution
//   lose N                of the next backgrounds the driver loses the lower half without a word
//   edges KB              the same for the samples of smooth edges
//   depth KB              depth buffers from this size on are refused, 0 = none
//   driver KB             textures without a picture from this size on are refused, 0 = none

#include "launcher/platform.hpp"
#include "log.hpp"

#include <malloc.h>
#include <GLES3/gl31.h>
#include "jukebox.hpp"
#include <cstdint>
#include <cstdlib>

#include <SDL2/SDL.h>
#include <sys/stat.h>
#include <SDL2/SDL_image.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <dirent.h>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

import xmb.render;
import xmb.launcher;

// The graphics driver of the console when memory is short: it refuses a texture
// and falls over when one it has refused is drawn into. The linker sends the
// calls here (-wrap in CMakeLists.txt).
namespace {
std::size_t g_driver_limit = 0;  // bytes, 0 = none
int g_driver_refused = 0;
int g_driver_fell = 0;
int g_lose = 0;            // backgrounds still to be spoiled
int g_backgrounds = 0;     // filled since "lose"
std::size_t g_depth_limit = 0;
std::size_t g_edge_limit = 0;
}  // namespace
// Folders the frame loop opened: reading the card there stops the menu.
const std::thread::id g_frame_thread = std::this_thread::get_id();
int g_folders = 0;
extern "C" {
DIR* __real_opendir(const char* path);
DIR* __wrap_opendir(const char* path) {
  if (std::this_thread::get_id() == g_frame_thread) ++g_folders;
  return __real_opendir(path);
}
void __real_glTexImage2D(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*);
void __wrap_glTexImage2D(GLenum target, GLint level, GLint inside, GLsizei width, GLsizei height, GLint border,
                         GLenum format, GLenum type, const void* pixels) {
  if (g_driver_limit != 0 && pixels == nullptr &&
      static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4 >= g_driver_limit) {
    ++g_driver_refused;
    width = -1;  // an error and no memory behind the texture
  }
  __real_glTexImage2D(target, level, inside, width, height, border, format, type, pixels);
}
void __real_glTexSubImage2D(GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void*);
void __wrap_glTexSubImage2D(GLenum target, GLint level, GLint x, GLint y, GLsizei width, GLsizei height,
                            GLenum format, GLenum type, const void* pixels) {
  if (format == GL_RGBA && width >= 1280) {
    if (y == 0) ++g_backgrounds;
    if (g_lose > 0 && y >= 360) {
      if (y + height >= 720) --g_lose;
      return;
    }
  }
  __real_glTexSubImage2D(target, level, x, y, width, height, format, type, pixels);
}
void __real_glRenderbufferStorage(GLenum, GLenum, GLsizei, GLsizei);
void __wrap_glRenderbufferStorage(GLenum target, GLenum inside, GLsizei width, GLsizei height) {
  if (g_depth_limit != 0 && static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4 >= g_depth_limit) return;
  __real_glRenderbufferStorage(target, inside, width, height);
}
void __real_glRenderbufferStorageMultisample(GLenum, GLsizei, GLenum, GLsizei, GLsizei);
void __wrap_glRenderbufferStorageMultisample(GLenum target, GLsizei samples, GLenum inside, GLsizei width, GLsizei height) {
  if (g_edge_limit != 0 && static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 16 >= g_edge_limit) return;
  __real_glRenderbufferStorageMultisample(target, samples, inside, width, height);
}
void __real_glFramebufferTexture2D(GLenum, GLenum, GLenum, GLuint, GLint);
void __wrap_glFramebufferTexture2D(GLenum target, GLenum place, GLenum kind, GLuint texture, GLint level) {
  GLint width = 0;
  glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &width);  // it is still bound
  if (texture != 0 && width == 0) ++g_driver_fell;
  __real_glFramebufferTexture2D(target, place, kind, texture, level);
}
}

namespace {

constexpr std::uint64_t kFirstTitle = 0x0100000000010000ULL;

class FakeConsole final : public xmb::Platform {
 public:
  std::size_t free_memory() override {  // XMB_FREE_MB=8: the console is nearly full
    static const char* free = std::getenv("XMB_FREE_MB");
    return free != nullptr ? static_cast<std::size_t>(std::atoi(free)) << 20 : SIZE_MAX;
  }
  bool small_memory() override { return !application; }
  int refusals = 0;  // the next pictures of the whole screen find no memory
  bool refuses_picture(const std::string& path) override { return path.ends_with("|screen") && refusals > 0 && refusals-- > 0; }
  bool english = std::getenv("XMB_ENGLISH") != nullptr;  // for the pictures of README
  int titles = 40;
  int month = 11;
  int hour = 15;
  bool application = true;
  std::string error;
  std::string typed;
  std::string calls;

  std::vector<xmb::TitleInfo> load_titles(const std::string&) override {
    static const char* names[] = {
        "Легенда о затерянном острове", "Super Racer 8 Deluxe", "Космический рейс 2",
        "Pixel Quest", "Хроники забытого королевства: Полное издание с дополнениями и бонусами",
        "Cooking Party", "Тетрис навсегда", "Forest Walk", "Город машин", "Night Train"};
    static const char* english_names[] = {
        "The Lost Island", "Super Racer 8 Deluxe", "Cosmic Flight 2", "Pixel Quest", "Chronicles of a Forgotten Kingdom",
        "Cooking Party", "Blocks Forever", "Forest Walk", "City of Cars", "Night Train"};
    static const char* authors[] = {"Northwind Games", "Studio Aurora", "Мельница"};
    std::vector<xmb::TitleInfo> out;
    for (int i = 0; i < titles; ++i) {
      xmb::TitleInfo title;
      title.id = kFirstTitle + static_cast<std::uint64_t>(i) * 0x2000;
      title.name = english ? english_names[i % 10] : names[i % 10];
      if (i >= 10) title.name += " " + std::to_string(i / 10 + 1);
      title.author = authors[i % (english ? 2 : 3)];
      title.version = "1." + std::to_string(i % 7) + ".0";
      // One game without an icon checks the placeholder. The pictures of README have ten covers.
      static const bool covers = std::ifstream("sdmc:/icons/9.png").good();
      if (i != 6 || covers) title.icon = "sdmc:/icons/" + std::to_string(i % (covers ? 10 : 8)) + ".png";
      title.play_seconds = static_cast<std::uint64_t>((i * 7919) % 300000);
      if (i % 5 != 4) title.last_played = 1797600000ULL - static_cast<std::uint64_t>(i) * 90000;
      title.launches = static_cast<std::uint32_t>(i % 5 != 4 ? i * 3 + 1 : 0);
      out.push_back(std::move(title));
    }
    return out;
  }
  std::vector<xmb::UserInfo> load_users() override {
    return {{"00000000000000000000000000000001", "rainhoop", "sdmc:/icons/1.png"},
            {"00000000000000000000000000000002", "Гость", ""}};
  }
  std::vector<xmb::HomebrewInfo> load_homebrew() override {
    std::vector<xmb::HomebrewInfo> out{{"sdmc:/hbmenu.nro", "Homebrew Menu", "switchbrew", "3.6.0", "sdmc:/icons/3.png", 100},
            {"sdmc:/switch/tool/tool.nro", "Example Tool", "Abel", "1.2", "", 200},
            {"sdmc:/switch/SwitchXMB (2).nro", "SwitchXMB", "rainhoop", new_version, ""}};
    if (std::ifstream("sdmc:/switch/mGBA.nro")) out.push_back({"sdmc:/switch/mGBA.nro", "mGBA", "endrift", "0.10", "", 50});
    if (std::ifstream("sdmc:/switch/ppsspp/PPSSPPSDL.nro")) out.push_back({"sdmc:/switch/ppsspp/PPSSPPSDL.nro", "PPSSPP", "Henrik", "1.17", "", 60});
    for (const char* name : {"dekopon/dekopon", "nethersx2/NetherSX2", "dolphin/dolphin", "cemu/cemu"}) {
      const std::string path = std::string("sdmc:/switch/") + name + ".nro";
      if (std::ifstream(path)) out.push_back({path, path.substr(path.rfind('/') + 1), "test", "1.0", "", 40});
    }
    return out;
  }
  std::string new_version = "1.0.0";  // an old copy
  bool updated = false;
  std::string apply_update(const std::string& path) override {
    calls += "update " + path + ";";
    return error;
  }
  // GitHub: "found", "none", "failed".
  std::string release = "none";
  xmb::UpdateStatus online;
  void update_check() override {
    calls += "ask github;";
    using State = xmb::UpdateStatus::State;
    online = {};
    online.state = release == "found" ? State::found : release == "failed" ? State::failed : State::newest;
    if (release != "found") return;
    online.version = "99.1.0";
    online.notes =
        "Исправлено\nФон темы появляется всегда, даже если памяти осталось мало\nМузыка после экрана блокировки продолжается "
        "с того же места\nРаспаковка тяжёлых тем больше не закрывает меню\nДобавлено\nОбновление с GitHub прямо из "
        "настроек, с проверкой файла\nДлинная строка для проверки переноса: она намеренно занимает больше одной строки окна…";
    online.size = 38ULL << 20;
  }
  void update_fetch(const std::string& path) override {
    calls += "fetch " + path + ";";
    online.state = xmb::UpdateStatus::State::loading;
    online.percent = 0;
  }
  void update_stop() override {
    if (online.state == xmb::UpdateStatus::State::loading) online.state = xmb::UpdateStatus::State::found;
  }
  xmb::UpdateStatus update_status() override {
    if (online.state == xmb::UpdateStatus::State::loading && (online.percent += 10) >= 100) {
      online.state = xmb::UpdateStatus::State::ready;
    }
    return online;
  }
  bool just_updated() override { return updated; }

  std::string launch_title(std::uint64_t id, const std::string& user) override {
    char text[40];
    std::snprintf(text, sizeof(text), "launch %016llx;", static_cast<unsigned long long>(id));
    calls += text;
    if (!user.empty()) calls += "as " + user + ";";
    return error;
  }
  const xmb::HomeMenu& home() override { return menu; }
  void resume_title() override { calls += "resume;"; }
  void close_title() override {
    calls += "close;";
    if (!slow_close) menu.running = 0;
  }
  bool slow_close = false;  // the game still saves: it ends with "running 0"
  xmb::home::InstallState home_install_state() override { return installed; }
  std::string install_home_menu() override {
    calls += "install home;";
    if (error.empty()) installed = xmb::home::InstallState::installed;
    return error;
  }
  std::string remove_home_menu() override {
    calls += "remove home;";
    if (error.empty()) installed = xmb::home::InstallState::absent;
    return error;
  }
  void home_options(const xmb::HomeOptions& options) override {
    if (!std::exchange(told_once, true) || options.lock_in_games != told.lock_in_games) calls += options.lock_in_games ? "lock games;" : "lock menu;";
    told = options;
  }
  xmb::HomeOptions told;
  bool told_once = false;
  void backlight(bool on) override { calls += on ? "screen on;" : "screen off;"; }
  void take_music_back() override {
    calls += "music back;";
    xmb::home::Playlist left;
    for (const char* name : {"01", "02", "03"}) left.songs.push_back(std::string("sdmc:/music/Северный ветер/") + name + ".mp3");
    left.at = 1;
    left.position = 5.0;
    mkdir("sdmc:/switch/SwitchXMB/system", 0777);
    if (!xmb::home::save_playlist("sdmc:/switch/SwitchXMB/system/music.txt", left)) calls += "no file;";
    menu.music = xmb::home::Music::handed_over;
  }
  std::string launch_homebrew_app(const std::string& path, const std::string& file, std::uint64_t host, const std::string&) override {
    char text[40];
    std::snprintf(text, sizeof(text), " in %016llx;", static_cast<unsigned long long>(host));
    calls += "app " + path + (file.empty() ? "" : " with " + file) + text;
    return error;
  }
  xmb::HomeMenu menu;
  xmb::home::InstallState installed = xmb::home::InstallState::absent;
  std::string launch_homebrew(const std::string& path, const std::string& file) override {
    calls += "homebrew " + path + (file.empty() ? "" : " with " + file) + ";";
    return error;
  }
  std::string run(xmb::SystemAction action, const std::string& argument) override {
    static const char* names[] = {"shutdown", "reboot", "sleep", "album", "controllers",
                                  "create_user", "edit_user_icon", "edit_user_name",
                                  "browser", "internet", "mii", "remap_buttons", "update_pads",
                                  "change_pin", "amiibo_owner", "amiibo_erase", "amiibo_restore", "restart_menu"};
    calls += std::string(names[static_cast<int>(action)]) + " " + argument + ";";
    return error;
  }
  bool keyboard(const std::string&, std::string& text, unsigned) override {
    if (typed.empty()) return false;
    text = std::exchange(typed, {});
    return true;
  }
  xmb::DeviceStatus status() override { return {battery, false, 1, 2}; }
  int battery = 82;
  xmb::SystemInfo system_info() override {
    return {"21.0.1", "Switch", "192.168.0.24", "Домашняя сеть", "192.168.0.1", "192.168.0.1, 1.1.1.1", 48ULL << 30, 128ULL << 30, 9ULL << 30, 26ULL << 30, "Switch OLED", "XTW00000000000"};
  }
  std::uint64_t title_size(std::uint64_t) override { return 14ULL << 30; }
  int brightness() override { return light_; }
  void set_brightness(int percent) override {
    light_ = percent;
    calls += "brightness " + std::to_string(percent) + ";";
  }
  int system_get(xmb::SystemOption option) override {
    const auto found = console_.find(option);
    if (found != console_.end()) return found->second;
    switch (option) {
      case xmb::SystemOption::volume: return 60;
      case xmb::SystemOption::vibration: return 100;
      case xmb::SystemOption::sleep_handheld: return 3;
      case xmb::SystemOption::sleep_saver: return 0;
      case xmb::SystemOption::nfc: return -1;  // a console without this setting
      default: return 1;
    }
  }
  int sleep_after() override { return sleep_plan; }
  int sleep_plan = 600;
  std::string system_set(xmb::SystemOption option, int value) override {
    calls += "set " + std::to_string(static_cast<int>(option)) + " " + std::to_string(value) + ";";
    if (error.empty()) console_[option] = value;
    return error;
  }
  std::vector<xmb::SystemEntry> system_list(xmb::SystemList list) override {
    const std::lock_guard lock(lists_mutex_);
    std::vector<xmb::SystemEntry> out;
    const auto add = [&](std::string id, std::string name) -> xmb::SystemEntry& {
      out.emplace_back();
      out.back().id = std::move(id);
      out.back().name = std::move(name);
      return out.back();
    };
    switch (list) {
      case xmb::SystemList::networks:
        add("0", "Домашняя сеть").active = true;
        add("1", "Cafe Guest");
        break;
      case xmb::SystemList::nearby: {
        const auto net = [&](const char* name, int signal, bool secured, bool known) -> xmb::SystemEntry& {
          xmb::SystemEntry& one = add(std::to_string(out.size()), name);
          one.value = signal;
          one.secured = secured;
          one.known = known;
          return one;
        };
        net("Домашняя сеть", 3, true, true).active = true;
        net("Cafe Guest", 2, false, true);
        net("TP-Link_5G", 2, true, false);
        net("Сосед сверху", 1, true, false);
        break;
      }
      case xmb::SystemList::headphones:
        if (!forgotten_) add("a1b2c3d4e5f6", "Wireless Buds").active = connected_ == "a1b2c3d4e5f6";
        if (searching_) add("001122334455", "Колонка на кухне").known = false;
        break;
      case xmb::SystemList::pads: {
        add("0", "Pro Controller").user = "1";
        out.back().value = 3;
        xmb::SystemEntry& left = add("32l", "Joy-Con, левый");
        left.value = 4;
        left.active = true;
        break;
      }
      case xmb::SystemList::software:
        for (std::uint64_t i = 0; i < 12; ++i) {
          xmb::SystemEntry& one = add(std::to_string(i), {});
          one.title = kFirstTitle + i * 0x2000;
          one.size = i == 11 || one.id == archived_ ? 0 : (16 - i) << 30;
        }
        break;
      case xmb::SystemList::saves:
        for (std::uint64_t i = 0; i < 5; ++i) {
          if (std::to_string(i) == deleted_) continue;
          xmb::SystemEntry& one = add(std::to_string(i), {});
          one.title = i == 4 ? 0x0100AAAA00001000ULL : kFirstTitle + i * 0x2000;
          one.size = (64 - i * 9) << 20;
          if (i != 2) one.user = "00000000000000000000000000000001";
        }
        break;
      case xmb::SystemList::time_zones:
        for (const char* name : {"Asia/Tokyo", "Asia/Yekaterinburg", "Europe/Berlin", "Europe/Moscow",
                                 "Europe/Samara", "America/New_York", "UTC"}) {
          add(name, name).active = zone_ == name;
        }
        std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.name < b.name; });
        break;
    }
    return out;
  }
  std::string system_do(xmb::SystemCommand command, const std::string& id) override {
    static const char* names[] = {"search", "stop", "connect", "disconnect", "forget",
                                  "forget pads", "archive", "delete save", "zone", "clock"};
    calls += std::string(names[static_cast<int>(command)]) + " " + id + ";";
    if (!error.empty()) return error;
    const std::lock_guard lock(lists_mutex_);
    using enum xmb::SystemCommand;
    if (command == headphones_search || command == headphones_stop) searching_ = command == headphones_search;
    if (command == headphones_connect) connected_ = id;
    if (command == headphones_disconnect) connected_.clear();
    if (command == headphones_forget) forgotten_ = true;
    if (command == archive_title) archived_ = id;
    if (command == delete_save) deleted_ = id;
    if (command == time_zone) zone_ = id;
    return {};
  }
  std::string calibration_start(const std::string& pad) override {
    calls += "calibrate " + pad + ";";
    stage = {};
    return error;
  }
  xmb::Calibration stage;
  xmb::Calibration calibration() override { return stage; }
  void calibration_stop() override { calls += "calibration ends;"; }
  std::string calibration_reset(const std::string& pad) override {
    calls += "factory " + pad + ";";
    return error;
  }
  std::string set_nickname(const std::string& name) override {
    calls += "nickname " + name + ";";
    return error;
  }
  std::string delete_title(std::uint64_t id) override {
    char text[40];
    std::snprintf(text, sizeof(text), "delete %016llx;", static_cast<unsigned long long>(id));
    calls += text;
    return error;
  }
  std::tm local_time() override {
    std::tm out{};
    out.tm_year = 126;
    out.tm_mon = month;
    out.tm_mday = 18;
    out.tm_hour = hour;
    out.tm_min = 25;
    out.tm_isdst = 0;
    std::mktime(&out);
    return out;
  }
  int language() override {  // of text.hpp; another one for the pictures of the translations
    const char* wanted = std::getenv("XMB_LANGUAGE");
    return wanted != nullptr ? std::atoi(wanted) : english ? 2 : 1;
  }
  bool application_mode() override { return application; }
  void play(xmb::Sound sound) override {
    ++sounds;
    if (sound == xmb::Sound::leave) calls += "sound leave;";
    if (sound == xmb::Sound::arrive) calls += "sound arrive;";
    if (sound == xmb::Sound::trophy) calls += "sound trophy;";
  }
  void set_volumes(int ui, int music) override {
    calls += "volume " + std::to_string(ui) + " " + std::to_string(music) + ";";
  }
  void load_way(const std::string& name) override {
    if (name.empty()) return;
    calls += "way " + name + ";";
    for (const char* end : {"_go.ogg", "_home.ogg"}) {
      if (!std::ifstream("romfs:/sounds/" + name + end).good()) calls += "no sound " + name + end + ";";
    }
  }
  void load_sounds(const std::string& folder) override { calls += "sounds " + folder + ";"; }
  void music_play(const std::string& path, bool) override {
    calls += "music " + path + ";";
    playing_ = true;
  }
  void music_stop() override { playing_ = false; }
  bool music_playing() override { return playing_; }
  void set_mixer(std::function<void(std::int16_t*, std::size_t)> mixer) override {
    calls += mixer ? "mixer on;" : "mixer off;";
    mixer_ = std::move(mixer);
  }
  std::vector<std::string> album_folders() override { return {"sdmc:/Nintendo/Album", "sdmc:/nand"}; }
  void keep_awake(bool on) override { calls += on ? "awake on;" : "awake off;"; }
  void art_key(const std::string&) override {}
  void art_search(xmb::ArtKind kind, const std::string& name) override {
    calls += "search " + std::to_string(static_cast<int>(kind)) + " " + name + ";";
    pending_.clear();
    if (name == "nothing") return;
    if (name == "Series") {  // only other games have a similar name
      for (const char* other : {"Series Dungeons II", "Series Legends", "Series Legends"}) {
        xmb::ArtItem item;
        item.kind = kind;
        item.label = other;
        pending_.push_back(std::move(item));
      }
      return;
    }
    static const char* sources[] = {"SteamGridDB", "Steam", "Nintendo"};
    for (int i = 0; i < 9; ++i) {
      xmb::ArtItem item;
      item.kind = kind;
      item.source = sources[i % 3];
      item.label = name;
      item.thumb = kind == xmb::ArtKind::icon
                       ? "sdmc:/icons/" + std::to_string(7 - i % 8) + ".png"
                       : "sdmc:/art/" + std::to_string(i % 4) + ".jpg";
      item.url = "https://example.test/" + std::to_string(i);
      pending_.push_back(std::move(item));
    }
  }
  void startup_search(const std::string& text, int page) override {
    calls += "startups " + text + " " + std::to_string(page) + ";";
    pending_.clear();
    if (text == "nothing") return;
    for (int i = 0; i < (page > 1 ? 7 : xmb::kStartupsPerPage); ++i) {
      xmb::ArtItem item;
      item.kind = xmb::ArtKind::startup;
      item.source = "someone";
      item.label = "Boot film " + std::to_string(i);
      item.thumb = "sdmc:/art/" + std::to_string(i % 4) + ".jpg";
      item.url = "https://example.test/" + std::to_string(page * 100 + i) + ".mp4";
      item.total = 8;
      pending_.push_back(std::move(item));
    }
  }
  void theme_search(const xmb::ThemeQuery& query) override {
    calls += "themes " + query.text + " " + std::to_string(static_cast<int>(query.order)) + " " +
             std::to_string(query.dynamic) + " " + std::to_string(query.page) + ";";
    pending_.clear();
    if (query.text == "nothing") return;
    static const char* names[] = {"PS2 Animated Theme", "Windows XP", "Journey", "Ночной город", "Retro Wave"};
    const int left = 52 - (query.page - 1) * xmb::kThemesPerPage;
    for (int i = 0; i < std::min(left, xmb::kThemesPerPage); ++i) {
      xmb::ArtItem item;
      item.kind = xmb::ArtKind::theme;
      item.id = "A" + std::to_string(query.page * 100 + i);
      item.label = names[i % 5];
      item.source = "someone|" + std::to_string(1200 - i * 7) + (i % 3 == 0 ? "|1" : "|0");
      item.thumb = "sdmc:/art/" + std::to_string(i % 4) + ".jpg";
      item.url = "https://api.themezer.net/" + item.id;
      item.large = "https://cdn/" + item.id + ".jpg";
      item.total = 52;
      pending_.push_back(std::move(item));
    }
  }
  void art_stop_download() override {
    calls += "stop download;";
    halted_ = true;
  }
  void art_cancel() override { pending_.clear(); }
  bool art_results(std::vector<xmb::ArtItem>& out) override {
    if (pending_.empty()) return false;
    out.push_back(std::move(pending_.front()));
    pending_.erase(pending_.begin());
    return true;
  }
  void art_fetch(const xmb::ArtItem& item, const std::string& stem) override {
    calls += "fetch " + item.url + ";";
    progress_ = 0;
    halted_ = false;
    theme_ = item.kind == xmb::ArtKind::theme;
    if (item.kind == xmb::ArtKind::theme) {
      std::ifstream in("sdmc:/switch/SwitchXMB/themes/sample.p3t", std::ios::binary);
      std::ofstream(stem + ".p3t", std::ios::binary) << in.rdbuf();
      return;
    }
    const std::string from = item.kind == xmb::ArtKind::video || item.kind == xmb::ArtKind::startup ? "sdmc:/art/film.mp4" : item.thumb;
    std::ifstream in(from, std::ios::binary);
    std::ofstream(stem + from.substr(from.rfind('.')), std::ios::binary) << in.rdbuf();
  }
  xmb::ArtDownload art_download() override {
    using State = xmb::ArtDownload::State;
    if (!error.empty() || halted_) return {State::failed, 0};
    progress_ = std::min(progress_ + (theme_ ? 1 : 2), 100);
    return {progress_ < 100 ? State::running : State::done, progress_};
  }
  void art_request(std::uint64_t, const std::string& name, const std::string&, bool all) override {
    calls += "request " + name + (all ? " everywhere;" : ";");
  }
  std::uint64_t art_poll() override { return 0; }
  // "Download" gives the first one asked for a picture of the sandbox.
  std::vector<xmb::CoverWanted> covers_wanted;
  void cover_request(std::vector<xmb::CoverWanted> list) override {
    calls += "covers " + std::to_string(list.size()) + ";";
    covers_wanted = std::move(list);
    if (!covers_wanted.empty()) covers_wanted.resize(1);
  }
  // Invented trophies. The key "wrong" is refused; the pictures come one after another.
  void trophy_ask(xmb::TrophyAsk what, int game, const std::string& user, const std::string& key) override {
    calls += "trophies " + std::to_string(static_cast<int>(what)) + " " + std::to_string(game) + " " + user + ";";
    xmb::TrophyPage page;
    page.ask = what;
    page.game = game;
    page.state = key == "wrong" ? xmb::TrophyPage::State::denied : xmb::TrophyPage::State::ready;
    if (key != "wrong" && what == xmb::TrophyAsk::games) {
      page.points = 1284;
      page.rows = {{1, "Cloud Courier", "SNES", "", "2026-12-17 20:14:03", 38, 119, 0},
                   {2, "Iron Comet", "Mega Drive", "", "2026-12-12 09:00:00", 24, 24, 0},
                   {3, "Fern Tactics", "Game Boy Advance", "", "2026-11-02 09:00:00", 0, 61, 0}};
    } else if (key != "wrong" && what == xmb::TrophyAsk::game) {
      page.rows = {{101, "First Delivery", "Finish the first route without losing a letter", "", "2026-12-17 20:14:03", 0, 0, 5},
                   {102, "Above the Storm", "Reach the lighthouse during the night of the storm", "", "2026-12-15 18:00:00", 0, 0, 10},
                   {103, "Every Last Letter", "Deliver all 120 letters of the winter season in one go, on the hard setting", "", "", 0, 0, 50},
                   {104, "Bird's Friend", "Feed the seagull at every pier", "", "", 0, 0, 5}};
    } else if (key != "wrong") {
      page.rows = {{101, "First Delivery", "Cloud Courier", "", "2026-12-17 20:14:03", 0, 0, 5}};
    }
    for (std::size_t n = 0; n < page.rows.size(); ++n) trophy_icons_.emplace_back(page.rows[n].id, "sdmc:/icons/" + std::to_string(n % 8) + ".png");
    trophy_pages_.push_back(std::move(page));
  }
  bool trophy_page(xmb::TrophyPage& page) override {
    if (trophy_pages_.empty()) return false;
    page = std::move(trophy_pages_.front());
    trophy_pages_.erase(trophy_pages_.begin());
    return true;
  }
  bool trophy_icon(int& id, std::string& path) override {
    if (trophy_icons_.empty()) return false;
    id = trophy_icons_.front().first;
    path = trophy_icons_.front().second;
    trophy_icons_.erase(trophy_icons_.begin());
    return true;
  }
  std::vector<xmb::TrophyPage> trophy_pages_;
  std::vector<std::pair<int, std::string>> trophy_icons_;
  bool cover_poll(std::uint64_t& id, std::string& path) override {
    if (covers_wanted.empty()) return false;
    id = covers_wanted.front().id;
    path = "sdmc:/icons/3.png";
    covers_wanted.clear();
    return true;
  }

  int sounds = 0;
  // The sound card: takes 1/60 s of sound.
  void listen() {
    std::vector<std::int16_t> out(1600);
    if (mixer_) mixer_(out.data(), 800);
    for (const std::int16_t v : out) loudest = std::max<int>(loudest, std::abs(v));
  }
  int loudest = 0;

 private:
  std::mutex lists_mutex_;  // they are read on a thread
  bool searching_ = false;
  bool forgotten_ = false;
  std::string connected_, archived_, deleted_, zone_ = "Europe/Moscow";
  int light_ = 70;
  bool playing_ = false;
  std::function<void(std::int16_t*, std::size_t)> mixer_;
  int progress_ = 0;
  bool halted_ = false;
  bool theme_ = false;
  std::map<xmb::SystemOption, int> console_;
  std::vector<xmb::ArtItem> pending_;
};

int failures = 0;
int checks = 0;

void check(bool ok, const std::string& what) {
  ++checks;
  if (!ok) ++failures;
  std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
}

bool capture(const std::string& path, int width, int height) {
  std::vector<std::uint8_t> pixels(static_cast<std::size_t>(width) * height * 4);
  glPixelStorei(GL_PACK_ALIGNMENT, 1);
  glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
  SDL_Surface* surface =
      SDL_CreateRGBSurfaceWithFormat(0, width, height, 24, SDL_PIXELFORMAT_RGB24);
  if (surface == nullptr) return false;
  unsigned low = 255;
  unsigned high = 0;
  for (int y = 0; y < height; ++y) {
    const std::uint8_t* from =
        pixels.data() + static_cast<std::size_t>(height - 1 - y) * width * 4;
    auto* to = static_cast<std::uint8_t*>(surface->pixels) + y * surface->pitch;
    for (int x = 0; x < width; ++x) {
      for (int c = 0; c < 3; ++c) to[x * 3 + c] = from[x * 4 + c];
      low = std::min<unsigned>(low, from[x * 4 + 1]);
      high = std::max<unsigned>(high, from[x * 4 + 1]);
    }
  }
  const bool saved = IMG_SavePNG(surface, path.c_str()) == 0;
  SDL_FreeSurface(surface);
  return saved && high > low + 20;  // a blank frame is a failure
}

}  // namespace

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  int width = 1280;
  int height = 720;
  std::string out = ".";
  std::string script;
  FakeConsole console;
  for (int i = 1; i + 1 < argc; i += 2) {
    const std::string key = argv[i];
    const std::string value = argv[i + 1];
    if (key == "--width") width = std::atoi(value.c_str());
    if (key == "--height") height = std::atoi(value.c_str());
    if (key == "--out") out = value;
    if (key == "--script") script = value;
    if (key == "--titles") console.titles = std::atoi(value.c_str());
    if (key == "--month") console.month = std::atoi(value.c_str()) - 1;
    if (key == "--hour") console.hour = std::atoi(value.c_str());
    if (key == "--applet") console.application = value != "1";
    if (key == "--update") console.new_version = value;
    if (key == "--home") {  // in place of the HOME menu, "1" or the suspended game
      console.application = false;
      console.menu.active = true;
      console.installed = xmb::home::InstallState::installed;
      if (value == "locked") {  // it woke up in a game with music
        console.menu.running = kFirstTitle;
        console.menu.locked = true;
        console.menu.music = xmb::home::Music::playing;
      } else if (value == "dark-before") {  // out of a game; the screen was turned off with music earlier
        console.menu.running = kFirstTitle;
        console.menu.music = xmb::home::Music::playing;
        console.menu.power_keys = 3;
      } else if (value == "app") {
        console.menu.running = kFirstTitle;
        console.menu.app = "sdmc:/hbmenu.nro";
      } else if (value == "rom") {
        console.menu.running = kFirstTitle;
        console.menu.app = "sdmc:/switch/mGBA.nro\nsdmc:/roms/GBA/Pocket Railway (Europe).gba";
      } else if (value != "1" && value != "music" && value != "old" && value != "updated") console.menu.running = std::stoull(value, nullptr, 16);
      if (value == "updated") console.updated = console.menu.old_service = true;
      if (value == "music") console.menu.music = xmb::home::Music::playing;
      if (value == "old") console.menu.old_service = true;
    }
  }

  open_log();
  if (SDL_Init(SDL_INIT_VIDEO) != 0) return 2;
  IMG_Init(IMG_INIT_PNG | IMG_INIT_JPG);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
  SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
  SDL_Window* window =
      SDL_CreateWindow("SwitchXMB", 0, 0, 1920, 1080, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
  if (window == nullptr) {
    std::printf("FAIL  window: %s\n", SDL_GetError());
    return 2;
  }
  SDL_GLContext context = SDL_GL_CreateContext(window);
  if (context == nullptr) {
    std::printf("FAIL  context: %s\n", SDL_GetError());
    return 2;
  }

  int result = 0;
  {
    xmb::render::renderer gfx;
    if (!gfx.initialize()) {
      std::printf("FAIL  renderer\n");
      return 2;
    }
    xmb::Launcher launcher(console);
    check(launcher.initialize(gfx, width, height), "launcher starts");

    const auto step = [&](double seconds) {
      const int frames = std::max(1, static_cast<int>(seconds * 60.0 + 0.5));
      for (int i = 0; i < frames; ++i) {
        launcher.update(1.0 / 60.0);
        console.listen();
        // Drawing requests textures, so draw now and then, not every step.
        if (i % 20 == 0) launcher.render();
      }
    };
    const auto settle = [&] {
      for (int i = 0; i < 600; ++i) {
        launcher.update(1.0 / 60.0);
        console.listen();
        if (i % 10 == 0) launcher.render();
        if (i > 70 && launcher.settled()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
      }
      return false;
    };
    const std::map<std::string, xmb::Button> buttons{
        {"up", xmb::Button::up},       {"down", xmb::Button::down}, {"left", xmb::Button::left},
        {"right", xmb::Button::right}, {"l", xmb::Button::l},       {"r", xmb::Button::r},
        {"zl", xmb::Button::zl},       {"zr", xmb::Button::zr},     {"a", xmb::Button::a},
        {"b", xmb::Button::b},         {"x", xmb::Button::x},       {"y", xmb::Button::y},
        {"plus", xmb::Button::plus},   {"minus", xmb::Button::minus}};

    std::ifstream file(script);
    check(file.good(), "script opens: " + script);
    std::string line;
    int number = 0;
    while (std::getline(file, line)) {
      ++number;
      std::istringstream words(line);
      std::string command;
      if (!(words >> command) || command[0] == '#') continue;
      std::string rest;
      std::getline(words >> std::ws, rest);
      std::istringstream arguments(rest);
      const std::string where = "line " + std::to_string(number) + ": ";
      if (command == "r") {  // down or up, without a press of its own
        std::string how;
        arguments >> how;
        launcher.hold_r(how == "down");
        step(0.05);
      } else if (command == "press" || command == "hold") {
        std::string name;
        int count = 1;
        arguments >> name >> count;
        const auto found = buttons.find(name);
        if (found == buttons.end()) {
          check(false, where + "unknown button " + name);
          continue;
        }
        for (int i = 0; i < std::max(1, count); ++i) {
          launcher.press(found->second, command == "hold" ? i : 0);
          step(command == "hold" ? 0.07 : 0.05);
        }
      } else if (command == "tap") {
        float x = 0.0f;
        float y = 0.0f;
        arguments >> x >> y;
        launcher.touch(xmb::Touch::down, x, y);
        step(0.05);
        launcher.touch(xmb::Touch::up, x, y);
        step(0.05);
      } else if (command == "wait") {
        step(std::atof(rest.c_str()));
      } else if (command == "watch") {  // by the clock on the wall: films keep to it
        const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(std::atof(rest.c_str()));
        while (std::chrono::steady_clock::now() < end) {
          step(0.02);
          std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
      } else if (command == "settle") {
        check(settle(), where + "settled at " + launcher.describe());
      } else if (command == "shot") {
        launcher.render();
        check(capture(out + "/" + rest + ".png", width, height), where + "shot " + rest);
      } else if (command == "expect") {
        const std::string now = launcher.describe();
        check(now.find(rest) != std::string::npos, where + "\"" + now + "\" has \"" + rest + "\"");
      } else if (command == "refute") {
        const std::string now = launcher.describe();
        check(now.find(rest) == std::string::npos, where + "\"" + now + "\" lacks \"" + rest + "\"");
      } else if (command == "called") {
        check(console.calls.find(rest) != std::string::npos,
              where + "console got \"" + rest + "\" in \"" + console.calls + "\"");
        console.calls.clear();
      } else if (command == "uncalled") {  // looks only: "called" forgets the calls
        check(console.calls.find(rest) == std::string::npos,
              where + "console was not asked for \"" + rest + "\" in \"" + console.calls + "\"");
      } else if (command == "heard" || command == "silent") {
        check((console.loudest > 300) == (command == "heard"), where + command + ", loudest " + std::to_string(console.loudest));
        console.loudest = 0;
      } else if (command == "quiet") {
        console.loudest = 0;
      } else if (command == "running") {  // what the service says is suspended: ID [.nro[|file]]
        std::string id;
        console.menu.app.clear();
        arguments >> id >> console.menu.app;
        std::replace(console.menu.app.begin(), console.menu.app.end(), '|', '\n');
        console.menu.running = std::stoull(id, nullptr, 16);
      } else if (command == "slow-close") {
        console.slow_close = true;
      } else if (command == "sleep") {
        launcher.lock();
        step(0.1);
      } else if (command == "power") {  // the power button, as the service tells it
        check(console.told.power_to_menu, where + "the menu wants to hear of the power button");
        ++console.menu.power_keys;
        step(0.1);
      } else if (command == "battery") {
        arguments >> console.battery;
      } else if (command == "refuse") {  // how many backgrounds find no memory
        arguments >> console.refusals;
      } else if (command == "short") {  // the memory runs out
        launcher.low_memory();
        launcher.rest_film();
      } else if (command == "memory") {  // MB free, MB in one piece, for so many seconds
        std::size_t free = 0, largest = 0;
        int seconds = 0;
        arguments >> free >> largest >> seconds;
        for (; seconds > 0; --seconds) {
          launcher.watch_memory(free << 20, largest << 20);
          step(1.0);
        }
      } else if (command == "stage") {  // of the calibration
        int state = 0;
        arguments >> state;
        console.stage.state = static_cast<xmb::Calibration::State>(state);
        console.stage.error = state == 3 ? "2202-0001" : "";
      } else if (command == "heap") {  // "- MB": since "heap" no more than that was taken
        static std::size_t before = 0;
        const std::size_t now = mallinfo2().uordblks + mallinfo2().hblkhd;
        int limit = 0;
        if (std::string sign; arguments >> sign >> limit) {
          const int taken = (static_cast<int>(now >> 10) - static_cast<int>(before >> 10)) / 1024;
          check(taken <= limit, where + "memory taken: " + std::to_string(taken) + " MB");
        }
        before = now;
      } else if (command == "card") {  // "-": the frame loop has read no folder since "card"
        if (rest == "-") check(g_folders == 0, where + "the menu does not wait for the card");
        g_folders = 0;
      } else if (command == "plan") {  // seconds until the console sleeps
        arguments >> console.sleep_plan;
      } else if (command == "has") {
        check(std::ifstream(rest).good(), where + "file " + rest);
      } else if (command == "foreign") {
        console.installed = xmb::home::InstallState::foreign;
      } else if (command == "github") {  // what it answers: found, none, failed
        console.release = rest;
      } else if (command == "fail") {
        console.error = rest == "-" ? "" : rest;
      } else if (command == "type") {
        console.typed = rest;
      } else if (command == "resize") {
        arguments >> width >> height;
        launcher.resize(width, height);
        step(0.1);
      } else if (command == "lose") {
        if (rest == "-") {
          check(g_lose == 0 && g_backgrounds >= 2, where + "a background that arrived in part is filled again");
        } else {
          arguments >> g_lose;
          g_backgrounds = 0;
        }
      } else if (command == "edges") {
        arguments >> g_edge_limit;
        g_edge_limit <<= 10;
      } else if (command == "depth") {
        arguments >> g_depth_limit;
        g_depth_limit <<= 10;
      } else if (command == "driver") {
        if (g_driver_limit != 0) check(g_driver_refused > 0, where + "the driver refused something");
        arguments >> g_driver_limit;
        g_driver_limit <<= 10;
        g_driver_refused = 0;
      } else if (command == "exit") {
        check(launcher.exit_requested(), where + "launcher asked to exit");
      } else {
        check(false, where + "unknown command " + command);
      }
    }

    check(g_driver_fell == 0, "nothing is drawn into a texture without memory");
    // Cost of the steady state on the CPU side: draw calls per frame.
    launcher.update(1.0 / 60.0);
    launcher.render();
    std::printf("INFO  draw calls %d, background %d%%\n", gfx.draw_calls(),
                launcher.background_percent());
    std::printf("INFO  pictures %zu MB\n", launcher.picture_bytes() >> 20);
    check(launcher.picture_bytes() < (90u << 20), "pictures keep to their memory");
    launcher.shutdown();
    const GLenum error = glGetError();
    check(error == GL_NO_ERROR, "no OpenGL errors");
    gfx.shutdown();
  }
  std::printf("RESULT  %d checks, %d failed, renderer %s\n", checks, failures,
              reinterpret_cast<const char*>(glGetString(GL_RENDERER)));
  result = failures == 0 ? 0 : 1;
  SDL_GL_DeleteContext(context);
  SDL_DestroyWindow(window);
  IMG_Quit();
  SDL_Quit();
  close_log();
  return result;
}
