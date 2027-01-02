#pragma once

#include "launcher/platform.hpp"

#include <memory>

namespace xmb {

// The real console behind the launcher (libnx, SDL2_mixer, SteamGridDB).
// `self` is the path of the running .nro, so it is not listed among the apps.
// `home`: started by the service of switch/home as the HOME menu.
// `main_core`: the processor core of the frame loop. May be called on another one.
std::unique_ptr<Platform> make_switch_platform(const char* self, bool home, unsigned main_core);

// Not opened with the memory of a game: as the HOME menu or from the album.
bool small_memory();

// Opened by the service while a game waits behind the menu. Before the platform is made.
bool game_behind();

// The part of the HOME menu the frame loop deals with.
class HomeShell {
 public:
  virtual ~HomeShell() = default;
  virtual void poll() = 0;            // news from the service
  virtual void ready(const char* times) = 0;  // the picture is on the screen; for home.log
  virtual bool leaving() const = 0;   // a request is waiting for this window to close
  virtual bool handing_over() const = 0;  // the same process starts another .nro
  virtual bool sleeping() const = 0;  // draw nothing for now
};
HomeShell& home_shell(Platform& platform);
// Puts the new .nro in place, if there is one. Only once romfs is closed: it
// keeps the old file open.
void finish_update();

}  // namespace xmb
