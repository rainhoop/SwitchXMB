// Plays a short film in real time and checks that it loops: video_tests FILE
#include "launcher/video.hpp"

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
  bool prepared = false;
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
  player.play("no-such-file.mp4", {});
  for (int i = 0; i < 100 && !player.failed(); ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  check(player.failed(), "a missing file is reported");
  return failed == 0 ? 0 : 1;
}
