// Plays a short film in real time and checks that it loops: video_tests FILE
#include "launcher/video.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <algorithm>
#include <cmath>
#include <thread>
#include <vector>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/buffer.h>
int __wrap_ff_nvtegra_start_frame(AVCodecContext*, AVFrame*, void*);
int __real_avcodec_send_packet(AVCodecContext*, const AVPacket*);
static std::atomic<int> g_slow_ms{0};  // a decoder that takes this long for every picture
int __wrap_avcodec_send_packet(AVCodecContext* codec, const AVPacket* packet) {
  if (g_slow_ms > 0) std::this_thread::sleep_for(std::chrono::milliseconds(g_slow_ms));
  return __real_avcodec_send_packet(codec, packet);
}

// The video chip of the console as FFmpeg drives it, without the chip: the
// notes at 24 and 32 of the data, freed but left there when there is no memory.
static int g_notes_freed = 0;
static int g_chip_says = 0;
int __real_ff_nvtegra_start_frame(AVCodecContext*, AVFrame* picture, void*) {
  static char notes[32];
  auto** const data = reinterpret_cast<void**>(picture->private_ref->data);
  data[3] = notes;
  data[4] = reinterpret_cast<void*>(+[](void*) { ++g_notes_freed; });
  if (g_chip_says == AVERROR(ENOMEM)) ++g_notes_freed;
  return g_chip_says;
}
}

// How often the notes of one picture are freed, as decode_data_free() does it.
static int notes_freed(int chip_says) {
  g_notes_freed = 0;
  g_chip_says = chip_says;
  AVFrame* picture = av_frame_alloc();
  picture->private_ref = av_buffer_allocz(40);
  const bool passed = __wrap_ff_nvtegra_start_frame(nullptr, picture, nullptr) == chip_says;
  auto** const data = reinterpret_cast<void**>(picture->private_ref->data);
  if (data[4] != nullptr) reinterpret_cast<void (*)(void*)>(data[4])(data[3]);
  av_frame_free(&picture);
  return passed ? g_notes_freed : -1;
}

int main(int argc, char** argv) {
  if (argc < 2) return 2;
  int failed = 0;
  const auto check = [&](bool ok, const char* what) {
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
    failed += ok ? 0 : 1;
  };
  check(notes_freed(0) == 1, "a picture of the video chip frees its notes");
  check(notes_freed(AVERROR(ENOMEM)) == 1, "and only once when there was no memory for it");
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

  // Behind the menu, 30 pictures a second and a decoder that manages 22.
  g_slow_ms = 45;
  player.play_behind(argv[1], {}, "video_trial.txt");
  int moved = 0;
  for (int i = 0; i < 300; ++i) {
    moved += player.show([](const xmb::VideoPlayer::Frame&) { return true; });
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  g_slow_ms = 0;
  const xmb::VideoPlayer::Speed speed = player.speed();
  std::printf("INFO  %d pictures in 3 seconds, %d made, %.1f ms each\n", moved, speed.pictures, speed.ms);
  check(moved > 30, "a film that is too slow runs slower and does not jump");
  check(speed.pictures > 30 && speed.ms > 35.0, "and says what a picture takes");
  player.stop();

  player.play("no-such-file.mp4", {});
  for (int i = 0; i < 100 && !player.failed(); ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  check(player.failed(), "a missing file is reported");
  return failed == 0 ? 0 : 1;
}
