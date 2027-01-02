#include "supervisor.hpp"

#include <cstdio>
#include <cstring>
#include <utility>

namespace xmb::home {
namespace {

constexpr int kFailedStarts = 2;           // then the standard menu returns
constexpr int kMisses = 4;
constexpr std::uint64_t kFirstMenuSilent = 25'000;  // right after the console starts
constexpr std::uint64_t kMenuSilent = 12'000;
constexpr std::uint64_t kMorePatience = 8'000;  // after every start that was given up
// Homebrew that keeps the card busy slows reading the menu down to a crawl, and
// a menu closed half read has to begin again. HOME leads back meanwhile.
constexpr std::uint64_t kSilentBesideGame = 40'000;
constexpr int kMissesBesideGame = 2;       // then the game comes back, the console is not restarted
constexpr std::uint64_t kCloseWait = 6'000;   // a game may save before it goes
constexpr std::uint64_t kKillWait = 3'000;
constexpr std::uint64_t kMusicGap = 700;
constexpr std::uint64_t kMenuHealthy = 60'000;
constexpr std::uint64_t kTitleSettles = 1'500;  // suspending a game that is still starting breaks am
constexpr std::uint64_t kSwitchWait = 1'500;
constexpr std::uint64_t kAskAgain = 500;  // firmware 23 may not answer the first time
constexpr std::uint32_t kScreenSettles = 300;
// The menu is usually there after two seconds. Lines in between show whether this service
// still runs when a console freezes.
constexpr std::uint64_t kSlowMenu = 3'000;
constexpr std::uint64_t kBedWait = 5'000;  // for the lock screen, then the console sleeps anyway

}  // namespace

Status Supervisor::status() const {
  Status out;
  out.error = error_;
  out.title = title_;
  out.first = first_ ? 1 : 0;
  out.locked = locked_ ? 1 : 0;
  out.sleeping = bed_ != Bed::none ? 1 : 0;
  out.music = bed_ != Bed::none ? Music::none : music_;  // nothing to take over before the sleep
  out.power_keys = power_keys_;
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
  lit();
  switching_ = false;
  ready_ = false;
  power_to_menu_ = false;
  power_unheard_ = false;
  pending_ = {};
  menu_since_ = host_.now_ms();
  told_waiting_ = 0;
  if (!host_.applet_start(Request{}, status())) {
    screen_ = Screen::nothing;
    menu_missed("it could not be started");
    return;
  }
  screen_ = Screen::menu;
  error_ = 0;
  locked_ = false;
}

// Whatever happened to a menu that had turned the screen off.
void Supervisor::lit() {
  if (std::exchange(dark_, false)) host_.light();
}

void Supervisor::tell_power() {
  ++power_keys_;
  power_unheard_ = true;
  host_.applet_tell(status());
}

std::uint64_t Supervisor::patience() const {
  if (first_) return kFirstMenuSilent;
  if (title_ != 0 && closing_ == 0) return kSilentBesideGame;
  return kMenuSilent + kMorePatience * static_cast<std::uint64_t>(misses_);
}

void Supervisor::menu_missed(const char* why) {
  ++misses_;
  char text[160];
  std::snprintf(text, sizeof(text), "menu: %s (%d in a row)", why, misses_);
  host_.log(text);
  if (misses_ >= kMissesBesideGame && title_ != 0 && closing_ == 0 && host_.title_running() && host_.title_front()) {
    host_.log("menu: back to the game, which goes on");
    misses_ = 0;
    screen_ = Screen::title;
    title_since_ = host_.now_ms();
  } else if (misses_ >= kMisses) {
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
    screen_owed_ = true;
    start_menu();
    host_.home_front();  // the menu is part of this program: it is seen only when this one is
  } else if (switching_ && host_.now_ms() - switching_since_ >= kAskAgain * static_cast<std::uint64_t>(screen_asked_)) {
    ++screen_asked_;
    host_.log("home: no answer, asking for the screen again");
    host_.home_front();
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
  if (bed_ != Bed::none) go_to_bed();
  if (screen_ == Screen::menu || screen_ == Screen::window) {
    if (screen_ == Screen::menu && !ready_ && host_.now_ms() - menu_since_ >= told_waiting_ + kSlowMenu) {
      told_waiting_ = host_.now_ms() - menu_since_;
      note("menu: still opening after %llu ms", told_waiting_);
    }
    if (!host_.applet_running()) {
      applet_finished();
    } else if (screen_ == Screen::menu && !ready_ && host_.now_ms() - menu_since_ >= patience()) {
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
        power_to_menu_ = (request.title & kPowerToMenu) != 0;
        dark_ = (request.title & kScreenOff) != 0;
        power_unheard_ = false;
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
  lit();
  screen_ = Screen::nothing;
  if (was != Screen::menu) {
    note("the window of the system was open for %llu ms", host_.now_ms() - menu_since_);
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
        menu_since_ = host_.now_ms();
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

void Supervisor::go_to_bed() {
  if (bed_ == Bed::waiting) {
    if (screen_ == Screen::title) {
      if (host_.now_ms() - title_since_ < kTitleSettles) return;
      host_.home_front();
      host_.pause(kScreenSettles);
      locked_ = true;
      bed_ = Bed::opening;
      return start_menu();
    }
    bed_ = Bed::opening;  // the game ended meanwhile, the menu opens by itself
  }
  if (!ready_ && host_.now_ms() - bed_since_ < kBedWait) return;
  note("sleep: the lock screen was ready after %llu ms", host_.now_ms() - bed_since_);
  bed_ = Bed::none;
  host_.sleep();
}

void Supervisor::on_home() {
  if (switching_ || bed_ != Bed::none) return;
  switch (screen_) {
    case Screen::title:
      if (host_.now_ms() - title_since_ < kTitleSettles) return note("home: too early, %llu ms after the start", host_.now_ms() - title_since_);
      note("home: pressed %llu ms after the start", host_.now_ms() - title_since_);
      switching_ = true;
      switching_since_ = host_.now_ms();
      screen_asked_ = 1;
      screen_owed_ = false;
      host_.home_front();
      return;
    case Screen::menu:
      if (dark_) return tell_power();  // only lights the screen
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
      if (std::exchange(screen_owed_, false)) note("home: the screen came late, after %llu ms", host_.now_ms() - switching_since_);
      if (!switching_) return;
      note("home: the screen is free after %llu ms", host_.now_ms() - switching_since_);
      host_.pause(kScreenSettles);
      return start_menu();
    case Event::power_button:
      // A menu that does not answer must not keep the console from sleeping.
      if (screen_ == Screen::menu && power_to_menu_ && !power_unheard_ && pending_.command == Command::none) {
        return tell_power();
      }
      return on_event(Event::sleep);
    case Event::sleep:
      if (bed_ != Bed::none) return;  // on the way already
      host_.music_pause(true);
      if (screen_ == Screen::menu && pending_.command == Command::none) {
        Status going = status();
        going.sleeping = 1;
        host_.applet_tell(going);
        host_.pause(100);  // a few frames to notice
      }
      if (screen_ == Screen::title && lock_in_games_ && !switching_) {
        bed_ = Bed::waiting;
        bed_since_ = host_.now_ms();
        return go_to_bed();
      }
      host_.sleep();
      return;
    case Event::awake:
      host_.awake();
      bed_ = Bed::none;
      host_.music_pause(false);
      if (screen_ == Screen::title && lock_in_games_ && !switching_) {
        host_.home_front();
        host_.pause(kScreenSettles);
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
