#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace xmb {

// Looping video of a game. Pictures and sound are decoded on their own threads;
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
  void play(const std::string& path, std::function<void()> prepare);
  void stop();
  [[nodiscard]] const std::string& path() const;
  // True when `out` received a new picture (its buffers are swapped, not
  // copied).
  bool take(Frame& out);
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

}  // namespace xmb
