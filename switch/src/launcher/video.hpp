#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace xmb {

// Silent looping video for game backgrounds. Decoding runs on its own thread;
// the frame loop only picks up the newest finished picture.
class VideoPlayer {
 public:
  struct Frame {
    int width = 0;
    int height = 0;
    std::array<std::vector<std::uint8_t>, 3> planes;
  };

  VideoPlayer();
  ~VideoPlayer();

  // `prepare` runs first on the decoder thread.
  void play(const std::string& path, std::function<void()> prepare);
  void stop();
  [[nodiscard]] const std::string& path() const;
  // True when `out` received a new picture (its buffers are swapped, not
  // copied).
  bool take(Frame& out);
  // The file cannot be shown.
  [[nodiscard]] bool failed() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace xmb
