#pragma once

#include "protocol.hpp"

#include <cstdint>
#include <string>

// Decides what is on the screen while SwitchXMB replaces the HOME menu: the
// menu, a system window, a homebrew app or a game. Knows nothing about libnx,
// so the rules are tested on a computer (tests/home_tests.cpp).
namespace xmb::home {

enum class Event { home, foreground, sleep, awake, card_removed, reboot, shutdown };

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

  // What is on the screen until the menu has drawn itself. Returns at once.
  virtual void curtain_set(bool on, std::uint32_t top, std::uint32_t bottom) = 0;
  virtual void curtain_raise(bool from_game) = 0;
  virtual void curtain_drop() = 0;

  // The music of the menu while the menu is not there.
  virtual bool music_start() = 0;     // if the menu left some
  virtual void music_hand_over() = 0;  // stop and write down where
  virtual void music_pause(bool on) = 0;

  virtual void sleep() = 0;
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
  void give_up(const char* why);
  void forget_title();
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
  void cover(bool from_game);
  void uncover();
  bool covered_ = false;
  bool lock_in_games_ = false;
  bool locked_ = false;
  Music music_ = Music::none;
  std::uint64_t music_at_ = 0;       // homebrew in the menu's place: start a little later
  bool first_ = true;
  bool ready_ = false;
  int misses_ = 0;
  std::uint64_t menu_since_ = 0;
  std::uint64_t title_since_ = 0;
  bool switching_ = false;           // HOME pressed in a game, screen not ours yet
  std::uint64_t switching_since_ = 0;
};

}  // namespace xmb::home
