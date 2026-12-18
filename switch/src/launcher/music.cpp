#include "launcher/music.hpp"

#include "launcher/library.hpp"
#include "launcher/media_source.hpp"
#include "log.hpp"
#include "paths.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <map>
#include <sys/stat.h>
#include <unordered_map>
#include <utility>

namespace xmb {
namespace {

constexpr const char* kCoverDir = XMB_DATA_DIR "/cache/covers";
constexpr const char* kIndexFile = XMB_DATA_DIR "/cache/music.txt";
constexpr const char* kIndexTemp = XMB_DATA_DIR "/cache/music.tmp";
constexpr const char* kIndexHead = "SwitchXMB music 1";

std::string lower(std::string text) {
  for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return text;
}
std::string extension(const std::string& name) {
  const std::size_t dot = name.rfind('.');
  if (dot == std::string::npos || name.find('/', dot) != std::string::npos) return {};
  return lower(name.substr(dot));
}
bool is_song(const std::string& name) {
  static constexpr std::array kKinds{".mp3", ".flac", ".ogg", ".oga", ".opus", ".m4a",
                                     ".aac", ".wav",  ".wma", ".ape", ".aif",  ".aiff"};
  const std::string ext = extension(name);
  return std::any_of(kKinds.begin(), kKinds.end(), [&](const char* kind) { return ext == kind; });
}
bool is_playlist(const std::string& name) {
  const std::string ext = extension(name);
  return ext == ".m3u" || ext == ".m3u8";
}
std::string folder_of(const std::string& path) { return path.substr(0, path.rfind('/')); }
std::string stem_of(const std::string& path) {
  const std::string name = path.substr(path.rfind('/') + 1);
  return name.substr(0, name.rfind('.'));
}

void walk(const std::string& folder, int depth, bool (*wanted)(const std::string&),
          std::vector<std::string>& out) {
  DIR* dir = opendir(folder.c_str());
  if (dir == nullptr) return;
  std::vector<std::string> folders;
  while (const dirent* entry = readdir(dir)) {
    const std::string name = entry->d_name;
    if (name.empty() || name.front() == '.') continue;
    const std::string path = folder + "/" + name;
    bool inside = entry->d_type == DT_DIR;
    if (entry->d_type == DT_UNKNOWN) {
      struct stat info{};
      inside = stat(path.c_str(), &info) == 0 && S_ISDIR(info.st_mode);
    }
    if (inside) {
      folders.push_back(path);
    } else if (wanted(name)) {
      out.push_back(path);
    }
  }
  closedir(dir);
  if (depth <= 0) return;
  for (const std::string& inner : folders) walk(inner, depth - 1, wanted, out);
}

std::string tag(const MediaSource& source, const char* name) {
  const AVDictionaryEntry* entry = av_dict_get(source.format->metadata, name, nullptr, 0);
  for (unsigned i = 0; entry == nullptr && i < source.format->nb_streams; ++i) {  // Ogg
    const AVStream& stream = *source.format->streams[i];
    if ((stream.disposition & AV_DISPOSITION_ATTACHED_PIC) != 0) continue;  // "Cover (front)"
    entry = av_dict_get(stream.metadata, name, nullptr, 0);
  }
  if (entry == nullptr) return {};
  std::string out = repair_text(entry->value);
  for (char& c : out) {
    if (static_cast<unsigned char>(c) < 0x20) c = ' ';
  }
  while (!out.empty() && out.back() == ' ') out.pop_back();
  out.erase(0, out.find_first_not_of(' '));
  return out;
}

// The picture inside the file, else the one next to it.
std::string cover_of(const MediaSource& source, const std::string& path) {
  for (unsigned i = 0; i < source.format->nb_streams; ++i) {
    const AVStream& stream = *source.format->streams[i];
    if ((stream.disposition & AV_DISPOSITION_ATTACHED_PIC) == 0) continue;
    const AVPacket& picture = stream.attached_pic;
    if (picture.data == nullptr || picture.size < 64 || picture.size > (12 << 20)) continue;
    const char* kind = stream.codecpar->codec_id == AV_CODEC_ID_PNG     ? ".png"
                       : stream.codecpar->codec_id == AV_CODEC_ID_MJPEG ? ".jpg"
                                                                        : nullptr;
    if (kind == nullptr) continue;
    std::uint64_t hash = 1469598103934665603ULL;  // songs of one album share the file
    for (int n = 0; n < picture.size; ++n) hash = (hash ^ picture.data[n]) * 1099511628211ULL;
    char name[32];
    std::snprintf(name, sizeof(name), "/%016llx", static_cast<unsigned long long>(hash));
    const std::string file = std::string(kCoverDir) + name + kind;
    struct stat info{};
    if (stat(file.c_str(), &info) == 0 && info.st_size == picture.size) return file;
    std::FILE* out = std::fopen(file.c_str(), "wb");
    if (out == nullptr) break;
    const bool ok = std::fwrite(picture.data, 1, static_cast<std::size_t>(picture.size), out) ==
                    static_cast<std::size_t>(picture.size);
    if (std::fclose(out) == 0 && ok) return file;
    std::remove(file.c_str());
    break;
  }
  DIR* dir = opendir(folder_of(path).c_str());
  if (dir == nullptr) return {};
  static constexpr std::array kNames{"cover", "folder", "front", "album"};
  std::size_t best = kNames.size();
  std::string found;
  while (const dirent* entry = readdir(dir)) {
    const std::string file = entry->d_name;
    const std::string ext = extension(file);
    if (ext != ".jpg" && ext != ".jpeg" && ext != ".png") continue;
    const std::string stem = lower(stem_of(file));
    for (std::size_t i = 0; i < best; ++i) {
      if (stem != kNames[i]) continue;
      best = i;
      found = folder_of(path) + "/" + file;
    }
  }
  closedir(dir);
  return found;
}

// Fields of one line are separated by tabs; tag() leaves none inside.
std::vector<std::string> split(const std::string& line) {
  std::vector<std::string> out;
  std::size_t at = 0;
  while (true) {
    const std::size_t end = line.find('\t', at);
    out.push_back(line.substr(at, end == std::string::npos ? end : end - at));
    if (end == std::string::npos) return out;
    at = end + 1;
  }
}

bool read_line(std::FILE* file, std::string& out) {
  out.clear();
  std::array<char, 1024> part{};
  while (std::fgets(part.data(), static_cast<int>(part.size()), file) != nullptr) {
    out += part.data();
    if (!out.empty() && out.back() == '\n') break;
  }
  if (out.empty()) return false;
  while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
  return true;
}

struct Known {
  long long size = 0;
  long long time = 0;
  Song song;
};

std::unordered_map<std::string, Known> load_known() {
  std::unordered_map<std::string, Known> out;
  std::FILE* file = std::fopen(kIndexFile, "rb");
  if (file == nullptr) return out;
  std::string line;
  if (read_line(file, line) && line == kIndexHead) {
    while (read_line(file, line)) {
      const std::vector<std::string> f = split(line);
      if (f.size() != 13) continue;
      Known known;
      known.size = std::atoll(f[0].c_str());
      known.time = std::atoll(f[1].c_str());
      known.song = {f[2], f[3], f[4], f[5], f[6], f[7], f[8], f[9],
                    std::atoi(f[10].c_str()), std::atoi(f[11].c_str()), std::atoi(f[12].c_str())};
      out[f[2]] = std::move(known);
    }
  }
  std::fclose(file);
  return out;
}

void save_known(const std::vector<Known>& all) {
  std::FILE* file = std::fopen(kIndexTemp, "wb");
  if (file == nullptr) return;
  bool ok = std::fprintf(file, "%s\n", kIndexHead) > 0;
  for (const Known& known : all) {
    const Song& one = known.song;
    ok = std::fprintf(file, "%lld\t%lld\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%d\t%d\t%d\n", known.size,
                      known.time, one.path.c_str(), one.title.c_str(), one.artist.c_str(),
                      one.album.c_str(), one.album_artist.c_str(), one.genre.c_str(), one.year.c_str(),
                      one.cover.c_str(), one.track, one.disc, one.seconds) > 0 && ok;
  }
  ok = std::fclose(file) == 0 && ok;
  if (!ok) {
    std::remove(kIndexTemp);
    return;
  }
  std::remove(kIndexFile);  // FAT rename does not replace a file
  std::rename(kIndexTemp, kIndexFile);
}

}  // namespace

std::string repair_text(const std::string& text) {
  std::string bytes;
  std::size_t letters = 0;
  std::size_t strange = 0;
  for (std::size_t i = 0; i < text.size(); ++i) {
    const auto c = static_cast<unsigned char>(text[i]);
    if (c < 0x80) {
      letters += std::isalpha(c) != 0 ? 1 : 0;
      bytes += static_cast<char>(c);
      continue;
    }
    if ((c != 0xC2 && c != 0xC3) || i + 1 >= text.size()) return text;  // not Latin-1 at all
    const auto code = static_cast<unsigned char>((c & 3) << 6 | (static_cast<unsigned char>(text[++i]) & 0x3F));
    ++letters;
    if (code >= 0xC0) ++strange;
    bytes += static_cast<char>(code);
  }
  // Words of accented letters only: Windows-1251 in disguise.
  if (strange < 3 || strange * 10 < letters * 6) return text;
  std::string out;
  for (const char raw : bytes) {
    const auto c = static_cast<unsigned char>(raw);
    if (c < 0x80) {
      out += raw;
      continue;
    }
    unsigned code = c >= 0xC0 ? 0x410u + (c - 0xC0u) : c;
    if (c == 0xA8) code = 0x401;
    if (c == 0xB8) code = 0x451;
    if (c == 0x96) code = 0x2013;
    if (c == 0x97) code = 0x2014;
    if (code < 0x800) {
      out += static_cast<char>(0xC0 | code >> 6);
    } else {
      out += static_cast<char>(0xE0 | code >> 12);
      out += static_cast<char>(0x80 | (code >> 6 & 0x3F));
    }
    out += static_cast<char>(0x80 | (code & 0x3F));
  }
  return out;
}

Song read_song(const std::string& path) {
  Song out;
  out.path = path;
  MediaSource source;
  if (source.open_file(path.c_str(), 256 * 1024) == nullptr) {
    out.title = tag(source, "title");
    out.artist = tag(source, "artist");
    out.album = tag(source, "album");
    out.album_artist = tag(source, "album_artist");
    out.genre = tag(source, "genre");
    out.year = tag(source, "date").substr(0, 4);
    if (out.year.size() != 4 || out.year.find_first_not_of("0123456789") != std::string::npos) out.year.clear();
    out.track = std::clamp(std::atoi(tag(source, "track").c_str()), 0, 9999);
    out.disc = std::clamp(std::atoi(tag(source, "disc").c_str()), 0, 99);
    out.seconds = static_cast<int>(source.duration() + 0.5);
    out.cover = cover_of(source, path);
  }
  if (out.album_artist == out.artist) out.album_artist.clear();
  if (out.title.empty()) {  // "03 - Artist - Title.mp3"
    out.title = stem_of(path);
    const std::size_t digits = out.title.find_first_not_of("0123456789");
    if (digits != 0 && digits != std::string::npos && digits <= 3) {
      const std::size_t text = out.title.find_first_not_of(" .-_", digits);
      if (text != std::string::npos && text > digits) {
        if (out.track == 0) out.track = std::atoi(out.title.substr(0, digits).c_str());
        out.title.erase(0, text);
      }
    }
    const std::size_t dash = out.title.find(" - ");
    if (out.artist.empty() && dash != std::string::npos && dash > 0) {
      out.artist = out.title.substr(0, dash);
      out.title.erase(0, dash + 3);
    }
  }
  return out;
}

std::string album_key(const Song& song) {
  // Without an album artist the folder keeps collections together.
  return song.album + "\n" + (song.album_artist.empty() ? folder_of(song.path) : song.album_artist);
}

MusicIndex index_songs(std::vector<Song> songs) {
  MusicIndex out;
  std::stable_sort(songs.begin(), songs.end(), [](const Song& a, const Song& b) {
    return compare_names(a.title, b.title) < 0;
  });
  out.songs = std::move(songs);
  std::map<std::string, std::size_t> albums;
  std::map<std::string, std::size_t> artists;
  std::map<std::string, std::size_t> genres;
  const auto group = [](std::vector<MusicGroup>& list, std::map<std::string, std::size_t>& known,
                        const std::string& name) -> MusicGroup& {
    const auto [found, fresh] = known.try_emplace(name, list.size());
    if (fresh) list.push_back({name, {}, {}});
    return list[found->second];
  };
  std::vector<std::size_t> album_of(out.songs.size(), static_cast<std::size_t>(-1));
  for (std::size_t i = 0; i < out.songs.size(); ++i) {
    const Song& song = out.songs[i];
    const int n = static_cast<int>(i);
    if (!song.album.empty()) {
      const std::string key = album_key(song);
      const auto [found, fresh] = albums.try_emplace(key, out.albums.size());
      if (fresh) out.albums.push_back({key, song.album, {}, {}, {}, {}});
      out.albums[found->second].songs.push_back(n);
    }
    group(out.artists, artists, song.artist).songs.push_back(n);
    if (!song.genre.empty()) group(out.genres, genres, song.genre).songs.push_back(n);
  }
  const auto song = [&](int n) -> const Song& { return out.songs[static_cast<std::size_t>(n)]; };
  for (Album& album : out.albums) {
    std::stable_sort(album.songs.begin(), album.songs.end(), [&](int a, int b) {
      if (song(a).disc != song(b).disc) return song(a).disc < song(b).disc;
      if (song(a).track != song(b).track) return song(a).track < song(b).track;
      return compare_names(song(a).path, song(b).path) < 0;
    });
    const Song& first = song(album.songs.front());
    album.artist = first.album_artist.empty() ? first.artist : first.album_artist;
    for (const int n : album.songs) {
      if (song(n).album_artist.empty() && song(n).artist != album.artist) album.artist.clear();
      if (album.cover.empty()) album.cover = song(n).cover;
      if (album.year.empty()) album.year = song(n).year;
    }
  }
  std::stable_sort(out.albums.begin(), out.albums.end(), [](const Album& a, const Album& b) {
    return compare_names(a.name, b.name) < 0;
  });
  for (std::size_t i = 0; i < out.albums.size(); ++i) {
    for (const int n : out.albums[i].songs) album_of[static_cast<std::size_t>(n)] = i;
  }
  for (std::vector<MusicGroup>* list : {&out.artists, &out.genres}) {
    for (MusicGroup& one : *list) {
      for (const int n : one.songs) {
        const std::size_t album = album_of[static_cast<std::size_t>(n)];
        if (album != static_cast<std::size_t>(-1)) one.albums.push_back(static_cast<int>(album));
      }
      std::sort(one.albums.begin(), one.albums.end());
      one.albums.erase(std::unique(one.albums.begin(), one.albums.end()), one.albums.end());
    }
    std::stable_sort(list->begin(), list->end(), [](const MusicGroup& a, const MusicGroup& b) {
      if (a.name.empty() != b.name.empty()) return b.name.empty();  // the unknown one is last
      return compare_names(a.name, b.name) < 0;
    });
  }
  return out;
}

MusicIndex scan_music(const std::vector<std::string>& folders, const std::atomic<bool>& stop,
                      const std::function<void(MusicIndex)>& partial) {
  mkdir(XMB_DATA_DIR "/cache", 0777);
  mkdir(kCoverDir, 0777);
  std::vector<std::string> files;
  for (const std::string& folder : folders) walk(folder, 6, is_song, files);
  std::sort(files.begin(), files.end());
  const std::unordered_map<std::string, Known> known = load_known();
  std::vector<Known> all;
  std::vector<std::pair<std::string, Known>> fresh;
  for (const std::string& path : files) {
    if (stop) return {};
    struct stat info{};
    if (stat(path.c_str(), &info) != 0 || path.find_first_of("\t\n") != std::string::npos) continue;
    Known one{static_cast<long long>(info.st_size), static_cast<long long>(info.st_mtime), {}};
    const auto found = known.find(path);
    if (found != known.end() && found->second.size == one.size && found->second.time == one.time) {
      all.push_back(found->second);
    } else {
      fresh.emplace_back(path, one);
    }
  }
  const auto songs = [&] {
    std::vector<Song> out;
    out.reserve(all.size());
    for (const Known& one : all) out.push_back(one.song);
    return out;
  };
  int since = 0;
  for (auto& [path, one] : fresh) {
    if (stop) break;
    if (since == 0 && !all.empty()) partial(index_songs(songs()));
    one.song = read_song(path);
    const std::string folder = folder_of(path);
    if (one.song.album.empty() && std::find(folders.begin(), folders.end(), folder) == folders.end()) {
      one.song.album = folder.substr(folder.rfind('/') + 1);  // no tags: the folder is the album
    }
    all.push_back(std::move(one));
    since = (since + 1) % 100;
  }
  if (!fresh.empty() || known.size() != all.size()) save_known(all);
  log_line("[music] %zu songs, %zu read now", all.size(), fresh.size());
  return index_songs(songs());
}

std::string playlist_file(const std::string& name) {
  return std::string(kPlaylistDir) + "/" + name + ".m3u8";
}

std::vector<Playlist> load_playlists(const std::vector<std::string>& folders) {
  std::vector<Playlist> out;
  std::vector<std::string> files;
  walk(kPlaylistDir, 0, is_playlist, files);
  const std::size_t own = files.size();
  for (const std::string& folder : folders) walk(folder, 6, is_playlist, files);
  for (std::size_t i = 0; i < files.size(); ++i) {
    std::FILE* file = std::fopen(files[i].c_str(), "rb");
    if (file == nullptr) continue;
    Playlist list;
    list.file = files[i];
    list.name = stem_of(files[i]);
    list.own = i < own;
    std::string line;
    while (read_line(file, line)) {
      if (line.starts_with("\xEF\xBB\xBF")) line.erase(0, 3);
      if (line.empty() || line.front() == '#') continue;
      std::replace(line.begin(), line.end(), '\\', '/');
      if (line.starts_with("./")) line.erase(0, 2);
      if (line.find(":/") == std::string::npos) {
        line = line.front() == '/' ? "sdmc:" + line : folder_of(files[i]) + "/" + line;
      }
      list.songs.push_back(line);
    }
    std::fclose(file);
    out.push_back(std::move(list));
  }
  std::stable_sort(out.begin(), out.end(), [](const Playlist& a, const Playlist& b) {
    if (a.own != b.own) return a.own;
    return compare_names(a.name, b.name) < 0;
  });
  return out;
}

bool save_playlist(const Playlist& list) {
  mkdir(kPlaylistDir, 0777);
  const std::string temporary = list.file + ".tmp";
  std::FILE* file = std::fopen(temporary.c_str(), "wb");
  if (file == nullptr) return false;
  bool ok = std::fputs("#EXTM3U\n", file) >= 0;
  for (const std::string& song : list.songs) ok = std::fprintf(file, "%s\n", song.c_str()) > 0 && ok;
  ok = std::fclose(file) == 0 && ok;
  if (!ok) {
    std::remove(temporary.c_str());
    return false;
  }
  std::remove(list.file.c_str());
  return std::rename(temporary.c_str(), list.file.c_str()) == 0;
}

}  // namespace xmb
