// Plays a short film in real time and checks that it loops: video_tests FILE
#include "launcher/video.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <algorithm>
#include <cmath>
#include <thread>
#include <vector>

int main(int argc, char** argv) {
  if (argc < 2) return 2;
  int failed = 0;
  const auto check = [&](bool ok, const char* what) {
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
    failed += ok ? 0 : 1;
  };
  xmb::VideoPlayer player;
  xmb::VideoPlayer::Frame frame;
  std::atomic<bool> prepared{false};
  player.play(argv[1], [&] { prepared = true; });
  int frames = 0;
  double loudest = 0.0;
  std::vector<std::int16_t> sound(768 * 2);
  player.set_volume(1.0f);
  for (int i = 0; i < 160; ++i) {
    if (player.take(frame)) ++frames;
    std::fill(sound.begin(), sound.end(), std::int16_t{0});
    player.mix(sound.data(), 768);  // 16 ms
    for (const std::int16_t v : sound) loudest = std::max(loudest, std::abs(v / 32768.0));
    std::this_thread::sleep_for(std::chrono::milliseconds(16));
  }
  std::printf("INFO  %d frames, sound %.3f\n", frames, loudest);
  check(player.has_sound() && loudest > 0.03, "the film has sound");
  check(prepared, "the decoder thread is prepared first");
  check(!player.failed() && frame.width == 854 && frame.height == 480, "film is decoded");
  check(frame.planes[1].size() == 427u * 240u, "colour planes have half the size");
  // One second of film at 30 pictures a second, watched for 2.5 seconds.
  check(frames > 45 && frames < 90, "film runs at its own speed and starts over");
  player.stop();
  check(player.path().empty(), "film stops");

  // Watched by the user: once, with pause and jumps.
  const auto watch = [&](double seconds) {
    for (int i = 0; i < static_cast<int>(seconds / 0.01); ++i) {
      player.take(frame);
      player.mix(sound.data(), 480);
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
  };
  player.play(argv[1], {}, false);
  watch(0.35);
  player.pause(true);
  watch(0.1);
  const double at = player.position();
  watch(0.3);
  check(at > 0.05 && at < 0.5 && player.position() == at && std::abs(player.duration() - 1.0) < 0.1, "film pauses");
  player.seek(0.7);
  watch(0.2);
  check(player.paused() && std::abs(player.position() - 0.7) < 0.05, "a paused film shows the place it was sent to");
  player.pause(false);
  watch(0.8);
  check(player.ended() && player.position() > 0.9, "film ends when it is not looped");
  player.seek(0.0);
  watch(0.2);
  check(!player.ended() && player.position() < 0.5, "film starts again after its end");
  player.stop();
  ImagePixels still;
  check(xmb::video_still(argv[1], still) && still.width == 854 && still.rgba.size() == 854u * 480u * 4u,
        "the first picture is taken for a tile");
  check(!xmb::video_still("no-such-file.mp4", still), "no tile without a film");

  player.play("no-such-file.mp4", {});
  for (int i = 0; i < 100 && !player.failed(); ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  check(player.failed(), "a missing file is reported");
  return failed == 0 ? 0 : 1;
}
