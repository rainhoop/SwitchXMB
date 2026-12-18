#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace xmb {

// Plays one song of any format FFmpeg reads. Decoded on its own thread; the
// audio callback takes the sound with mix().
class AudioPlayer {
 public:
  AudioPlayer();
  ~AudioPlayer();

  static constexpr int kSampleRate = 48000;

  // `prepare` runs first on the decoder thread.
  void play(const std::string& path, std::function<void()> prepare);
  void stop();
  [[nodiscard]] const std::string& path() const;

  void pause(bool on);
  [[nodiscard]] bool paused() const;
  void seek(double seconds);
  // Of the sound that was handed to mix(), in seconds.
  [[nodiscard]] double position() const;
  [[nodiscard]] double duration() const;  // 0 = not known (yet)
  [[nodiscard]] float level() const;      // loudness now, 0..1
  [[nodiscard]] bool ended() const;       // played to the end
  [[nodiscard]] bool failed() const;

  void set_volume(float volume);  // 0..1
  // Adds stereo sound to `out`; safe to call from the audio thread.
  void mix(std::int16_t* out, std::size_t frames);

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace xmb
