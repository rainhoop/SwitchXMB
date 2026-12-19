#include "supervisor.hpp"

#include <cstdio>
#include <cstring>

namespace xmb::home {
namespace {

constexpr int kFailedStarts = 2;           // then the standard menu returns
constexpr int kMisses = 4;
constexpr std::uint64_t kFirstMenuSilent = 25'000;  // right after the console starts
constexpr std::uint64_t kMenuSilent = 12'000;
constexpr std::uint64_t kCloseWait = 6'000;   // a game may save before it goes
constexpr std::uint64_t kKillWait = 3'000;
constexpr std::uint64_t kMusicGap = 700;
constexpr std::uint64_t kMenuHealthy = 60'000;
constexpr std::uint64_t kTitleSettles = 1'500;  // suspending a game that is still starting breaks am
constexpr std::uint64_t kSwitchWait = 1'500;
constexpr std::uint32_t kScreenSettles = 300;
constexpr std::uint64_t kSleepFails = 5'000;

}  // namespace

Status Supervisor::status() const {
  Status out;
  out.error = error_;
  out.title = title_;
  out.first = first_ ? 1 : 0;
  out.locked = locked_ ? 1 : 0;
  out.music = music_;
  app_.copy(out.app, sizeof(out.app) - 1);
  std::strncpy(out.version, XMB_VERSION, sizeof(out.version) - 1);
  return out;
}

void Supervisor::note(const char* format, std::uint64_t ms) {
  char text[120];
  std::snprintf(text, sizeof(text), format, static_cast<unsigned long long>(ms));
  host_.log(text);
}

void Supervisor::forget_title() {
  if (title_ != 0) host_.title_stop();
  title_ = 0;
  app_.clear();
  closing_ = 0;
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
    forget_title();
    host_.power(true);
    return;
  }
  host_.log("the standard menu could not be restored, trying again");
  host_.pause(5'000);
}

void Supervisor::start_menu() {
  if (music_at_ != 0) {
    music_at_ = 0;
    if (host_.music_start()) music_ = Music::playing;
  }
  switching_ = false;
  covered_since_ = 0;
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
  locked_ = false;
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

  // The console refused to sleep: the game must not stay behind the black picture.
  if (covered_since_ != 0 && host_.now_ms() - covered_since_ >= kSleepFails) {
    host_.log("sleep: no word about waking up, going on");
    host_.music_pause(false);
    locked_ = true;
    start_menu();
  }

  if (music_at_ != 0 && host_.now_ms() >= music_at_) {
    music_at_ = 0;
    if (host_.music_start()) music_ = Music::playing;
  }

  if (closing_ == 1 && host_.now_ms() - closing_since_ >= kCloseWait && host_.title_running()) {
    host_.log("the game ignored the request to close");
    host_.title_kill();
    closing_ = 2;
  }
  const bool lost = closing_ == 2 && host_.now_ms() - closing_since_ >= kCloseWait + kKillWait;
  if (title_ != 0 && (lost || !host_.title_running())) {
    host_.log("game: closed");
    forget_title();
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
    } else if (screen_ == Screen::menu && !ready_ && host_.now_ms() - menu_since_ >= (first_ ? kFirstMenuSilent : kMenuSilent)) {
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
        if (!ready_) {
          host_.set_failed_starts(0);
          note("menu: on the screen after %llu ms", host_.now_ms() - menu_since_);
          if (request.text[0] != '\0') host_.log(request.text);
        }
        ready_ = true;
        first_ = false;
        lock_in_games_ = (request.title & kLockInGames) != 0;
        break;
      case Command::sleep: on_event(Event::sleep); break;
      case Command::close_title:
        // The menu stays usable meanwhile; step() notices the end.
        if (title_ != 0 && closing_ == 0) {
          closing_ = 1;
          closing_since_ = host_.now_ms();
          host_.title_ask_exit();
        }
        break;
      case Command::music_back:
        if (music_ == Music::playing) {
          host_.music_hand_over();
          music_ = Music::handed_over;
          host_.applet_tell(status());
        }
        break;
      case Command::homebrew:
        host_.log("homebrew in the place of the menu");
        if (music_ != Music::playing) music_at_ = host_.now_ms() + kMusicGap;
        pending_ = request;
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
  first_ = false;
  music_at_ = 0;
  if (music_ != Music::playing) music_ = host_.music_start() ? Music::playing : Music::none;
  switch (request.command) {
    case Command::launch:
    case Command::homebrew_app: {
      const std::string app = request.command == Command::homebrew_app ? request.text : "";
      if (title_ == request.title && title_ != 0 && app_ == app) break;  // the same one: go back to it
      forget_title();
      error_ = host_.title_start(request);
      if (error_ != 0) {
        host_.home_front();
        return start_menu();
      }
      title_ = request.title;
      app_ = app;
      title_since_ = host_.now_ms();
      screen_ = Screen::title;
      return;
    }
    case Command::resume: break;
    case Command::reboot:
    case Command::shutdown:
    case Command::restore:
      if (request.command == Command::restore && !host_.restore()) {
        error_ = 1;
        return start_menu();
      }
      forget_title();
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
      if (host_.now_ms() - title_since_ < kTitleSettles) return note("home: too early, %llu ms after the start", host_.now_ms() - title_since_);
      note("home: pressed %llu ms after the start", host_.now_ms() - title_since_);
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
      if (title_ == 0 || closing_ != 0 || pending_.command != Command::none) return;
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
      note("home: the screen is free after %llu ms", host_.now_ms() - switching_since_);
      host_.pause(kScreenSettles);
      return start_menu();
    case Event::sleep:
      host_.music_pause(true);
      if (screen_ == Screen::menu && pending_.command == Command::none) {
        Status going = status();
        going.sleeping = 1;
        host_.applet_tell(going);
        host_.pause(100);  // a few frames to notice
      }
      // The game leaves the screen before the sleep, else its last frame is the
      // first thing to be seen after it, until the lock screen has been opened.
      if (screen_ == Screen::title && lock_in_games_ && !switching_ && covered_since_ == 0 &&
          host_.now_ms() - title_since_ >= kTitleSettles) {
        host_.home_front();
        host_.pause(kScreenSettles);
        covered_since_ = host_.now_ms();
      }
      host_.sleep();
      return;
    case Event::awake:
      host_.awake();
      host_.music_pause(false);
      if (screen_ == Screen::title && lock_in_games_ && !switching_) {
        if (covered_since_ == 0) {
          host_.home_front();
          host_.pause(kScreenSettles);
        }
        locked_ = true;
        return start_menu();
      }
      if (screen_ == Screen::title) {
        host_.title_front();
      } else {
        host_.home_front();
      }
      if (screen_ == Screen::menu && pending_.command == Command::none) host_.applet_tell(status());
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
      forget_title();
      host_.power(event == Event::reboot);
      return;
  }
}

}  // namespace xmb::home
