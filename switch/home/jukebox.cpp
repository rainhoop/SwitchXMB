#include "jukebox.hpp"

#include <algorithm>
#include <cstdio>
#include <utility>

namespace xmb::home {
namespace {
constexpr std::size_t kSongs = 5000;
}

// Written under another name first: half a list is never read.
bool save_playlist(const std::string& path, const Playlist& list) {
  const std::string draft = path + ".new";
  std::FILE* file = std::fopen(draft.c_str(), "wb");
  if (file == nullptr) return false;
  // A window of a very long list around the current song is enough.
  const std::size_t count = list.songs.size();
  const std::size_t at = static_cast<std::size_t>(std::max(0, list.at));
  const std::size_t first = count > kSongs ? std::min(at, count - kSongs) : 0;
  const std::size_t last = std::min(count, first + kSongs);
  std::fprintf(file, "music 1\n%d %d %d %d %d\n", static_cast<int>(at - first),
               static_cast<int>(list.position * 1000.0), static_cast<int>(list.volume * 1000.0f),
               list.repeat, list.paused ? 1 : 0);
  for (std::size_t i = first; i < last; ++i) std::fprintf(file, "%s\n", list.songs[i].c_str());
  bool good = std::ferror(file) == 0;
  good = std::fclose(file) == 0 && good;
  if (good) {
    std::remove(path.c_str());
    good = std::rename(draft.c_str(), path.c_str()) == 0;
  }
  if (!good) std::remove(draft.c_str());
  return good;
}

bool load_playlist(const std::string& path, Playlist& list) {
  list = {};
  std::FILE* file = std::fopen(path.c_str(), "rb");
  if (file == nullptr) return false;
  int version = 0, position = 0, volume = 0, paused = 0;
  const bool good = std::fscanf(file, "music %d\n%d %d %d %d %d\n", &version, &list.at, &position,
                                &volume, &list.repeat, &paused) == 6 && version == 1;
  char line[1024];
  while (good && list.songs.size() < kSongs && std::fgets(line, sizeof(line), file) != nullptr) {
    std::string song = line;
    while (!song.empty() && (song.back() == '\n' || song.back() == '\r')) song.pop_back();
    if (!song.empty()) list.songs.push_back(std::move(song));
  }
  std::fclose(file);
  if (!good || list.songs.empty() || list.at < 0 || list.at >= static_cast<int>(list.songs.size())) {
    list = {};
    return false;
  }
  list.position = std::max(0, position) / 1000.0;
  list.volume = std::clamp(static_cast<float>(volume) / 1000.0f, 0.0f, 1.0f);
  list.repeat = std::clamp(list.repeat, 0, 2);
  list.paused = paused != 0;
  return true;
}

void Jukebox::play(double from) {
  audio_.play(list_.songs[static_cast<std::size_t>(list_.at)], prepare_);
  if (from > 0.0) audio_.seek(from);
  audio_.pause(held_ || list_.paused);
}

void Jukebox::start(Playlist list, std::function<void()> prepare) {
  list_ = std::move(list);
  prepare_ = std::move(prepare);
  failures_ = 0;
  if (list_.songs.empty()) return;
  audio_.set_volume(list_.volume);
  play(list_.position);
}

Playlist Jukebox::stop() {
  if (playing()) list_.position = audio_.position();
  audio_.stop();
  return std::exchange(list_, {});
}

void Jukebox::pause(bool on) {
  held_ = on;
  if (playing()) audio_.pause(held_ || list_.paused);
}

void Jukebox::update() {
  if (!playing()) return;
  const bool failed = audio_.failed();
  if (!failed && !audio_.ended()) return;
  const int count = static_cast<int>(list_.songs.size());
  failures_ = failed ? failures_ + 1 : 0;
  if (failures_ >= count || (failed && list_.repeat == 2)) {
    (void)stop();
    return;
  }
  if (list_.repeat != 2 && ++list_.at >= count) {
    list_.at = 0;
    if (list_.repeat == 0) {
      (void)stop();
      return;
    }
  }
  play(0.0);
}

}  // namespace xmb::home
