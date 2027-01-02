// The SwitchXMB launcher: one object that owns the whole picture (background,
// XMB, panels, dialogs, boot screen) and the whole interaction. The app shell
// only feeds it buttons, touches and time, so the console build and the host
// tests run exactly the same interface.
module;

#include "launcher/platform.hpp"

#include <memory>
#include <string>

export module xmb.launcher;

import xmb.render;

export namespace xmb {

enum class Button {
  up, down, left, right, l, r, zl, zr, a, b, x, y, plus, minus,
};

enum class Touch { down, move, up };

class Launcher {
 public:
  explicit Launcher(Platform& platform);
  ~Launcher();

  Launcher(const Launcher&) = delete;
  Launcher& operator=(const Launcher&) = delete;

  // Needs an initialized renderer and a current GL context. Starts the loader
  // thread; games appear as soon as the console has listed them.
  bool initialize(xmb::render::renderer& renderer, int width, int height);
  // Saves state, stops the threads and releases every GL object.
  void shutdown();

  void resize(int width, int height);

  // `repeat` is 0 for a fresh press and counts held repeats after it.
  void press(Button button, int repeat = 0);
  // Whether R is down right now. Before press(), for R together with A.
  void hold_r(bool down);
  // Coordinates are 0..1 of the screen.
  void touch(Touch phase, float x, float y);

  // Clock over everything until a button is pressed; for waking up.
  void lock();
  [[nodiscard]] bool dark() const;  // music with the screen off: nothing to draw

  void update(double dt);
  void render();

  [[nodiscard]] bool exit_requested() const;
  // Called once per second with the average frame time and the share of late
  // frames; in automatic mode the background resolution follows them.
  // `gpu_ms`: the work of the graphics chip for a frame, below 0 = not measured.
  void report_frame_time(double average_ms, double late, double gpu_ms);

  // Diagnostics for the log and the tests.
  std::string slowest_step(bool drawing);  // of update() or render(), since the last call; "" = nothing took long
  [[nodiscard]] bool settled() const;        // loading and animations finished
  [[nodiscard]] std::string describe() const;  // "game/0100...: Title"
  [[nodiscard]] int background_percent() const;
  [[nodiscard]] std::size_t picture_bytes() const;
  // Lets go of the pictures that are not on the screen.
  void low_memory();
  std::string film_speed(bool& slow);  // of the film behind the menu since the last call, for the log
  void rest_film();  // the one behind the menu: its memory is needed
  // Once a second, in bytes: makes room while a film plays behind the menu.
  void watch_memory(std::size_t free, std::size_t largest);

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace xmb
