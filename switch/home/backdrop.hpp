#pragma once

// A black picture of the service itself. Without one the last frame of a game
// stays on the screen, and looks frozen, until the menu has been opened. It is
// drawn once and then only offered again: an earlier version painted all the
// time and took the processor from the menu it was waiting for.
namespace xmb::home {

class Backdrop {
 public:
  void show();  // returns at once; the first call prepares the window

 private:
  bool started_ = false;
};

}  // namespace xmb::home
