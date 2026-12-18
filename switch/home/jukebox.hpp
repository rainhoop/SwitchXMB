#pragma once

#include "launcher/audio.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

// The music the menu was playing goes on while a game is in front. The menu
// is gone by then, so the service plays it and hands it back later.
namespace xmb::home {

// What is handed over, as a small text file.
struct Playlist {
  std::vector<std::string> songs;  // in the order they are played
  int at = 0;
  double position = 0.0;  // seconds into the current song
  float volume = 1.0f;
  int repeat = 0;         // 0 off, 1 the whole list, 2 one song
  bool paused = false;
};

bool save_playlist(const std::string& path, const Playlist& list);
bool load_playlist(const std::string& path, Playlist& list);

class Jukebox {
 public:
  void start(Playlist list, std::function<void()> prepare);
  // Stops and tells where; empty when nothing was playing.
  Playlist stop();
  void pause(bool on);
  [[nodiscard]] bool playing() const { return !list_.songs.empty(); }
  // Goes on to the next song when one is over. Call it now and then.
  void update();
  void mix(std::int16_t* out, std::size_t frames) { audio_.mix(out, frames); }

 private:
  void play(double from);

  AudioPlayer audio_;
  Playlist list_;
  std::function<void()> prepare_;
  bool held_ = false;
  int failures_ = 0;
};

}  // namespace xmb::home
