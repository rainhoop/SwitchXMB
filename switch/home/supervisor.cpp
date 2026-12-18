#include "supervisor.hpp"

#include <cstdio>

namespace xmb::home {
namespace {

constexpr int kFailedStarts = 2;           // then the standard menu returns
constexpr int kMisses = 4;
constexpr std::uint64_t kMenuSilent = 25'000;
constexpr std::uint64_t kMenuHealthy = 60'000;
constexpr std::uint64_t kTitleSettles = 1'500;  // suspending a game that is still starting breaks am
constexpr std::uint64_t kSwitchWait = 1'500;
constexpr std::uint32_t kScreenSettles = 300;

}  // namespace

Status Supervisor::status() const {
  Status out;
  out.error = error_;
  out.title = title_;
  out.first = first_ ? 1 : 0;
  return out;
}

void Supervisor::boot() {
  const int failed = host_.failed_starts();
  if (failed >= kFailedStarts) {
    give_up("the last starts never reached the menu");
    return;
  }
  host_.set_failed_starts(failed + 1);
  start_menu();
}

void Supervisor::give_up(const char* why) {
  char text[160];
  std::snprintf(text, sizeof(text), "giving up: %s", why);
  host_.log(text);
  screen_ = Screen::nothing;
  misses_ = 0;
  if (host_.restore()) {
    host_.set_failed_starts(0);
    if (title_ != 0) {
      host_.title_stop();
      title_ = 0;
    }
    host_.power(true);
    return;
  }
  host_.log("the standard menu could not be restored, trying again");
  host_.pause(5'000);
}

void Supervisor::start_menu() {
  switching_ = false;
  ready_ = false;
  pending_ = {};
  menu_since_ = host_.now_ms();
  if (!host_.applet_start(Request{}, status())) {
    screen_ = Screen::nothing;
    menu_missed("it could not be started");
    return;
  }
  screen_ = Screen::menu;
  error_ = 0;
  first_ = false;
}

void Supervisor::menu_missed(const char* why) {
  ++misses_;
  char text[160];
  std::snprintf(text, sizeof(text), "menu: %s (%d in a row)", why, misses_);
  host_.log(text);
  if (misses_ >= kMisses) {
    give_up("the menu does not start");
  } else {
    host_.pause(500);
  }
}

void Supervisor::step() {
  Event event{};
  while (host_.next_event(event)) on_event(event);

  if (switching_ && host_.now_ms() - switching_since_ >= kSwitchWait) {
    host_.log("home: the screen was not confirmed, going on");
    start_menu();
  }

  if (title_ != 0 && !host_.title_running()) {
    host_.log("game: closed");
    host_.title_stop();
    title_ = 0;
    if (screen_ == Screen::title) {
      host_.home_front();
      host_.pause(kScreenSettles);
      start_menu();
    } else if (screen_ == Screen::menu) {
      host_.applet_tell(status());
    }
  }

  if (screen_ == Screen::menu) read_requests();
  if (screen_ == Screen::menu || screen_ == Screen::window) {
    if (!host_.applet_running()) {
      applet_finished();
    } else if (screen_ == Screen::menu && !ready_ && host_.now_ms() - menu_since_ >= kMenuSilent) {
      host_.applet_stop();
      screen_ = Screen::nothing;
      menu_missed("no sign of life");
    }
  } else if (screen_ == Screen::nothing) {
    start_menu();
  }
}

void Supervisor::read_requests() {
  Request request;
  while (host_.applet_read(request)) {
    if (request.magic != kMagic) continue;
    switch (request.command) {
      case Command::none: break;
      case Command::ready:
        if (!ready_) host_.set_failed_starts(0);
        ready_ = true;
        break;
      case Command::sleep: on_event(Event::sleep); break;
      case Command::close_title:
        if (title_ != 0) {
          host_.title_stop();
          title_ = 0;
          host_.applet_tell(status());
        }
        break;
      default: pending_ = request; break;  // carried out once the menu has left
    }
  }
}

void Supervisor::applet_finished() {
  const Screen was = screen_;
  if (was == Screen::menu) read_requests();
  host_.applet_stop();
  screen_ = Screen::nothing;
  if (was != Screen::menu) {
    start_menu();
    return;
  }
  if (pending_.command != Command::none) {
    misses_ = 0;
    const Request request = pending_;
    pending_ = {};
    carry_out(request);
    return;
  }
  if (ready_ && host_.now_ms() - menu_since_ >= kMenuHealthy) {
    misses_ = 0;
    return;  // it closed after a good while: simply start it again
  }
  menu_missed(ready_ ? "closed on its own" : "closed before it was ready");
}

void Supervisor::carry_out(const Request& request) {
  char text[120];
  std::snprintf(text, sizeof(text), "request %u, game %016llx",
                static_cast<unsigned>(request.command),
                static_cast<unsigned long long>(request.title));
  host_.log(text);
  switch (request.command) {
    case Command::launch:
      if (title_ == request.title && title_ != 0) break;  // the same game: go back to it
      if (title_ != 0) {
        host_.title_stop();
        title_ = 0;
      }
      error_ = host_.title_start(request);
      if (error_ != 0) {
        host_.home_front();
        return start_menu();
      }
      title_ = request.title;
      title_since_ = host_.now_ms();
      screen_ = Screen::title;
      return;
    case Command::resume: break;
    case Command::reboot:
    case Command::shutdown:
    case Command::restore:
      if (request.command == Command::restore && !host_.restore()) {
        error_ = 1;
        return start_menu();
      }
      if (title_ != 0) {
        host_.title_stop();
        title_ = 0;
      }
      host_.power(request.command != Command::shutdown);
      return start_menu();  // only reached when the console refused
    default:
      if (request.command == Command::homebrew) return start_menu();
      if (host_.applet_start(request, status())) {
        screen_ = Screen::window;
      } else {
        error_ = 1;
        start_menu();
      }
      return;
  }
  // Back to the suspended game.
  if (title_ != 0 && host_.title_front()) {
    screen_ = Screen::title;
    title_since_ = host_.now_ms();
  } else {
    start_menu();
  }
}

void Supervisor::on_home() {
  if (switching_) return;
  switch (screen_) {
    case Screen::title:
      if (host_.now_ms() - title_since_ < kTitleSettles) return;
      switching_ = true;
      switching_since_ = host_.now_ms();
      host_.home_front();
      return;
    case Screen::menu:
      if (pending_.command == Command::homebrew) {  // a homebrew app runs in its place
        pending_ = {};
        host_.applet_stop();
        return start_menu();
      }
      if (title_ == 0 || pending_.command != Command::none) return;
      host_.applet_stop();
      pending_ = {};
      pending_.command = Command::resume;
      {
        const Request back = pending_;
        pending_ = {};
        screen_ = Screen::nothing;
        carry_out(back);
      }
      return;
    case Screen::window:
      host_.applet_stop();
      return start_menu();
    case Screen::nothing: return;
  }
}

void Supervisor::on_event(Event event) {
  switch (event) {
    case Event::home: return on_home();
    case Event::foreground:
      if (!switching_) return;
      host_.pause(kScreenSettles);
      return start_menu();
    case Event::sleep:
      if (screen_ == Screen::menu) {
        Status going = status();
        going.sleeping = 1;
        host_.applet_tell(going);
        host_.pause(100);  // a few frames to notice
      }
      host_.sleep();
      return;
    case Event::awake:
      if (screen_ == Screen::title) {
        host_.title_front();
      } else {
        host_.home_front();
      }
      if (screen_ == Screen::menu) host_.applet_tell(status());
      return;
    case Event::card_removed:
      // Everything this menu consists of was on that card.
      host_.log("the SD card was removed");
      host_.pause(2'000);
      host_.power(false);
      return;
    case Event::reboot:
    case Event::shutdown:
      if (screen_ == Screen::menu || screen_ == Screen::window) {
        host_.applet_stop();
      }
      screen_ = Screen::nothing;
      if (title_ != 0) {
        host_.title_stop();
        title_ = 0;
      }
      host_.power(event == Event::reboot);
      return;
  }
}

}  // namespace xmb::home
