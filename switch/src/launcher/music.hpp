#pragma once

#include <atomic>
#include <functional>
#include <string>
#include <vector>

namespace xmb {

struct Song {
  std::string path;
  std::string title;
  std::string artist;        // "" = not known
  std::string album;
  std::string album_artist;  // "" = the same as the artist
  std::string genre;
  std::string year;
  std::string cover;         // picture file, "" = none
  int track = 0;
  int disc = 0;
  int seconds = 0;
};

struct Album {
  std::string key;
  std::string name;
  std::string artist;  // "" = several
  std::string year;
  std::string cover;
  std::vector<int> songs;  // by disc and track
};

struct MusicGroup {  // an artist or a genre
  std::string name;
  std::vector<int> albums;
  std::vector<int> songs;
};

struct MusicIndex {
  std::vector<Song> songs;  // by title
  std::vector<Album> albums;
  std::vector<MusicGroup> artists;
  std::vector<MusicGroup> genres;
};

struct Playlist {
  std::string file;
  std::string name;
  std::vector<std::string> songs;  // full paths
  bool own = false;                // made here: may be changed
};

// Reads the tags and covers of every song under `folders`. What was read is
// remembered on the card, so later starts only look at new files.
// `partial` gets the songs known so far now and then.
MusicIndex scan_music(const std::vector<std::string>& folders, const std::atomic<bool>& stop,
                      const std::function<void(MusicIndex)>& partial);
Song read_song(const std::string& path);
std::string album_key(const Song& song);  // Album::key
MusicIndex index_songs(std::vector<Song> songs);
// Old files keep Russian tags as if they were Western European.
std::string repair_text(const std::string& text);

// Own playlists first, then .m3u files found next to the music.
std::vector<Playlist> load_playlists(const std::vector<std::string>& folders);
bool save_playlist(const Playlist& list);
std::string playlist_file(const std::string& name);

}  // namespace xmb
