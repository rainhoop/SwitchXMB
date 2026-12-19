// Tags, covers, the remembered index, playlists and the song player.
// Runs inside a sandbox made with XMB_WITH_MEDIA=1.
#include "jukebox.hpp"
#include "launcher/audio.hpp"
#include "launcher/library.hpp"
#include "launcher/music.hpp"
#include "paths.hpp"

#include <sys/stat.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <thread>

namespace {

int failed = 0;
void check(bool ok, const char* what) {
  std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
  failed += ok ? 0 : 1;
}

const xmb::Song* song_of(const xmb::MusicIndex& index, const std::string& title) {
  const auto found = std::find_if(index.songs.begin(), index.songs.end(),
                                  [&](const xmb::Song& song) { return song.title == title; });
  return found != index.songs.end() ? &*found : nullptr;
}
const xmb::Album* album_of(const xmb::MusicIndex& index, const std::string& name) {
  const auto found = std::find_if(index.albums.begin(), index.albums.end(),
                                  [&](const xmb::Album& album) { return album.name == name; });
  return found != index.albums.end() ? &*found : nullptr;
}

// Takes `seconds` of sound as fast as the decoder gives it. Returns the peak.
int listen(xmb::AudioPlayer& player, double seconds) {
  std::vector<std::int16_t> out(960);
  int peak = 0;
  const double until = player.position() + seconds;
  for (int i = 0; i < 5000 && player.position() < until && !player.ended() && !player.failed(); ++i) {
    std::fill(out.begin(), out.end(), std::int16_t{0});
    const double before = player.position();
    player.mix(out.data(), 480);
    for (const std::int16_t v : out) peak = std::max(peak, std::abs(static_cast<int>(v)));
    if (player.position() == before) std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  return peak;
}

void test_index() {
  const std::vector<std::string> folders{"sdmc:/music"};
  const std::atomic<bool> stop{false};
  const xmb::MusicIndex index = xmb::scan_music(folders, stop, [](xmb::MusicIndex) {});
  check(index.songs.size() == 9, "every song is found");
  const xmb::Song* snow = song_of(index, "Первый снег");
  check(snow != nullptr && snow->artist == "Тихий берег" && snow->album == "Северный ветер" &&
            snow->year == "2021" && snow->genre == "Инди" && snow->track == 1 && snow->seconds == 20,
        "MP3 tags are read");
  const xmb::Song* night = song_of(index, "Night Run");
  check(night != nullptr && night->artist == "Vector Sun" && night->track == 1, "FLAC tags are read");
  const xmb::Song* rooms = song_of(index, "Quiet Rooms");
  check(rooms != nullptr && rooms->genre == "Ambient", "M4A tags are read");
  struct stat info{};
  check(snow != nullptr && stat(snow->cover.c_str(), &info) == 0 && info.st_size > 1000,
        "the cover is taken out of the file");
  const xmb::Album* north = album_of(index, "Северный ветер");
  check(north != nullptr && north->songs.size() == 3 && north->artist == "Тихий берег" &&
            index.songs[static_cast<std::size_t>(north->songs[1])].title == "Долгая дорога",
        "an album keeps the order of its tracks");
  check(north != nullptr && snow != nullptr && xmb::album_key(*snow) == north->key, "a song knows its album");
  check(album_of(index, "Записи") != nullptr, "without tags the folder is the album");
  check(index.artists.back().name.empty(), "unknown artists are last");
  check(index.genres.size() == 3, "genres");

  // The second start reads the remembered tags and gives the same result.
  std::vector<int> parts;
  const xmb::MusicIndex again = xmb::scan_music(
      folders, stop, [&](const xmb::MusicIndex& part) { parts.push_back(static_cast<int>(part.songs.size())); });
  check(parts.empty() && again.songs.size() == index.songs.size() && again.albums.size() == index.albums.size() &&
            song_of(again, "Первый снег") != nullptr && song_of(again, "Первый снег")->cover == snow->cover,
        "the index is remembered");
  std::remove("sdmc:/music/First Song.wav");
  check(xmb::scan_music(folders, stop, [](xmb::MusicIndex) {}).songs.size() == 8, "a deleted song leaves the index");
}

void test_text() {
  check(xmb::repair_text("Ìóçûêà") == "Музыка", "Windows-1251 tags are repaired");
  check(xmb::repair_text("Beyoncé") == "Beyoncé" && xmb::repair_text("Музыка") == "Музыка" &&
            xmb::repair_text("Sigur Rós") == "Sigur Rós",
        "good tags stay as they are");
  check(xmb::name_contains("Северный ветер", "ВЕТЕР") && !xmb::name_contains("Neon", "night"), "search is case-blind");
  const xmb::Song song = xmb::read_song("none/07 - Группа - Песня.mp3");
  check(song.title == "Песня" && song.artist == "Группа" && song.track == 7, "a file name stands in for tags");
}

void test_playlists() {
  std::vector<xmb::Playlist> lists = xmb::load_playlists({"sdmc:/music"});
  check(lists.size() == 1 && !lists[0].own && lists[0].songs.size() == 3 &&
            lists[0].songs[0] == "sdmc:/music/Северный ветер/02.mp3",
        "an .m3u file with Windows paths is read");
  xmb::Playlist own{xmb::playlist_file("Мои"), "Мои", {"sdmc:/music/rooms.m4a"}, true};
  check(xmb::save_playlist(own) && xmb::save_playlist(own), "a playlist is saved and replaced");
  lists = xmb::load_playlists({"sdmc:/music"});
  check(lists.size() == 2 && lists[0].own && lists[0].name == "Мои" && lists[0].songs == own.songs,
        "own playlists come first");
}

void test_player(const char* file, const char* what) {
  xmb::AudioPlayer player;
  bool prepared = false;
  player.play(file, [&] { prepared = true; });
  const int peak = listen(player, 1.0);
  bool ok = prepared && peak > 1500 && std::abs(player.duration() - 20.0) < 0.2 && !player.failed();
  player.seek(18.0);
  listen(player, 0.5);
  ok = ok && std::abs(player.position() - 18.5) < 0.05;
  player.pause(true);
  std::vector<std::int16_t> out(9600);
  player.mix(out.data(), 4800);  // fades out first
  const double at = player.position();
  player.mix(out.data(), 4800);
  ok = ok && player.position() == at && !player.ended();
  player.pause(false);
  listen(player, 5.0);
  ok = ok && player.ended() && std::abs(player.position() - 20.0) < 0.15;
  if (!ok) {
    std::printf("INFO  peak %d, at %.2f of %.2f, failed %d\n", peak, player.position(), player.duration(),
                player.failed() ? 1 : 0);
  }
  check(ok, what);
}

// The tone rises by 100 Hz every second and tells where the song really is.
void test_place(const char* file) {
  xmb::AudioPlayer player;
  player.play(file, {});
  player.seek(40.0);
  std::vector<std::int16_t> out(2048);
  int crossings = 0;
  std::int16_t last = 0;
  double from = -1.0;
  for (int i = 0; i < 5000 && player.position() < 41.0 && !player.failed(); ++i) {
    std::fill(out.begin(), out.end(), std::int16_t{0});
    const double before = player.position();
    player.mix(out.data(), 1024);
    if (player.position() == before) {
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
      continue;
    }
    if (from < 0.0) from = before;
    for (std::size_t k = 0; k < out.size(); k += 2) {
      if ((out[k] >= 0) != (last >= 0)) ++crossings;
      last = out[k];
    }
  }
  const double tone = crossings / 2.0 / (player.position() - from);
  const double place = (tone - 200.0) / 100.0;  // of the middle of what was heard
  std::printf("INFO  asked for 40.5 s, heard %.2f s\n", place);
  check(std::abs(place - 40.5) < 0.3, "an MP3 of variable bit rate goes on where it was");
}

}  // namespace

// The player of the HOME menu service.
void test_jukebox() {
  using namespace xmb::home;
  Playlist list;
  list.songs = {"sdmc:/music/rooms.m4a", "sdmc:/music/Записи/Битый файл.mp3", "sdmc:/music/Neon Drive/a.flac"};
  list.position = 18.5;
  list.volume = 0.58f;
  list.repeat = 1;
  const std::string file = "sdmc:/handed.txt";
  Playlist back;
  check(save_playlist(file, list) && load_playlist(file, back) && back.songs == list.songs && back.repeat == 1 &&
            std::abs(back.position - 18.5) < 0.01 && std::abs(back.volume - 0.58f) < 0.01f, "a queue survives the way to the service");
  std::ofstream(file) << "music 1\n7 0 0 0 0\nx\n";
  check(!load_playlist(file, back) && back.songs.empty(), "nonsense is refused");
  Jukebox box;
  box.start(list, {});
  std::vector<std::int16_t> sound(2048 * 2);
  int peak = 0;
  for (int i = 0; i < 160; ++i) {  // 6.8 s of sound: past the end of the first song
    std::fill(sound.begin(), sound.end(), std::int16_t{0});
    box.update();
    box.mix(sound.data(), 2048);
    if (i > 100) peak = std::max(peak, static_cast<int>(*std::max_element(sound.begin(), sound.end())));
    std::this_thread::sleep_for(std::chrono::milliseconds(8));
  }
  const Playlist now = box.stop();
  std::printf("INFO  song %d at %.1f s, peak %d\n", now.at, now.position, peak);
  check(peak > 500, "the service plays");
  check(now.at == 2 && now.position > 0.5 && now.position < 6.0, "goes on to the next song, past a broken one");
  check(!box.playing(), "and stops when asked");
}

int main() {
  test_text();
  test_player("sdmc:/music/Северный ветер/01.mp3", "MP3 plays, seeks, pauses and ends");
  test_place("sdmc:/rising.mp3");
  test_player("sdmc:/music/Neon Drive/a.flac", "FLAC plays, seeks, pauses and ends");
  test_player("sdmc:/music/rooms.m4a", "M4A plays, seeks, pauses and ends");
  test_player("sdmc:/music/Записи/Вторая песня.ogg", "OGG plays, seeks, pauses and ends");
  test_player("sdmc:/music/First Song.wav", "WAV plays, seeks, pauses and ends");
  {
    xmb::AudioPlayer player;
    player.play("sdmc:/music/Записи/Битый файл.mp3", {});
    for (int i = 0; i < 200 && !player.failed(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    check(player.failed(), "a broken file is reported");
    player.play("sdmc:/music/rooms.m4a", {});
    check(listen(player, 0.5) > 1500, "the next song plays after it");
    player.stop();
    check(player.path().empty() && player.position() == 0.0, "the player stops");
  }
  test_index();
  test_playlists();
  test_jukebox();
  return failed == 0 ? 0 : 1;
}
