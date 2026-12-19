#pragma once

#include <cstdint>

// What the service itself shows while the menu is being opened: the last
// picture of the game melts into the colours of the theme, and a quiet wave
// moves there until the menu is on the screen. Everything here may fail, then
// the screen simply stays as it was; the menu never waits for it.
namespace xmb::home {

class Curtain {
 public:
  // 0xRRGGBB. The first call with `on` prepares the window, on its own thread.
  void set(bool on, std::uint32_t top, std::uint32_t bottom);
  void raise(bool from_game);  // the screen is ours
  void drop();                 // the menu has drawn itself, or a game is back

 private:
  static void run(void* self);
  void work();
  bool open();
  bool show(const std::uint32_t* linear);
  void paint(float picture, float waves, float seconds);

  bool started_ = false;
};

}  // namespace xmb::home
