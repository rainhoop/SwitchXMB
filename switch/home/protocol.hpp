#pragma once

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
};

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
};

}  // namespace xmb::home
