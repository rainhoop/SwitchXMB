#pragma once

#include <cstddef>
#include <cstdint>

// What the menu and the service that stands in for qlaunch tell each other.
// Both directions travel as applet storages of exactly these structures.
namespace xmb::home {

inline constexpr std::uint32_t kMagic = 0x4D485858;  // "XXHM"

enum class Command : std::uint32_t {
  none,
  ready,        // the menu has drawn its first frames
  launch,       // title, user
  resume,
  close_title,
  homebrew,     // the menu leaves and its loader starts another .nro
  album,
  browser,      // text = address
  internet,
  mii,
  sleep,
  reboot,
  shutdown,
  restore,      // bring the standard HOME menu back and restart
  homebrew_app, // text = .nro, title = the game it runs in place of, user
  music_back,   // the menu takes the music over, see jukebox.hpp
};

// Options the menu sends along with Command::ready, in Request::title.
inline constexpr std::uint64_t kLockInGames = 1;  // a lock screen also after sleeping in a game
inline constexpr std::uint64_t kPowerToMenu = 2;  // music plays: the power button only tells the menu
inline constexpr std::uint64_t kScreenOff = 4;    // the menu has turned the backlight off
// Request::text of Command::ready: how long opening took, for home.log.

enum class Music : std::uint32_t { none, playing, handed_over };

// Both structures only ever grow at the end: after an update the menu speaks
// to the older service until the console restarts.
struct Request {
  std::uint32_t magic = kMagic;
  Command command = Command::none;
  std::uint64_t title = 0;
  std::uint64_t user[2] = {};
  char text[512] = {};
};

struct Status {
  std::uint32_t magic = kMagic;
  std::uint32_t error = 0;       // why the last request failed, 0 = it did not
  std::uint64_t title = 0;       // suspended game
  std::uint32_t first = 0;       // the console has just been switched on
  std::uint32_t sleeping = 0;    // stop drawing: the console is going to sleep
  // Since 1.7
  char version[16] = {};         // of the service
  std::uint32_t locked = 0;      // woke up in a game: lock screen first, then back to it
  Music music = Music::none;
  char app[256] = {};            // the suspended "game" is this .nro
  // Since 1.13
  std::uint32_t power_keys = 0;  // counts presses of the power button left to the menu
};

inline constexpr std::size_t kOldStatus = 32;  // before 1.7

}  // namespace xmb::home
