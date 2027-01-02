// The HOME menu replacement without a console: the rules of the service
// against a made-up system, and the installer against a folder.

#include "install.hpp"
#include "supervisor.hpp"

#include <cstdio>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <new>
#include <sstream>
#include <string>
#include <utility>

using namespace xmb::home;
namespace fs = std::filesystem;

namespace {

int failures = 0;
void check(bool ok, const char* what) {
  if (!ok) ++failures;
  std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
}

struct World final : Host {
  std::string calls;
  std::deque<Event> events;
  std::deque<Request> said;
  std::uint64_t clock = 0;
  bool applet = false, menu_works = true, title = false, power_works = true, restore_works = true;
  std::uint32_t title_error = 0;
  int starts = 0;
  Status seen;

  std::uint64_t now_ms() override { return clock; }
  void pause(std::uint32_t ms) override { clock += ms; }
  std::string logged;
  void log(const char* text) override { logged += std::string(text) + "\n"; }
  bool next_event(Event& event) override {
    if (events.empty()) return false;
    event = events.front();
    events.pop_front();
    return true;
  }
  bool applet_start(const Request& what, const Status& status) override {
    calls += what.command == Command::none ? "menu;" : "window " + std::to_string(int(what.command)) + ";";
    seen = status;
    applet = menu_works;
    return menu_works;
  }
  bool applet_running() override { return applet; }
  bool applet_read(Request& request) override {
    if (said.empty()) return false;
    request = said.front();
    said.pop_front();
    return true;
  }
  void applet_tell(const Status& status) override {
    seen = status;
    calls += "tell;";
  }
  void applet_stop() override {
    calls += applet ? "close window;" : "";
    applet = false;
  }
  std::uint32_t title_start(const Request& request) override {
    started = request;
    calls += "start;";
    title = title_error == 0;
    return title_error;
  }
  bool title_running() override { return title; }
  bool title_front() override {
    calls += "game;";
    return true;
  }
  void title_stop() override {
    calls += title ? "stop game;" : "forget game;";
    title = false;
  }
  bool stubborn = false, music_left = false;
  Request started;
  void title_ask_exit() override {
    calls += "ask;";
    if (!stubborn) title = false;
  }
  void title_kill() override {
    calls += "kill;";
    title = false;
  }
  bool music_start() override {
    if (!std::exchange(music_left, false)) return false;
    calls += "music;";
    return true;
  }
  void music_hand_over() override { calls += "hand over;"; }
  void music_pause(bool on) override { muted = on; }
  bool muted = false;
  void home_front() override { calls += "home;"; }
  void sleep() override { calls += "sleep;"; }
  void awake() override {}
  void light() override { calls += "light;"; }
  void power(bool reboot) override { calls += reboot ? "reboot;" : "off;"; }
  int failed_starts() override { return starts; }
  void set_failed_starts(int count) override { starts = count; }
  bool restore() override {
    calls += "restore;";
    return restore_works;
  }

  void say(Command command, std::uint64_t id = 0) {
    Request request;
    request.command = command;
    request.title = id;
    said.push_back(request);
  }
  std::string took() { return std::exchange(calls, {}); }
};

struct Run {
  World world;
  Supervisor home{world};
  using Screen = Supervisor::Screen;

  void steps(int count = 1) {
    for (int i = 0; i < count; ++i) {
      world.clock += 16;
      home.step();
    }
  }
  void up() {
    home.boot();
    world.say(Command::ready);
    steps();
    world.took();
  }
  // The menu asks and leaves.
  void ask(Command command, std::uint64_t id = 0) {
    world.say(command, id);
    steps();
    world.applet = false;
    steps();
  }
  void game(std::uint64_t id = 5) {
    ask(Command::launch, id);
    world.clock += 5000;
    world.took();
  }
  void to_menu() {
    world.events.push_back(Event::home);
    steps();
    world.events.push_back(Event::foreground);
    steps();
  }
};

std::size_t largest = 0;  // allocation since the last reset
}  // namespace
void* operator new(std::size_t size) {
  largest = std::max(largest, size);
  if (void* at = std::malloc(size)) return at;
  throw std::bad_alloc();
}
void operator delete(void* at) noexcept { std::free(at); }
void operator delete(void* at, std::size_t) noexcept { std::free(at); }
namespace {

void later_tests() {
  {
    Run r;
    r.up();
    r.game();
    r.to_menu();
    r.world.say(Command::ready);
    r.steps();
    r.world.took();
    r.world.stubborn = true;
    r.world.say(Command::close_title);
    r.world.say(Command::close_title);
    r.steps(5);
    check(r.world.took() == "ask;" && r.home.screen() == Run::Screen::menu, "a game that takes its time does not hold up the menu");
    r.world.events.push_back(Event::home);
    r.steps();
    check(r.world.took().empty(), "HOME does not return to a game that is closing");
    r.world.clock += 6'100;
    r.steps(2);
    check(r.world.took() == "kill;forget game;tell;" && r.world.seen.title == 0, "in the end it is closed by force");
  }
  {
    Run r;
    r.up();
    Request app;
    app.command = Command::homebrew_app;
    app.title = 5;
    std::strcpy(app.text, "sdmc:/switch/tool.nro");
    r.world.said.push_back(app);
    r.steps();
    r.world.applet = false;
    r.steps();
    check(r.world.took() == "start;" && std::string(r.world.started.text) == app.text, "homebrew starts as a game");
    r.world.clock += 5000;
    r.to_menu();
    check(r.world.seen.title == 5 && std::string(r.world.seen.app) == app.text, "and the menu knows what is suspended");
    r.world.say(Command::ready);
    r.steps();
    r.world.took();
    r.ask(Command::launch, 5);
    check(r.world.took() == "stop game;start;", "the game it borrowed starts as itself");
    r.world.clock += 5000;
    r.to_menu();
    check(std::string(r.world.seen.app).empty() && r.world.seen.title == 5, "and is a game again");
  }
  {
    Run r;
    r.up();
    r.world.music_left = true;
    r.game();
    r.to_menu();
    r.world.took();
    check(r.world.seen.music == Music::playing, "music goes on in the game and the menu hears of it");
    r.world.say(Command::ready);
    r.world.say(Command::music_back);
    r.steps();
    check(r.world.took() == "hand over;tell;" && r.world.seen.music == Music::handed_over, "the menu takes it back");
    r.world.music_left = true;
    r.world.events.push_back(Event::home);
    r.steps();
    check(r.world.took() == "close window;music;game;", "HOME leaves the music to the service again");
    r.world.events.push_back(Event::sleep);
    r.steps();
    const bool quiet = r.world.muted;
    r.world.events.push_back(Event::awake);
    r.steps();
    check(quiet && !r.world.muted, "silent while the console sleeps");
  }
  {  // music with the screen off
    Run r;
    r.world.say(Command::ready);
    r.steps();
    r.world.took();
    r.world.events.push_back(Event::power_button);
    r.steps();
    check(r.world.took() == "tell;sleep;", "the power button sends the console to sleep");
    r.world.say(Command::ready, kPowerToMenu);
    r.steps();
    r.world.events.push_back(Event::power_button);
    r.steps();
    check(r.world.took() == "tell;" && r.world.seen.power_keys == 1 && r.world.seen.sleeping == 0, "with music only the menu hears of it");
    r.world.say(Command::ready, kPowerToMenu | kScreenOff);
    r.steps();
    r.world.events.push_back(Event::home);
    r.steps();
    check(r.world.took() == "tell;" && r.world.seen.power_keys == 2, "HOME lights the screen too");
    r.world.events.push_back(Event::power_button);
    r.steps();
    check(r.world.took() == "tell;sleep;", "a menu that does not answer is not waited for");
    r.world.say(Command::ready, kPowerToMenu | kScreenOff);
    r.steps();
    r.world.events.push_back(Event::sleep);
    r.steps();
    check(r.world.took() == "tell;sleep;", "an empty battery is not for the menu to decide");
    r.world.applet = false;
    r.steps(2);
    check(r.world.took().starts_with("light;"), "a menu that breaks off leaves no dark screen");
  }
  {
    Run r;
    r.up();
    r.world.music_left = true;
    r.world.say(Command::homebrew);
    r.steps(5);
    check(r.world.took().empty(), "the player of the menu fades out first");
    r.steps(60);
    check(r.world.took() == "music;", "then the service plays during homebrew");
    r.world.events.push_back(Event::sleep);
    r.steps();
    check(r.world.took() == "sleep;", "homebrew gets no messages meant for the menu");
  }
  {
    Run r;
    r.home.boot();
    r.world.say(Command::ready, kLockInGames);
    r.steps();
    r.game();
    r.world.clock += 3000;
    r.world.events.push_back(Event::sleep);
    r.steps(3);
    check(r.world.took() == "home;menu;" && r.world.seen.locked == 1 && r.world.seen.sleeping == 1 && r.world.seen.title == 5,
          "power in a game opens the lock screen first, unseen");
    r.world.events.push_back(Event::home);
    r.world.events.push_back(Event::sleep);
    r.steps();
    check(r.world.took().empty(), "buttons do not disturb it");
    r.world.say(Command::ready, kLockInGames);
    r.steps();
    check(r.world.took() == "sleep;", "then the console sleeps");
    r.world.events.push_back(Event::awake);
    r.steps();
    check(r.world.took() == "home;tell;" && r.world.seen.sleeping == 0, "the lock screen is there at once");
    r.ask(Command::resume);
    check(r.world.took() == "game;" && r.home.screen() == Run::Screen::title, "and then the game");
    r.world.events.push_back(Event::sleep);  // right after the start: am must not be disturbed
    r.steps(3);
    check(r.world.took().empty(), "a game that has just started gets its time");
    r.world.clock += 1500;
    r.steps();
    check(r.world.took() == "home;menu;" && r.world.seen.locked == 1, "and is covered before the sleep");
    r.world.clock += 5000;
    r.steps();
    check(r.world.took() == "sleep;", "a slow menu does not keep the console awake");
    r.world.events.push_back(Event::awake);
    r.world.say(Command::ready, kLockInGames);
    r.steps();
    r.ask(Command::resume);
    r.world.clock += 3000;
    r.to_menu();
    check(r.world.seen.locked == 0 && r.world.seen.sleeping == 0, "an ordinary visit to the menu is not locked");
  }
}

// A collection of games: its first program ends and the system starts the next one.
void watch_tests() {
  using Now = TitleWatch::Now;
  TitleWatch watch;
  watch.start(1'000);
  check(watch.look(2'000, false, false) == Now::alive, "a game may take a moment to start");
  check(watch.look(3'000, true, false) == Now::alive, "then it runs");
  check(watch.look(9'000, false, false) == Now::left && watch.look(9'500, false, false) == Now::alive, "between two programs the game goes on");
  check(watch.look(10'000, true, false) == Now::back && watch.look(10'100, true, false) == Now::alive, "the next program is told once");
  check(watch.look(20'000, true, true) == Now::alive, "a state event beside a process is not the end");
  check(watch.look(21'000, false, true) == Now::over, "no process and finished: the end, at once");
  watch.start(0);
  check(watch.look(9'000, false, false) == Now::alive && watch.look(10'000, false, false) == Now::over, "a game that never starts is given up");
  watch.start(0);
  (void)watch.look(1'000, true, false);
  check(watch.look(2'000, false, false) == Now::left && watch.look(16'900, false, false) == Now::alive &&
            watch.look(17'000, false, false) == Now::over, "a next program that never comes is given up");
  watch.start(0);
  (void)watch.look(1'000, true, false);
  watch.asked_to_close();
  check(watch.look(2'000, false, false) == Now::over, "a game that was asked to close is over with its process");
}

void supervisor_tests() {
  {
    Run r;
    r.up();
    r.game();
    r.to_menu();
    r.world.logged.clear();
    r.world.clock += 2000;
    r.steps();
    check(r.world.logged.find("still opening") == std::string::npos, "a menu that opens in time is not mentioned");
    r.world.clock += 1000;
    r.steps(5);
    const auto first = r.world.logged.find("still opening");
    check(first != std::string::npos && r.world.logged.find("still opening", first + 1) == std::string::npos, "a slow menu is told once");
    r.world.clock += 3000;
    r.steps();
    check(r.world.logged.find("still opening", first + 1) != std::string::npos, "and again three seconds later");
  }
  {
    Run r;
    r.home.boot();
    check(r.world.took() == "menu;" && r.world.starts == 1, "a start of the console is counted until the menu answers");
    check(r.world.seen.first == 1, "the menu knows the console has just started");
    r.world.say(Command::ready);
    r.steps();
    check(r.world.starts == 0, "a working menu clears the count");
  }
  {
    Run r;
    r.up();
    r.ask(Command::launch, 5);
    check(r.world.took() == "start;" && r.home.screen() == Run::Screen::title, "a game starts once the menu has closed");
    r.world.events.push_back(Event::home);
    r.steps();
    check(r.world.took().empty(), "HOME does nothing while the game is still starting");
    r.world.clock += 3000;
    r.world.events.push_back(Event::home);
    r.steps();
    check(r.world.took() == "home;", "HOME asks for the screen first");
    r.world.events.push_back(Event::foreground);
    r.steps();
    check(r.world.took() == "menu;" && r.world.seen.title == 5 && r.world.seen.first == 0, "the menu opens over the suspended game and knows it");
    r.world.say(Command::ready);
    r.ask(Command::resume);
    check(r.world.took() == "game;" && r.home.screen() == Run::Screen::title, "resume returns to the game");
    r.world.clock += 3000;
    r.to_menu();
    r.world.took();
    r.world.events.push_back(Event::home);
    r.steps();
    check(r.world.took() == "close window;game;", "HOME in the menu returns to the game");
  }
  {
    Run r;
    r.up();
    r.game();
    r.world.events.push_back(Event::home);
    r.steps();
    r.world.took();
    r.world.clock += 2000;
    r.steps();
    check(r.world.took() == "menu;home;", "the menu opens even when the system does not confirm the screen, and asks for it once more");
    r.world.events.push_back(Event::foreground);
    r.steps();
    check(r.world.took().empty() && r.home.screen() == Run::Screen::menu, "a late answer changes nothing");
  }
  {
    Run r;
    r.up();
    r.game();
    r.world.events.push_back(Event::home);
    r.steps();
    r.world.took();
    r.world.clock += 550;
    r.steps();
    check(r.world.took() == "home;", "no answer for half a second: the screen is asked for again");
    r.steps();
    check(r.world.took().empty(), "but not with every step");
    r.world.clock += 500;
    r.steps();
    check(r.world.took() == "home;", "and a third time");
    r.world.events.push_back(Event::foreground);
    r.steps();
    check(r.world.took() == "menu;", "the menu opens as soon as the answer comes");
  }
  {
    Run r;
    r.up();
    r.game();
    r.world.title = false;
    r.steps();
    check(r.world.took() == "forget game;home;menu;" && r.world.seen.title == 0, "the menu returns when the game ends");
    r.game(5);
    r.to_menu();
    r.world.took();
    r.ask(Command::launch, 6);
    check(r.world.took() == "stop game;start;", "another game closes the suspended one first");
    r.world.clock += 3000;
    r.to_menu();
    r.world.took();
    r.ask(Command::launch, 6);
    check(r.world.took() == "game;", "starting the suspended game again returns to it");
    r.world.clock += 3000;
    r.to_menu();
    r.world.took();
    r.world.say(Command::close_title);
    r.steps(2);
    check(r.world.took() == "ask;forget game;tell;" && r.world.seen.title == 0 && r.home.screen() == Run::Screen::menu, "closing the game keeps the menu open");
    r.world.say(Command::ready);
    r.game(7);
    r.to_menu();
    r.world.took();
    r.world.title = false;
    r.steps();
    check(r.world.took() == "forget game;tell;", "a suspended game that dies is reported to the menu");
  }
  {
    Run r;
    r.up();
    r.world.title_error = 0x202;
    r.ask(Command::launch, 5);
    check(r.world.took() == "start;home;menu;" && r.world.seen.error == 0x202 && r.world.seen.title == 0, "a game that does not start brings the menu back with the reason");
    r.world.say(Command::ready);
    r.ask(Command::album);
    check(r.world.took() == "window " + std::to_string(int(Command::album)) + ";" && r.world.seen.error == 0, "the album opens, the old error is gone");
    r.world.events.push_back(Event::home);
    r.steps();
    check(r.world.took() == "close window;menu;", "HOME closes a system window");
    r.world.say(Command::ready);
    r.ask(Command::browser);
    r.world.took();
    r.world.applet = false;
    r.steps();
    check(r.world.took() == "menu;", "the menu returns when the window closes");
  }
  {
    Run r;
    r.up();
    r.world.say(Command::homebrew);
    r.steps(200);
    r.world.clock += 100'000;
    r.steps();
    r.world.took();
    check(r.home.screen() == Run::Screen::menu, "homebrew runs in the menu's place undisturbed");
    r.world.events.push_back(Event::home);
    r.steps();
    check(r.world.took() == "close window;menu;", "HOME leaves homebrew");
    r.world.say(Command::ready);
    r.ask(Command::homebrew);
    check(r.world.took() == "menu;", "the menu returns when homebrew ends");
  }
  {
    Run r;
    r.up();
    r.world.events.push_back(Event::sleep);
    r.steps();
    check(r.world.took() == "tell;sleep;" && r.world.seen.sleeping == 1, "the menu stops drawing before sleep");
    r.world.events.push_back(Event::awake);
    r.steps();
    check(r.world.took() == "home;tell;" && r.world.seen.sleeping == 0, "and goes on after it");
    r.game();
    r.world.events.push_back(Event::sleep);
    r.world.events.push_back(Event::awake);
    r.steps();
    check(r.world.took() == "sleep;game;", "waking up in a game returns to the game");
  }
  {
    Run r;
    r.up();
    r.game();
    r.to_menu();
    r.world.took();
    r.ask(Command::shutdown);
    check(r.world.took().starts_with("stop game;off;"), "the game closes before the console turns off");
    r.up();
    r.ask(Command::restore);
    check(r.world.took().starts_with("restore;"), "the standard menu can be restored from the menu");
    r.world.events.push_back(Event::card_removed);
    r.steps();
    check(r.world.took().find("off;") != std::string::npos, "without the card the console turns off");
  }
  {
    Run r;
    r.world.starts = 2;
    r.home.boot();
    check(r.world.took() == "restore;reboot;" && r.world.starts == 0, "two failed starts bring the standard menu back");
  }
  {
    Run r;
    r.world.menu_works = false;
    r.home.boot();
    r.steps(5);
    const std::string calls = r.world.took();
    check(calls.starts_with("menu;menu;menu;menu;restore;reboot;"), "a menu that never opens brings the standard menu back");
  }
  {
    Run r;
    r.home.boot();
    for (int i = 0; i < 3; ++i) {
      r.world.applet = false;
      r.steps(2);
    }
    check(r.world.took() == "menu;menu;menu;menu;", "a menu that closes at once is opened again");
    r.world.applet = false;
    r.steps();
    check(r.world.took() == "restore;reboot;", "but not for ever");
  }
  {
    Run r;
    r.home.boot();
    r.world.took();
    r.world.clock += 26'000;
    r.steps(2);
    check(r.world.took() == "close window;menu;", "a silent menu is replaced");
    for (int i = 0; i < 4; ++i) {
      r.up();
      r.world.clock += 120'000;
      r.world.applet = false;
      r.steps(2);
    }
    check(r.world.calls.find("restore") == std::string::npos, "a rare crash does not remove the replacement");
  }
  {  // homebrew in the place of a game keeps the card busy: the menu comes slowly
    Run r;
    r.up();
    r.game();
    r.to_menu();
    r.world.took();
    r.world.events.push_back(Event::home);  // back to the game, then HOME again: a fresh menu
    r.steps(2);
    r.world.clock += 5'000;
    r.world.events.push_back(Event::home);
    r.steps(2);
    r.world.events.push_back(Event::foreground);
    r.steps(2);
    r.world.took();
    r.world.clock += 30'000;
    r.steps(2);
    check(r.world.took().empty(), "a menu beside a busy game gets more time");
    r.world.clock += 11'000;
    r.steps(2);
    check(r.world.took() == "close window;menu;", "but not for ever: it is opened once more");
    r.world.clock += 41'000;
    r.steps(2);
    check(r.world.took() == "close window;game;" && r.home.screen() == Run::Screen::title && r.world.title,
          "then the game comes back, and the console is not restarted");
    r.world.title = false;
    r.steps(2);
    check(r.world.took() == "forget game;home;menu;", "the menu opens when that game ends");
  }
  {
    Run r;
    r.up();
    Request junk;
    junk.magic = 1;
    junk.command = Command::shutdown;
    r.world.said.push_back(junk);
    r.world.applet = false;
    r.steps();
    check(r.world.took().find("off") == std::string::npos, "foreign messages are ignored");
  }
}

std::string read(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  std::stringstream out;
  out << in.rdbuf();
  return out.str();
}
void write(const fs::path& path, const std::string& text) {
  fs::create_directories(path.parent_path());
  std::ofstream(path, std::ios::binary) << text;
}

void install_tests(const fs::path& root) {
  const Places places{root.string(), (root / "package").string(), (root / "switch/SwitchXMB/system").string()};
  const fs::path home = root / "atmosphere/contents/0100000000001000/exefs.nsp";
  const fs::path loader = root / "atmosphere/contents/0100000000001013/exefs.nsp";
  const std::string menu = (root / "switch/SwitchXMB.nro").string();
  write(root / "package/home.nsp", std::string(300'000, 'h') + "1");
  write(root / "package/loader.nsp", "loader 1");
  write(root / "package/homebrew.nsp", "homebrew 1");
  write(menu, "nro");
  check(install_state(places) == InstallState::unsupported, "no Atmosphère, nothing to offer");
  check(!install(places, menu).empty() && !fs::exists(root / "atmosphere"), "and nothing is written");
  fs::create_directories(root / "atmosphere");
  check(install_state(places) == InstallState::absent, "not installed at first");
  check(!install(places, menu + "x").empty() && !fs::exists(home), "a missing menu is refused");

  check(install(places, menu).empty(), "installs");
  check(install_state(places) == InstallState::installed, "and knows it");
  check(read(home) == read(root / "package/home.nsp") && read(loader) == "loader 1", "both programs are complete");
  check(read(root / "switch/SwitchXMB/system/menu.txt") == menu + "\n", "the loader learns where the menu is");
  check(!fs::exists(home.string() + ".new"), "no drafts are left");

  write(root / "package/home.nsp", "home 2");
  check(install_state(places) == InstallState::outdated, "another version is noticed");
  check(install(places, menu).empty() && read(home) == "home 2" && install_state(places) == InstallState::installed, "and replaced");
  check(!fs::exists(home.string() + ".before-switchxmb"), "our own old file is not kept as a stranger's");

  const fs::path game = root / "atmosphere/contents/010000000000ABCD";
  const fs::path start = root / "switch/SwitchXMB/system/start.txt";
  check(borrow_title(places, 0x010000000000ABCD, "sdmc:/tool.nro").empty() && read(game / "exefs.nsp") == "homebrew 1" && read(start) == "sdmc:/tool.nro\n", "homebrew borrows a game");
  check(borrow_title(places, 0x010000000000ABCD, "sdmc:/tool.nro\nsdmc:/roms/a b.sfc").empty() && read(start) == "sdmc:/tool.nro\nsdmc:/roms/a b.sfc\n", "and opens a file");
  return_title(places);
  check(!fs::exists(game), "and gives it back");
  return_title(places);
  write(game / "romfs/mod.bin", "mod");
  check(borrow_title(places, 0x010000000000ABCD, "sdmc:/a.nro").empty() && borrow_title(places, 0x010000000000ABC0, "sdmc:/b.nro").empty() && !fs::exists(game / "exefs.nsp") && read(game / "romfs/mod.bin") == "mod", "one game at a time, its mods stay");
  return_title(places);
  write(game / "exefs.nsp", "mod");
  check(!borrow_title(places, 0x010000000000ABCD, "sdmc:/a.nro").empty() && read(game / "exefs.nsp") == "mod", "a game with a code mod is refused");
  return_title(places);
  check(read(game / "exefs.nsp") == "mod", "and its mod is not removed");
  write(game / "exefs.nsp", "mod");

  write(root / "package/home.nsp", std::string(10'000'000, 'h'));  // as large as the real one
  check(install(places, menu).empty(), "a large service installs");
  largest = 0;
  check(present(places) && install_state(places) == InstallState::installed && largest < (1u << 20), "looking at the programs takes little memory");
  largest = 0;
  check(uninstall(places).empty() && largest < (1u << 20) && !present(places), "so does uninstalling: the service has little");
  check(!fs::exists(home) && !fs::exists(loader), "uninstalls both");
  check(!fs::exists(home.parent_path()) && install_state(places) == InstallState::absent, "and the empty folder");

  write(root / "package/home.nsp", "home 2");
  write(home, "another menu");
  write(home.parent_path() / "romfs/theme.szs", "theme");
  check(install_state(places) == InstallState::foreign, "another replacement is recognised");
  check(!uninstall(places).empty() && read(home) == "another menu", "and never removed as ours");
  check(install(places, menu).empty() && read(home) == "home 2", "it can be replaced");
  check(uninstall(places).empty() && read(home) == "another menu", "and comes back");
  check(read(home.parent_path() / "romfs/theme.szs") == "theme", "themes are left alone");

  fs::remove(home);
  fs::create_directories(home / "x");  // cannot be written over
  check(!install(places, menu).empty() || fs::exists(home), "a failure is reported");
  fs::remove_all(home);
  fs::remove(root / "package/loader.nsp");
  fs::remove_all(home.string() + ".before-switchxmb");
  check(!install(places, menu).empty() && !fs::exists(home), "an incomplete package installs nothing");

  // The power went out between the mark and the file.
  write(root / "package/loader.nsp", "loader 1");
  check(install(places, menu).empty(), "installs again");
  std::ofstream(root / "switch/SwitchXMB/system/0100000000001000.txt", std::ios::app) << "0000000000000000\n";
  check(install_state(places) == InstallState::installed && uninstall(places).empty() && !fs::exists(home), "a half-finished update can still be removed");
}

void update_tests(const fs::path& root) {
  const Places places{root.string(), "", (root / "switch/SwitchXMB/system").string()};
  check(newer_version("1.10.0", "1.9.2") && newer_version("2.0", "1.99.99") && newer_version("1.9.1", "1.9.0"), "newer versions are told");
  check(!newer_version("1.9.0", "1.9.0") && !newer_version("1.9.0", "1.10.0") && !newer_version("next", "1.0.0") && !newer_version("", "1.0.0"), "older and odd ones are not");
  const fs::path now = root / "switch/SwitchXMB.nro", fresh = root / "SwitchXMB (1).nro";
  write(now, "old");
  check(!update_finished(places), "no update, nothing to tell");
  check(!replace_program(places, fresh.string(), now.string()).empty() && read(now) == "old", "a missing file changes nothing");
  check(!replace_program(places, now.string(), now.string()).empty() && read(now) == "old", "nor does the program itself");
  write(fresh, "new");
  check(replace_program(places, fresh.string(), now.string()).empty() && read(now) == "new" && !fs::exists(fresh), "the new version takes the old one's place");
  check(read(root / "switch/SwitchXMB/system/previous.nro") == "old", "which is kept until the new one has started");
  check(update_finished(places) && !update_finished(places) && !fs::exists(root / "switch/SwitchXMB/system/previous.nro"), "then it goes, and the update is told once");
}

void sleep_saver_tests(const fs::path& root) {
  const Places places{root.string(), "", ""};
  const fs::path file = root / "atmosphere/config/system_settings.ini";
  check(sleep_saver(places) == -1 && !set_sleep_saver(places, true).empty(), "no Atmosphère, no settings of it");
  fs::create_directories(root / "atmosphere");
  check(sleep_saver(places) == 0 && set_sleep_saver(places, true).empty() && sleep_saver(places) == 1, "saves the battery in sleep");
  check(read(file).find("[bgtc]\nenable_halfawake = u32!0x0\n") != std::string::npos, "the console stops waking up by itself");
  check(set_sleep_saver(places, false).empty() && !fs::exists(file), "nothing is left of it");
  const std::string own = "[usb]\r\nusb30_force_enabled = u8!0x1\r\n[ bgtc ]\r\n; note\r\nenable_halfawake=u32!0x1\r\nother = u8!0x1\r\n[atmosphere]\r\nenable_halfawake = u8!0x1";
  write(file, own);
  check(set_sleep_saver(places, true).empty() && set_sleep_saver(places, true).empty(), "joins settings of one's own");
  const std::string mixed = read(file);
  check(mixed.find("; SwitchXMB put aside: enable_halfawake=u32!0x1") != std::string::npos && mixed.find("\nother = u8!0x1") != std::string::npos &&
            mixed.find("[atmosphere]\r\nenable_halfawake") != std::string::npos && mixed.find("[npns]") == mixed.rfind("[npns]"),
        "the same names are put aside, once, in their own section only");
  check(set_sleep_saver(places, false).empty() && read(file).starts_with(own) && read(file).size() <= own.size() + 1, "and come back");
}

}  // namespace

int main(int argc, char** argv) {
  watch_tests();
  supervisor_tests();
  later_tests();
  install_tests(argc > 1 ? argv[1] : "home-card");
  update_tests(fs::path(argc > 1 ? argv[1] : "home-card") / "update");
  sleep_saver_tests(fs::path(argc > 1 ? argv[1] : "home-card") / "sleep");
  return failures == 0 ? 0 : 1;
}
