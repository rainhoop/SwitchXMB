#pragma once

#include <cstdint>
#include <ctime>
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
  std::uint64_t sd_free = 0, sd_total = 0;
  std::uint64_t nand_free = 0, nand_total = 0;
};

enum class Sound { cursor, category, ok, cancel, option, launch };

enum class SystemAction {
  shutdown,
  reboot,
  sleep,
  album,
  controllers,
  create_user,
  edit_user_icon,
  edit_user_name,
  browser,
  home_menu,
};

class Platform {
 public:
  virtual ~Platform() = default;

  // Called first on every worker thread: moves it off the UI core.
  virtual void prepare_worker() {}

  // Loader-thread calls: may take seconds, never touch GL.
  virtual std::vector<TitleInfo> load_titles(const std::string& user) = 0;
  virtual std::vector<UserInfo> load_users() = 0;
  virtual std::vector<HomebrewInfo> load_homebrew() = 0;

  // Main-thread calls. They return "" on success or an error code to show.
  virtual std::string launch_title(std::uint64_t id) = 0;
  virtual std::string launch_homebrew(const std::string& path) = 0;
  virtual std::string run(SystemAction action, const std::string& argument) = 0;
  virtual bool keyboard(const std::string& header, std::string& text) = 0;

  virtual DeviceStatus status() = 0;
  virtual SystemInfo system_info() = 0;
  virtual std::uint64_t title_size(std::uint64_t id) = 0;
  // Screen brightness 0..100; -1 = not available.
  virtual int brightness() = 0;
  virtual void set_brightness(int percent) = 0;
  virtual std::tm local_time() = 0;
  virtual bool russian() = 0;
  virtual bool application_mode() = 0;

  virtual void play(Sound sound) = 0;
  virtual void set_volumes(int ui, int music) = 0;
  virtual void music_play(const std::string& path, bool loop) = 0;
  virtual void music_stop() = 0;
  virtual bool music_playing() = 0;

  // SteamGridDB artwork: request() queues a download, poll() reports a file
  // that has just arrived in the cache.
  virtual void art_configure(const std::string& key) = 0;
  virtual void art_request(std::uint64_t id, const std::string& name) = 0;
  virtual std::uint64_t art_poll() = 0;
};

}  // namespace xmb
