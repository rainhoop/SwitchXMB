#pragma once

#include "protocol.hpp"

#include <cstdint>
#include <string>
#include <utility>

// Decides what is on the screen while SwitchXMB replaces the HOME menu: the
// menu, a system window, a homebrew app or a game. Knows nothing about libnx,
// so the rules are tested on a computer (tests/home_tests.cpp).
namespace xmb::home {

enum class Event { home, foreground, sleep, awake, card_removed, reboot, shutdown, power_button };

// Whether a game is still there. A collection ends its first program to start the
// chosen one: for a moment there is no process, but the system does not call the
// game finished. Letting go of it then leaves the console without a working HOME.
class TitleWatch {
 public:
  enum class Now { alive, left, back, over };  // left and back are told once

  void start(std::uint64_t now) { *this = TitleWatch{}; since_ = now; }
  void asked_to_close() { asked_ = true; }
  Now look(std::uint64_t now, bool process, bool finished) {
    if (process) {
      const bool back = std::exchange(left_, false);
      seen_ = true;
      return back ? Now::back : Now::alive;
    }
    if (!seen_) return now - since_ < kStarts ? Now::alive : Now::over;
    if (finished || asked_) return Now::over;
    if (!left_) {
      left_ = true;
      since_ = now;
      return Now::left;
    }
    return now - since_ < kNextProgram ? Now::alive : Now::over;
  }

 private:
  static constexpr std::uint64_t kStarts = 10'000;
  static constexpr std::uint64_t kNextProgram = 15'000;
  std::uint64_t since_ = 0;  // the start, later the moment the process went
  bool seen_ = false;
  bool left_ = false;
  bool asked_ = false;
};

class Host {
 public:
  virtual ~Host() = default;

  virtual std::uint64_t now_ms() = 0;
  virtual void pause(std::uint32_t ms) = 0;
  virtual void log(const char* text) = 0;
  virtual bool next_event(Event& event) = 0;

  // One applet at a time: the menu (Command::none) or a system window.
  virtual bool applet_start(const Request& what, const Status& status) = 0;
  virtual bool applet_running() = 0;
  virtual bool applet_read(Request& request) = 0;  // also after it has finished
  virtual void applet_tell(const Status& status) = 0;
  virtual void applet_stop() = 0;

  virtual std::uint32_t title_start(const Request& request) = 0;  // 0 = started
  virtual bool title_running() = 0;
  virtual bool title_front() = 0;
  virtual void title_stop() = 0;   // closes it if needed (waits) and forgets it
  virtual void title_ask_exit() = 0;  // these two return at once
  virtual void title_kill() = 0;
  virtual void home_front() = 0;

  // The music of the menu while the menu is not there.
  virtual bool music_start() = 0;     // if the menu left some
  virtual void music_hand_over() = 0;  // stop and write down where
  virtual void music_pause(bool on) = 0;

  virtual void sleep() = 0;
  virtual void awake() = 0;  // writes down how the night went
  virtual void light() = 0;  // the backlight, after a menu that left it off
  virtual void power(bool reboot) = 0;

  // Starts of the console that never reached the menu; kept on the card.
  virtual int failed_starts() = 0;
  virtual void set_failed_starts(int count) = 0;
  virtual bool restore() = 0;      // the standard menu comes back at the next start
};

class Supervisor {
 public:
  explicit Supervisor(Host& host) : host_(host) {}

  void boot();
  void step();

  enum class Screen { nothing, menu, window, title };
  Screen screen() const { return screen_; }

 private:
  void on_event(Event event);
  void on_home();
  void read_requests();
  void applet_finished();
  void carry_out(const Request& request);
  void start_menu();
  void menu_missed(const char* why);
  std::uint64_t patience() const;  // for the first sign of life of the menu
  void give_up(const char* why);
  void forget_title();
  void go_to_bed();
  void lit();
  void tell_power();
  void note(const char* format, std::uint64_t ms);
  Status status() const;

  Host& host_;
  Screen screen_ = Screen::nothing;
  Request pending_{};
  std::uint64_t title_ = 0;
  std::uint32_t error_ = 0;
  std::string app_;                  // .nro that runs as a game, "" = a real game
  int closing_ = 0;                  // 1 asked to exit, 2 killed
  std::uint64_t closing_since_ = 0;
  bool lock_in_games_ = false;
  bool power_to_menu_ = false;
  bool dark_ = false;                // the menu plays music with the screen off
  bool power_unheard_ = false;       // the menu has not answered the last press
  std::uint32_t power_keys_ = 0;
  bool locked_ = false;
  // Power pressed in a game: the menu opens behind the black picture first, so
  // that the lock screen is there the moment the console wakes up.
  enum class Bed { none, waiting, opening } bed_ = Bed::none;
  std::uint64_t bed_since_ = 0;
  Music music_ = Music::none;
  std::uint64_t music_at_ = 0;       // homebrew in the menu's place: start a little later
  bool first_ = true;
  bool ready_ = false;
  int misses_ = 0;
  std::uint64_t menu_since_ = 0;      // also of a system window
  std::uint64_t told_waiting_ = 0;   // how long the menu had been opening when the log last said so
  std::uint64_t title_since_ = 0;
  bool switching_ = false;           // HOME pressed in a game, screen not ours yet
  std::uint64_t switching_since_ = 0;
  int screen_asked_ = 0;             // how often, since HOME was pressed
  bool screen_owed_ = false;         // the menu opened without the system saying that the screen is ours
};

}  // namespace xmb::home
