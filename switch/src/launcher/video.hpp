#pragma once

#include "image_texture.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace xmb {

// A film: the looping video of a game, or one the user watches. Pictures and sound are decoded on their own threads;
// the frame loop only picks up the newest finished picture and the audio
// callback takes sound with mix(). Sound comes from "<name>.m4a" next to the
// film when there is one, otherwise from the film itself.
class VideoPlayer {
 public:
  struct Frame {
    int width = 0;
    int height = 0;
    std::array<std::vector<std::uint8_t>, 3> planes;
  };

  VideoPlayer();
  ~VideoPlayer();

  static constexpr int kSampleRate = 48000;

  // `prepare` runs first on every decoder thread.
  void play(const std::string& path, std::function<void()> prepare, bool loop = true);
  // A film behind the menu: silent, again and again, at most 30 pictures a
  // second, decoded by the video chip. `trial` is a file that exists while the
  // chip is being tried: found at the next start, it says that the program did
  // not survive that, and the processor decodes from then on.
  void play_behind(const std::string& path, std::function<void()> prepare, const std::string& trial, double from = 0.0);
  // Memory is short: the films behind the menu end by themselves. From any thread.
  static void give_way();
  // Pictures since the last call, and the milliseconds of work in each.
  struct Speed {
    int pictures = 0;
    double ms = 0.0;
    double decode = 0.0;  // of them until the picture is ready
    double fetch = 0.0;   // and on its way from the video chip
  };
  Speed speed();
  [[nodiscard]] bool gave_way() const;
  void stop();
  // The same without waiting for the threads: call it every frame until it says true.
  bool leave();
  [[nodiscard]] bool leaving() const;
  [[nodiscard]] const std::string& path() const;
  void pause(bool on);
  [[nodiscard]] bool paused() const;
  void seek(double seconds);  // a film that has ended starts again
  [[nodiscard]] double position() const;
  [[nodiscard]] double duration() const;
  [[nodiscard]] bool ended() const;  // only without `loop`
  // True when `out` received a new picture (its buffers are swapped, not
  // copied).
  bool take(Frame& out);
  // The same without a copy, for a film behind the menu: `upload` gets the new
  // picture, which stays with the player.
  bool show(const std::function<bool(const Frame&)>& upload);
  // Adds stereo sound to `out`; safe to call from the audio thread.
  void mix(std::int16_t* out, std::size_t frames);
  // 0..1; changes glide instead of clicking. Starts at 0.
  void set_volume(float volume);
  // The film has sound that can be played.
  [[nodiscard]] bool has_sound() const;
  // The file cannot be shown.
  [[nodiscard]] bool failed() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// Why a film cannot play behind the menu, "" = it can.
std::string film_problem(const std::string& path);

// The first picture of a film, for its tile. Safe on any thread.
bool video_still(const std::string& path, ImagePixels& out);

}  // namespace xmb
