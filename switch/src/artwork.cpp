#include "artwork.hpp"

#include "launcher/game_match.hpp"

#include "launcher/roms.hpp"
#include "log.hpp"
#include "paths.hpp"

#include <curl/curl.h>
#include <jansson.h>
#include <sys/stat.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <new>
#include <optional>
#include <iterator>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

namespace xmb {
namespace {

constexpr std::size_t kMaxText = 6U << 20;
constexpr std::size_t kMaxImage = 24U << 20;
constexpr std::size_t kMaxVideo = 90U << 20;
constexpr std::size_t kMaxTheme = 96U << 20;
constexpr int kTrailerSeconds = 75;

struct Json {
  json_t* root = nullptr;
  explicit Json(const std::string& text) : root(json_loadb(text.data(), text.size(), 0, nullptr)) {}
  Json(const Json&) = delete;
  Json& operator=(const Json&) = delete;
  ~Json() { json_decref(root); }
};

std::string text_of(const json_t* object, const char* key) {
  const char* value = json_string_value(json_object_get(object, key));
  return value != nullptr ? value : "";
}

std::string encode(std::string_view text) {
  static constexpr char kHex[] = "0123456789ABCDEF";
  std::string out;
  for (const char c : text) {
    const auto u = static_cast<unsigned char>(c);
    if ((u >= '0' && u <= '9') || (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z') || u == '-' ||
        u == '_' || u == '.' || u == '~') {
      out += c;
    } else {
      out += {'%', kHex[u >> 4], kHex[u & 15]};
    }
  }
  return out;
}

// Store searches trip over trademark signs.
std::string clean_name(std::string name) {
  for (const char* mark : {"™", "®", "©"}) {
    for (std::size_t at = 0; (at = name.find(mark)) != std::string::npos;) {
      name.erase(at, std::strlen(mark));
    }
  }
  return name;
}

std::string extension_of(const std::string& url) {
  const std::string path = url.substr(0, url.find('?'));
  const std::size_t dot = path.rfind('.');
  std::string ext = dot == std::string::npos ? "" : path.substr(dot);
  std::transform(ext.begin(), ext.end(), ext.begin(),
                 [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; });
  if (ext == ".jpeg") ext = ".jpg";
  return ext == ".png" || ext == ".jpg" ? ext : std::string{};
}

bool looks_like_image(const std::string& bytes) {
  return bytes.starts_with("\x89PNG") || bytes.starts_with("\xFF\xD8\xFF");
}

bool exists(const std::string& path) {
  struct stat info{};
  return stat(path.c_str(), &info) == 0 && info.st_size > 0;
}

bool write_whole(const std::string& path, const std::string& bytes) {
  const std::string temp = path + ".part";
  std::FILE* file = std::fopen(temp.c_str(), "wb");
  if (file == nullptr) return false;
  const bool ok = std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
  if (std::fclose(file) != 0 || !ok) {
    std::remove(temp.c_str());
    return false;
  }
  std::remove(path.c_str());
  return std::rename(temp.c_str(), path.c_str()) == 0;
}

std::string thumb_path(const std::string& url) {
  std::uint64_t hash = 14695981039346656037ULL;
  for (const char c : url.substr(0, url.find('?'))) {
    hash = (hash ^ static_cast<unsigned char>(c)) * 1099511628211ULL;
  }
  char name[40];
  std::snprintf(name, sizeof(name), "/%016llx", static_cast<unsigned long long>(hash));
  return std::string(kThumbDir) + name + extension_of(url);
}

// Directory part of a URL, for the relative names inside a playlist.
std::string base_of(const std::string& url) {
  const std::string path = url.substr(0, url.find('?'));
  return path.substr(0, path.rfind('/') + 1);
}

}  // namespace

struct ArtService::Impl {
  enum class Work { search, fetch, request, trophies };
  struct Job {
    Work work = Work::search;
    ArtKind kind = ArtKind::background;
    ArtItem item;
    ThemeQuery themes;
    std::string name;
    std::string stem;
    std::uint64_t id = 0;
    unsigned turn = 0;
    bool everywhere = true;
    TrophyAsk ask = TrophyAsk::games;  // of trophies: `id` is the game, `name` the user, `stem` the key
  };
  struct Badge {
    int id = 0;
    std::string url;
  };

  std::thread thread;
  std::mutex mutex;
  std::condition_variable wake;
  std::deque<Job> jobs;
  std::vector<ArtItem> found;
  std::string key;
  bool searching = false;
  std::atomic<bool> stopping{false};
  std::atomic<unsigned> turn{0};  // grows with every search; old ones give up
  std::atomic<int> state{0};
  std::atomic<int> percent{0};
  std::atomic<std::uint64_t> arrived{0};
  std::set<std::uint64_t> tried;
  std::deque<CoverWanted> covers;                             // still to be found
  std::deque<std::pair<std::uint64_t, std::string>> boxes;    // found
  std::atomic<int> boxes_found{0};
  std::deque<TrophyPage> pages;                      // answers
  std::deque<Badge> badges;                          // pictures still to be loaded
  std::deque<std::pair<int, std::string>> icons;     // loaded
  std::atomic<int> trophy_news{0};                   // answers and pictures nobody has taken
  CURL* kept = nullptr;                              // one connection for many small pictures, worker thread only
  long status_code = 0;                              // of the last answer, worker thread only
  bool trouble = false;    // of the network, worker thread only
  std::string box_folder;  // whose list `box_list` is, worker thread only
  std::string box_list;

  std::atomic<bool> halt{false};  // the download of a theme was called off
  bool whole = false;             // one file that shows its own progress, worker thread only
  unsigned working = 0;  // turn of the search being done, worker thread only
  bool is_search = false;

  bool abandoned() const { return stopping || (is_search && working != turn); }

  // ------------------------------------------------------------- network
  struct Sink {
    Impl* self;
    std::string* out;
    std::size_t limit;
    std::FILE* file = nullptr;  // instead of `out`
    std::size_t size = 0;
  };
  static std::size_t receive(char* data, std::size_t size, std::size_t count, void* opaque) {
    auto& sink = *static_cast<Sink*>(opaque);
    const std::size_t bytes = size * count;
    sink.size += bytes;
    if (sink.size > sink.limit) return 0;
    if (sink.file != nullptr) return std::fwrite(data, 1, bytes, sink.file);
    sink.out->append(data, bytes);
    return bytes;
  }
  static int progress(void* opaque, curl_off_t total, curl_off_t now, curl_off_t, curl_off_t) {
    auto& self = *static_cast<Impl*>(opaque);
    if (self.whole) {
      if (total > 0) self.percent = static_cast<int>(now * 100 / total);
      if (self.halt) return 1;
    }
    return self.abandoned() ? 1 : 0;
  }

  bool get(const std::string& url, std::string& out, std::size_t limit, const std::string& bearer = {},
           const std::string& json = {}, std::FILE* file = nullptr) {
    out.clear();
    CURL* handle = kept != nullptr ? kept : curl_easy_init();
    if (handle == nullptr) return false;
    if (kept != nullptr) curl_easy_reset(kept);
    status_code = 0;
    Sink sink{this, &out, limit, file, 0};
    curl_slist* headers = nullptr;
    if (!bearer.empty()) headers = curl_slist_append(headers, ("Authorization: Bearer " + bearer).c_str());
    if (!json.empty()) {
      headers = curl_slist_append(headers, "Content-Type: application/json");
      curl_easy_setopt(handle, CURLOPT_POSTFIELDS, json.c_str());
    }
    if (headers != nullptr) curl_easy_setopt(handle, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(handle, CURLOPT_URL, url.c_str());
    curl_easy_setopt(handle, CURLOPT_WRITEFUNCTION, receive);
    curl_easy_setopt(handle, CURLOPT_WRITEDATA, &sink);
    curl_easy_setopt(handle, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(handle, CURLOPT_MAXREDIRS, 4L);
#if LIBCURL_VERSION_NUM >= 0x075500
    curl_easy_setopt(handle, CURLOPT_PROTOCOLS_STR, "https");
    curl_easy_setopt(handle, CURLOPT_REDIR_PROTOCOLS_STR, "https");
#else
    curl_easy_setopt(handle, CURLOPT_PROTOCOLS, CURLPROTO_HTTPS);
    curl_easy_setopt(handle, CURLOPT_REDIR_PROTOCOLS, CURLPROTO_HTTPS);
#endif
    curl_easy_setopt(handle, CURLOPT_CONNECTTIMEOUT, 8L);
    // A dead connection ends, a slow one may continue.
    curl_easy_setopt(handle, CURLOPT_LOW_SPEED_LIMIT, 200L);
    curl_easy_setopt(handle, CURLOPT_LOW_SPEED_TIME, 15L);
    curl_easy_setopt(handle, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(handle, CURLOPT_USERAGENT, "SwitchXMB/" XMB_VERSION);
    curl_easy_setopt(handle, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(handle, CURLOPT_XFERINFOFUNCTION, progress);
    curl_easy_setopt(handle, CURLOPT_XFERINFODATA, this);
    const CURLcode result = curl_easy_perform(handle);
    long status = 0;
    curl_easy_getinfo(handle, CURLINFO_RESPONSE_CODE, &status);
    status_code = status;
    curl_slist_free_all(headers);
    if (handle != kept) curl_easy_cleanup(handle);
    if (result != CURLE_OK || status != 200) {
      if (result != CURLE_OK || (status != 404 && status != 401)) trouble = true;  // 401: a wrong key
      if (!abandoned()) {
        log_line("[art] %s: %s, HTTP %ld", url.substr(0, url.find('?')).c_str(),
                 curl_easy_strerror(result), status);
      }
      return false;
    }
    return true;
  }

  std::string current_key() {
    const std::lock_guard lock(mutex);
    return key;
  }

  // ------------------------------------------------------------- sources
  using Candidates = std::vector<ArtItem>;

  static void add(Candidates& out, ArtKind kind, const char* source, std::string label,
                  std::string thumb, std::string url) {
    if (url.empty()) return;
    if (kind != ArtKind::video && extension_of(url).empty()) return;
    ArtItem item;
    item.kind = kind;
    item.source = source;
    item.label = std::move(label);
    item.thumb = thumb.empty() ? url : std::move(thumb);
    item.url = std::move(url);
    out.push_back(std::move(item));
  }

  // Another game the user may have meant: no picture, only its name.
  static void suggest(ArtKind kind, const std::string& name, Candidates& out) {
    ArtItem item;
    item.kind = kind;
    item.label = clean_name(name);
    if (!item.label.empty() && name.find("Soundtrack") == std::string::npos) out.push_back(std::move(item));
  }

  void from_steamgriddb(ArtKind kind, const std::string& name, Candidates& out) {
    const std::string bearer = current_key();
    if (bearer.empty() || kind == ArtKind::video) return;
    const std::string api = "https://www.steamgriddb.com/api/v2";
    std::string body;
    if (!get(api + "/search/autocomplete/" + encode(name), body, kMaxText, bearer)) return;
    json_int_t game = 0;
    std::string title;
    {
      const Json json(body);
      const json_t* data = json_object_get(json.root, "data");
      GameMatch best = GameMatch::related;  // the art of another game is worse than none
      for (std::size_t i = 0; i < json_array_size(data); ++i) {
        const json_t* entry = json_array_get(data, i);
        const std::string found_name = text_of(entry, "name");
        const GameMatch fit = match_games(name, found_name);
        if (fit == GameMatch::related) suggest(kind, found_name, out);
        if (fit >= best) continue;
        best = fit;
        game = json_integer_value(json_object_get(entry, "id"));
        title = found_name;
      }
    }
    if (game == 0) return;
    const std::string path = kind == ArtKind::icon
                                 ? "/grids/game/" + std::to_string(game) +
                                       "?dimensions=512x512,1024x1024"
                                 : "/heroes/game/" + std::to_string(game) + "?";
    if (!get(api + path + "&mimes=image/png,image/jpeg&types=static&nsfw=false&humor=false", body,
             kMaxText, bearer)) {
      return;
    }
    const Json json(body);
    const json_t* data = json_object_get(json.root, "data");
    for (std::size_t i = 0; i < std::min<std::size_t>(json_array_size(data), 15); ++i) {
      const json_t* entry = json_array_get(data, i);
      add(out, kind, "SteamGridDB", title, text_of(entry, "thumb"), text_of(entry, "url"));
    }
  }

  void from_steam(ArtKind kind, const std::string& name, Candidates& out) {
    if (kind == ArtKind::icon) return;  // the store has no square art
    std::string body;
    if (!get("https://store.steampowered.com/api/storesearch/?cc=US&l=english&term=" + encode(name),
             body, kMaxText)) {
      return;
    }
    json_int_t app = 0;
    std::string title;
    {
      const Json json(body);
      const json_t* items = json_object_get(json.root, "items");
      GameMatch best = GameMatch::related;
      for (std::size_t i = 0; i < json_array_size(items); ++i) {
        const json_t* entry = json_array_get(items, i);
        const std::string found_name = text_of(entry, "name");
        const GameMatch fit = match_games(name, found_name);
        if (fit == GameMatch::related) suggest(kind, found_name, out);
        if (fit >= best) continue;
        best = fit;
        app = json_integer_value(json_object_get(entry, "id"));
        title = found_name;
      }
    }
    if (app == 0) return;
    const std::string id = std::to_string(app);
    if (kind == ArtKind::background) {
      const std::string cdn = "https://cdn.cloudflare.steamstatic.com/steam/apps/" + id;
      add(out, kind, "Steam", title, {}, cdn + "/library_hero.jpg");
    }
    if (!get("https://store.steampowered.com/api/appdetails?cc=US&l=english&appids=" + id, body,
             kMaxText)) {
      return;
    }
    const Json json(body);
    const json_t* data = json_object_get(json_object_get(json.root, id.c_str()), "data");
    if (kind == ArtKind::video) {
      const json_t* movies = json_object_get(data, "movies");
      for (std::size_t i = 0; i < std::min<std::size_t>(json_array_size(movies), 8); ++i) {
        const json_t* entry = json_array_get(movies, i);
        add(out, kind, "Steam", text_of(entry, "name"), text_of(entry, "thumbnail"),
            text_of(entry, "hls_h264"));
      }
      return;
    }
    const json_t* shots = json_object_get(data, "screenshots");
    for (std::size_t i = 0; i < std::min<std::size_t>(json_array_size(shots), 12); ++i) {
      const json_t* entry = json_array_get(shots, i);
      add(out, kind, "Steam", title, text_of(entry, "path_thumbnail"), text_of(entry, "path_full"));
    }
  }

  void from_nintendo(ArtKind kind, const std::string& name, Candidates& out) {
    if (kind == ArtKind::video) return;
    std::string body;
    if (!get("https://searching.nintendo-europe.com/en/select?rows=12&start=0&wt=json"
             "&fq=type%3AGAME%20AND%20system_type%3Anintendoswitch*&q=" + encode(name),
             body, kMaxText)) {
      return;
    }
    const Json json(body);
    const json_t* docs = json_object_get(json_object_get(json.root, "response"), "docs");
    for (std::size_t i = 0; i < json_array_size(docs); ++i) {
      const json_t* entry = json_array_get(docs, i);
      const std::string title = text_of(entry, "title");
      if (const GameMatch fit = match_games(name, title); fit >= GameMatch::related) {
        if (fit == GameMatch::related) suggest(kind, title, out);
        continue;
      }
      const auto offer = [&](const char* field) {
        std::string small = text_of(entry, field);
        if (small.starts_with("//")) small = "https:" + small;
        std::string large = small;
        // The search lists 500-pixel copies, the same names exist at 1600.
        if (const std::size_t at = large.find("_image500w"); at != std::string::npos) {
          large.replace(at, 10, kind == ArtKind::icon ? "_image500w" : "_image1600w");
        }
        add(out, kind, "Nintendo", title, small, large);
      };
      if (kind == ArtKind::icon) {
        offer("image_url_sq_s");
      } else {
        offer("image_url_h16x9_s");
        offer("image_url_h2x1_s");
      }
    }
  }

  // ---------------------------------------------------------------- jobs
  Candidates collect(ArtKind kind, const std::string& raw, bool everywhere = true) {
    const std::string name = clean_name(raw);
    Candidates out;
    if (!abandoned()) from_steamgriddb(kind, name, out);
    if (!abandoned() && everywhere) from_steam(kind, name, out);
    if (!abandoned() && everywhere) from_nintendo(kind, name, out);
    return out;
  }

  // GraphQL of themezer.net, open to everybody. Pages of pictures and names;
  // the theme itself is fetched only when somebody asks for it.
  void do_themes(const Job& job) {
    const ThemeQuery& query = job.themes;
    static constexpr const char* kOrders[] = {"Downloads", "Trending", "Created", "Updated"};
    std::string text = "{ps3{themes(paginationArgs:{limit:" + std::to_string(kThemesPerPage) +
                       ",page:" + std::to_string(query.page) + "},sort:" +
                       kOrders[static_cast<std::size_t>(query.order)] + ",order:Desc,isNSFW:false";
    if (query.dynamic != 0) text += std::string(",isDynamic:") + (query.dynamic == 1 ? "true" : "false");
    if (!query.text.empty()) {
      json_t* name = json_string(query.text.c_str());  // its escapes are those of GraphQL
      char* quoted_name = json_dumps(name, JSON_ENCODE_ANY);
      if (quoted_name != nullptr) text += std::string(",query:") + quoted_name;
      std::free(quoted_name);
      json_decref(name);
    }
    text += "){pageInfo{itemCount} nodes{hexId name downloadCount isDynamic customAuthor creator{username} "
            "downloadUrl preview{thumbUrl hdUrl}}}}}";
    std::string body;
    {
      json_t* request = json_object();
      json_object_set_new(request, "query", json_string(text.c_str()));
      char* whole_request = json_dumps(request, JSON_COMPACT);
      body = whole_request != nullptr ? whole_request : "";
      std::free(whole_request);
      json_decref(request);
    }
    std::string answer;
    if (!get("https://api.themezer.net/graphql", answer, kMaxText, {}, body)) return;
    const Json json(answer);
    const json_t* themes = json_object_get(json_object_get(json_object_get(json.root, "data"), "ps3"), "themes");
    const json_t* nodes = json_object_get(themes, "nodes");
    const int total = static_cast<int>(json_integer_value(
        json_object_get(json_object_get(themes, "pageInfo"), "itemCount")));
    if (nodes == nullptr) log_line("[art] themezer: an answer without themes");
    for (std::size_t i = 0; i < json_array_size(nodes); ++i) {
      serve_fetches();  // nobody waits for the rest of the page
      if (abandoned()) return;
      const json_t* node = json_array_get(nodes, i);
      ArtItem item;
      item.kind = ArtKind::theme;
      item.id = text_of(node, "hexId");
      item.label = text_of(node, "name");
      item.url = text_of(node, "downloadUrl");
      item.total = total;
      item.source = text_of(node, "customAuthor");
      if (item.source.empty()) item.source = text_of(json_object_get(node, "creator"), "username");
      item.source += "|" + std::to_string(json_integer_value(json_object_get(node, "downloadCount"))) +
                     (json_is_true(json_object_get(node, "isDynamic")) ? "|1" : "|0");
      const bool plain_id = !item.id.empty() && std::all_of(item.id.begin(), item.id.end(), [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f');
      });
      if (!plain_id || !item.url.starts_with("https://api.themezer.net/")) continue;
      // The site keeps WebP and converts on request.
      const auto jpeg = [node](const char* size) {
        std::string url = text_of(json_object_get(node, "preview"), size);
        if (const std::size_t end = url.find(".webp"); end != std::string::npos) url.insert(end + 5, "@jpg");
        return url;
      };
      const std::string picture = jpeg("thumbUrl");
      item.large = jpeg("hdUrl");
      if (!picture.empty()) {
        std::string path = thumb_path(picture);
        if (!path.ends_with(".jpg")) path += ".jpg";
        std::string bytes;
        if (exists(path) || (get(picture, bytes, kMaxImage) && looks_like_image(bytes) && write_whole(path, bytes))) {
          item.thumb = path;
        }
      }
      const std::lock_guard lock(mutex);
      if (job.turn == turn) found.push_back(std::move(item));
    }
  }

  void do_startups(const Job& job) {
    std::string answer;
    const std::string query = "https://steamdeckrepo.com/api/posts?type=boot_video&sort=downloads-desc&per_page=" +
                              std::to_string(kStartupsPerPage) + "&page=" + std::to_string(job.themes.page) +
                              (job.themes.text.empty() ? std::string{} : "&search=" + encode(job.themes.text));
    if (!get(query, answer, kMaxText)) return;
    const Json json(answer);
    const json_t* posts = json_object_get(json.root, "posts");
    if (posts == nullptr) log_line("[art] steamdeckrepo: an answer without films");
    for (std::size_t i = 0; i < json_array_size(posts); ++i) {
      serve_fetches();
      if (abandoned()) return;
      const json_t* post = json_array_get(posts, i);
      ArtItem item;
      item.kind = ArtKind::startup;
      item.label = text_of(post, "title");
      item.source = text_of(json_object_get(post, "user"), "steam_name");
      item.total = static_cast<int>(json_integer_value(json_object_get(post, "video_duration")));
      // The film itself is VP9; its copy in H.264 is easier on the processor.
      item.url = text_of(post, "video_preview");
      const auto known = [](const std::string& url) {
        return url.starts_with("https://cdn.steamdeckrepo.com/") || url.starts_with("https://i.imgur.com/");
      };
      const std::string picture = text_of(post, "thumbnail");
      if (!known(item.url) || !item.url.ends_with(".mp4") || !known(picture)) continue;
      const std::string path = thumb_path(picture);
      std::string bytes;
      if (!exists(path) &&
          (!get(picture, bytes, kMaxImage) || !looks_like_image(bytes) || !write_whole(path, bytes))) {
        continue;
      }
      item.thumb = path;
      const std::lock_guard lock(mutex);
      if (job.turn == turn) found.push_back(std::move(item));
    }
  }

  // Straight to the card: a theme may be larger than the memory that is left.
  // `magic` stands at byte `where` of a proper file.
  bool save_file(const std::string& url, const std::string& path, std::size_t limit, long where, const char* magic) {
    const std::string temp = path + ".part";
    std::FILE* file = std::fopen(temp.c_str(), "wb+");
    if (file == nullptr) return false;
    std::string none;
    whole = true;
    bool good = get(url, none, limit, {}, {}, file) && !halt;
    whole = false;
    char head[4]{};
    if (good && (std::fseek(file, where, SEEK_SET) != 0 || std::fread(head, 1, 4, file) != 4 || std::memcmp(head, magic, 4) != 0)) {
      log_line("[art] %s: not the file it should be", url.c_str());
      good = false;
    }
    good = std::fclose(file) == 0 && good;
    if (good) {
      std::remove(path.c_str());
      good = std::rename(temp.c_str(), path.c_str()) == 0;
    }
    if (!good) std::remove(temp.c_str());
    return good;
  }

  void do_fetch(const Job& job) {
    const bool search = std::exchange(is_search, false);
    bool ok = false;
    switch (job.item.kind) {
      case ArtKind::video: ok = save_trailer(job.item.url, job.stem + ".mp4"); break;
      case ArtKind::theme: ok = save_file(job.item.url, job.stem + ".p3t", kMaxTheme, 0, "P3TF"); break;
      case ArtKind::startup: ok = save_file(job.item.url, job.stem + ".mp4", kMaxVideo, 4, "ftyp"); break;
      default: ok = !save_picture(job.item.url, job.stem).empty(); break;
    }
    is_search = search;
    state = ok ? 2 : 3;
  }

  // Downloads that were asked for while a search is going on.
  void serve_fetches() {
    while (!stopping) {
      Job job;
      {
        const std::lock_guard lock(mutex);
        const auto next = std::find_if(jobs.begin(), jobs.end(), [](const Job& one) { return one.work == Work::fetch; });
        if (next == jobs.end()) return;
        job = std::move(*next);
        jobs.erase(next);
      }
      do_fetch(job);
    }
  }

  void do_search(const Job& job) {
    if (job.kind == ArtKind::theme) return do_themes(job);
    if (job.kind == ArtKind::startup) return do_startups(job);
    std::set<std::string> seen;
    for (ArtItem& item : collect(job.kind, job.name)) {
      if (abandoned()) return;
      if (!seen.insert(item.url.empty() ? "game " + item.label : item.url).second) continue;
      if (item.url.empty()) {
        const std::lock_guard lock(mutex);
        if (job.turn == turn) found.push_back(std::move(item));
        continue;
      }
      const std::string path = thumb_path(item.thumb);
      std::string bytes;
      if (!exists(path) && (!get(item.thumb, bytes, kMaxImage) || !looks_like_image(bytes) ||
                            !write_whole(path, bytes))) {
        continue;
      }
      item.thumb = path;
      const std::lock_guard lock(mutex);
      if (job.turn == turn) found.push_back(std::move(item));
    }
  }

  std::string save_picture(const std::string& url, const std::string& stem) {
    std::string bytes;
    if (!get(url, bytes, kMaxImage) || !looks_like_image(bytes)) {
      // Not every Nintendo picture has a large copy.
      const std::size_t at = url.find("_image1600w");
      if (at == std::string::npos) return {};
      return save_picture(std::string(url).replace(at, 11, "_image500w"), stem);
    }
    const std::string path = stem + (bytes.front() == '\x89' ? ".png" : ".jpg");
    return write_whole(path, bytes) ? path : std::string{};
  }

  // A trailer is an HLS playlist: a header and many short pieces that simply
  // follow each other in one MP4 file.
  bool save_trailer(const std::string& master, const std::string& path) {
    std::string list;
    if (!get(master, list, kMaxText)) return false;
    std::string variant;
    std::string any;
    std::string sound;
    int height = 0;
    std::size_t at = 0;
    const auto next_line = [&](const std::string& text) {
      const std::size_t end = std::min(text.find('\n', at), text.size());
      std::string line = text.substr(at, end - at);
      at = end + 1;
      if (!line.empty() && line.back() == '\r') line.pop_back();
      return line;
    };
    while (at < list.size()) {
      const std::string line = next_line(list);
      if (line.starts_with("#EXT-X-MEDIA:") && line.find("TYPE=AUDIO") != std::string::npos) {
        if (sound.empty()) sound = quoted(line, "URI=\"");
      } else if (const std::size_t size = line.find("RESOLUTION="); size != std::string::npos) {
        const std::size_t cross = line.find('x', size);
        height = cross == std::string::npos ? 0 : std::atoi(line.c_str() + cross + 1);
      } else if (!line.empty() && line[0] != '#') {
        any = line;
        // 480 lines decode comfortably on one core and suit a background.
        if (height <= 480 && variant.empty()) variant = line;
      }
    }
    if (variant.empty()) variant = any;
    if (variant.empty() || !save_stream(base_of(master) + variant, path, 0, sound.empty() ? 100 : 92)) {
      return false;
    }
    // Steam keeps the sound apart. A film without it is still a film.
    const std::string track = path.substr(0, path.rfind('.')) + ".m4a";
    std::remove(track.c_str());  // left by a download that was stopped
    if (!sound.empty() && !save_stream(base_of(master) + sound, track, 92, 100)) {
      log_line("[art] the trailer has no sound");
    }
    return true;
  }

  static std::string quoted(const std::string& line, std::string_view key) {
    const std::size_t from = line.find(key);
    if (from == std::string::npos) return {};
    return line.substr(from + key.size(), line.find('"', from + key.size()) - from - key.size());
  }

  bool save_stream(const std::string& playlist, const std::string& path, int from, int to) {
    std::string list;
    if (!get(playlist, list, kMaxText)) return false;
    std::vector<std::string> pieces;
    double seconds = 0.0;
    std::size_t at = 0;
    const auto next_line = [&](const std::string& text) {
      const std::size_t end = std::min(text.find('\n', at), text.size());
      std::string line = text.substr(at, end - at);
      at = end + 1;
      if (!line.empty() && line.back() == '\r') line.pop_back();
      return line;
    };
    while (at < list.size() && seconds < kTrailerSeconds) {
      const std::string line = next_line(list);
      if (line.starts_with("#EXT-X-MAP:")) {
        if (std::string head = quoted(line, "URI=\""); !head.empty()) pieces.push_back(std::move(head));
      } else if (line.starts_with("#EXTINF:")) {
        seconds += std::atof(line.c_str() + 8);
      } else if (!line.empty() && line[0] != '#') {
        pieces.push_back(line);
      }
    }
    const std::string temp = path + ".part";
    std::FILE* file = std::fopen(temp.c_str(), "wb");
    if (file == nullptr) return false;
    std::size_t total = 0;
    bool ok = !pieces.empty();
    std::string bytes;
    for (std::size_t i = 0; ok && i < pieces.size(); ++i) {
      ok = !pieces[i].starts_with("http") && get(base_of(playlist) + pieces[i], bytes, kMaxImage) &&
           std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
      total += bytes.size();
      if (total > kMaxVideo) break;
      percent = from + static_cast<int>((i + 1) * static_cast<std::size_t>(to - from) / pieces.size());
    }
    ok = std::fclose(file) == 0 && ok;
    if (ok) {
      std::remove(path.c_str());
      ok = std::rename(temp.c_str(), path.c_str()) == 0;
    }
    if (!ok) std::remove(temp.c_str());
    return ok;
  }

  void do_request(const Job& job) {
    if (!tried.insert(job.id).second) return;
    for (const ArtItem& item : collect(ArtKind::background, job.name, job.everywhere)) {
      if (stopping) return;
      if (item.url.empty() || save_picture(item.url, job.stem).empty()) continue;
      arrived = job.id;
      return;
    }
  }

  // ------------------------------------------------------------ trophies
  static int number_of(const json_t* object, const char* name) {
    const json_t* value = json_object_get(object, name);
    if (json_is_integer(value)) return static_cast<int>(json_integer_value(value));
    const char* text = json_string_value(value);
    return text != nullptr ? std::atoi(text) : 0;
  }
  void add_badge(TrophyRow& row, const std::string& picture, std::deque<Badge>& wanted) {
    if (picture.empty()) return;
    const std::string url = "https://media.retroachievements.org" + picture;
    row.icon = thumb_path(url);
    if (exists(row.icon)) return;
    row.icon.clear();
    wanted.push_back({row.id, url});
  }
  void do_trophies(const Job& job) {
    TrophyPage page;
    page.ask = job.ask;
    page.game = static_cast<int>(job.id);
    std::deque<Badge> wanted;
    const std::string who = "y=" + encode(job.stem) + "&u=" + encode(job.name);
    const auto ask = [&](const char* what, const std::string& more, std::string& answer) {
      const bool ok = get(std::string("https://retroachievements.org/API/API_") + what + ".php?" + who + more, answer, kMaxText);
      if (!ok && (status_code == 401 || status_code == 403 || status_code == 404 || status_code == 422)) page.state = TrophyPage::State::denied;
      return ok;
    };
    std::string answer;
    if (job.ask == TrophyAsk::games) {
      if (ask("GetUserProfile", "", answer)) {
        {
          const Json profile(answer);
          page.points = std::max(number_of(profile.root, "TotalPoints"), number_of(profile.root, "TotalSoftcorePoints"));
        }
        if (ask("GetUserRecentlyPlayedGames", "&c=50", answer)) {
          const Json games(answer);
          if (json_is_array(games.root)) page.state = TrophyPage::State::ready;
          for (std::size_t n = 0; n < json_array_size(games.root); ++n) {
            const json_t* one = json_array_get(games.root, n);
            TrophyRow row;
            row.id = number_of(one, "GameID");
            row.title = text_of(one, "Title");
            row.text = text_of(one, "ConsoleName");
            row.when = text_of(one, "LastPlayed");
            row.earned = number_of(one, "NumAchieved");
            row.total = number_of(one, "NumPossibleAchievements");
            if (row.total == 0) continue;
            add_badge(row, text_of(one, "ImageIcon"), wanted);
            page.rows.push_back(std::move(row));
          }
        }
      }
    } else if (job.ask == TrophyAsk::game) {
      if (ask("GetGameInfoAndUserProgress", "&g=" + std::to_string(job.id), answer)) {
        const Json game(answer);
        json_t* list = json_object_get(game.root, "Achievements");
        if (json_is_object(game.root)) page.state = TrophyPage::State::ready;
        std::vector<std::pair<int, TrophyRow>> rows;
        const auto take = [&](const json_t* one) {
          TrophyRow row;
          row.id = number_of(one, "ID");
          row.title = text_of(one, "Title");
          row.text = text_of(one, "Description");
          row.when = text_of(one, "DateEarned");
          row.points = number_of(one, "Points");
          rows.emplace_back(number_of(one, "DisplayOrder"), std::move(row));
          const std::string name = text_of(one, "BadgeName");
          rows.back().second.icon = name.empty() ? name : "/Badge/" + name + (rows.back().second.when.empty() ? "_lock.png" : ".png");
        };
        if (json_is_object(list)) {
          for (void* at = json_object_iter(list); at != nullptr; at = json_object_iter_next(list, at)) take(json_object_iter_value(at));
        } else {
          for (std::size_t n = 0; n < json_array_size(list); ++n) take(json_array_get(list, n));
        }
        // The earned ones first, the newest at the top; the rest in the order of the site.
        std::stable_sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) {
          if (a.second.when != b.second.when) return a.second.when > b.second.when;
          return a.first < b.first;
        });
        for (auto& [order, row] : rows) {
          const std::string picture = std::exchange(row.icon, {});
          add_badge(row, picture, wanted);
          page.rows.push_back(std::move(row));
        }
      }
    } else if (ask("GetUserRecentAchievements", "&m=720", answer)) {
      const Json list(answer);
      if (json_is_array(list.root)) page.state = TrophyPage::State::ready;
      for (std::size_t n = 0; n < json_array_size(list.root); ++n) {
        const json_t* one = json_array_get(list.root, n);
        TrophyRow row;
        row.id = number_of(one, "AchievementID");
        row.title = text_of(one, "Title");
        row.text = text_of(one, "GameTitle");
        row.when = text_of(one, "Date");
        row.points = number_of(one, "Points");
        add_badge(row, text_of(one, "BadgeURL"), wanted);
        page.rows.push_back(std::move(row));
      }
    }
    if (page.state == TrophyPage::State::ready) log_line("[art] trophies: answer %d, %d rows", static_cast<int>(job.ask), static_cast<int>(page.rows.size()));
    if (stopping) return;
    const std::lock_guard lock(mutex);
    if (job.ask != TrophyAsk::recent) badges.clear();  // of the page before
    for (Badge& one : wanted) badges.push_back(std::move(one));
    pages.push_back(std::move(page));
    ++trophy_news;
  }
  void do_badge(const Badge& badge) {
    if (kept == nullptr) kept = curl_easy_init();
    const std::string path = thumb_path(badge.url);
    std::string bytes;
    trouble = false;
    if (exists(path) || (get(badge.url, bytes, kMaxImage) && looks_like_image(bytes) && write_whole(path, bytes))) {
      const std::lock_guard lock(mutex);
      icons.emplace_back(badge.id, path);
      ++trophy_news;
    } else if (trouble) {
      const std::lock_guard lock(mutex);
      badges.clear();
    }
  }
  void drop_connection() {
    if (kept != nullptr) curl_easy_cleanup(kept);
    kept = nullptr;
  }

  // ------------------------------------------------------ covers of roms
  // The names of a folder of thumbnails.libretro.com, kept on the card.
  bool load_boxes(const std::string& folder) {
    if (box_folder == folder) return true;
    const std::string path = std::string(kBoxDir) + "/" + folder + ".txt";
    box_folder.clear();
    box_list.clear();
    if (std::FILE* file = std::fopen(path.c_str(), "rb"); file != nullptr) {
      char part[8192];
      for (std::size_t got = 0; (got = std::fread(part, 1, sizeof(part), file)) > 0;) box_list.append(part, got);
      std::fclose(file);
    }
    if (box_list.empty()) {
      std::string page;
      if (!get("https://thumbnails.libretro.com/" + encode(folder) + "/Named_Boxarts/", page, kMaxText)) return false;
      constexpr std::string_view kLink = "<a href=\"";
      for (std::size_t at = 0; (at = page.find(kLink, at)) != std::string::npos;) {
        at += kLink.size();
        const std::size_t end = page.find('"', at);
        if (end == std::string::npos) break;
        const std::string_view link = std::string_view(page).substr(at, end - at);
        at = end;
        if (!link.ends_with(".png")) continue;
        for (std::size_t n = 0; n + 4 < link.size(); ++n) {
          if (link[n] == '%' && n + 2 < link.size()) {
            box_list += static_cast<char>(std::strtoul(std::string(link.substr(n + 1, 2)).c_str(), nullptr, 16));
            n += 2;
          } else {
            box_list += link[n];
          }
        }
        box_list += '\n';
      }
      if (!box_list.empty()) write_whole(path, box_list);
    }
    box_folder = folder;
    return true;
  }

  void do_cover(const CoverWanted& game) {
    char stem[128];
    std::snprintf(stem, sizeof(stem), "%s/%016llx", kBoxDir, static_cast<unsigned long long>(game.id));
    trouble = false;
    std::string path;
    const std::string name = rom_search_name(game.file);
    Candidates found;
    from_steamgriddb(ArtKind::icon, name, found);
    std::erase_if(found, [](const ArtItem& item) { return item.url.empty(); });
    for (std::size_t n = 0; n < found.size() && n < 2 && path.empty() && !stopping; ++n) {
      if (!found[n].url.empty() && match_games(name, found[n].label) == GameMatch::same) path = save_picture(found[n].url, stem);  // a wrong one is worse than none
    }
    for (std::size_t at = 0; at < game.boxes.size() && path.empty() && !stopping;) {
      const std::size_t end = std::min(game.boxes.find('|', at), game.boxes.size());
      const std::string folder = game.boxes.substr(at, end - at);
      at = end + 1;
      if (!load_boxes(folder)) continue;
      // The list names files the site does not have, so the next ones count as well.
      const std::vector<std::string> same = boxes_for(box_list, game.file);
      for (std::size_t n = 0; n < same.size() && n < 4 && path.empty() && !stopping && !trouble; ++n) {
        path = save_picture("https://thumbnails.libretro.com/" + encode(folder) + "/Named_Boxarts/" + encode(same[n]) + ".png", stem);
      }
    }
    if (stopping) return;
    if (!path.empty()) {
      const std::lock_guard lock(mutex);
      boxes.emplace_back(game.id, std::move(path));
      boxes_found = static_cast<int>(boxes.size());
    } else if (trouble) {
      log_line("[art] covers of roms: the network is in trouble, later again");
      const std::lock_guard lock(mutex);
      covers.clear();
    } else if (std::FILE* file = std::fopen((std::string(kBoxDir) + "/none.txt").c_str(), "a"); file != nullptr) {
      std::fprintf(file, "%016llx\n", static_cast<unsigned long long>(game.id));
      std::fclose(file);
    }
  }

  void run() {
    while (true) {
      Job job;
      std::optional<CoverWanted> game;
      std::optional<Badge> badge;
      bool last_badge = false;
      {
        std::unique_lock lock(mutex);
        wake.wait(lock, [this] { return stopping || !jobs.empty() || !badges.empty() || !covers.empty(); });
        if (stopping) return;
        if (jobs.empty() && !badges.empty()) {
          badge = std::move(badges.front());
          badges.pop_front();
          last_badge = badges.empty();
        } else if (jobs.empty()) {
          game = std::move(covers.front());
          covers.pop_front();
        } else {
          job = std::move(jobs.front());
          jobs.pop_front();
        }
      }
      if (badge) {
        is_search = false;
        do_badge(*badge);
        if (last_badge) drop_connection();
        continue;
      }
      drop_connection();
      if (game) {
        is_search = false;
        try {
          do_cover(*game);
        } catch (const std::bad_alloc&) {
          log_line("[art] no memory for a cover");
        }
        const std::lock_guard lock(mutex);
        if (covers.empty()) {  // done: a list takes up to a megabyte
          box_folder.clear();
          box_list = {};
        }
        continue;
      }
      is_search = job.work == Work::search;
      working = job.turn;
      try {
        if (job.work == Work::search) {
          do_search(job);
        } else if (job.work == Work::trophies) {
          do_trophies(job);
        } else if (job.work == Work::request) {
          do_request(job);
        } else {
          do_fetch(job);
        }
      } catch (const std::bad_alloc&) {
        log_line("[art] no memory for a download");
        whole = false;
        if (job.work == Work::search || job.work == Work::fetch) state = 3;
      }
      if (job.work != Work::search) continue;
      const std::lock_guard lock(mutex);
      if (job.turn == turn) searching = false;
    }
  }

  void push(Job job) {
    {
      const std::lock_guard lock(mutex);
      if (job.work == Work::search) {
        std::erase_if(jobs, [](const Job& old) { return old.work == Work::search || old.work == Work::request; });
      } else if (job.work == Work::request) {
        std::erase_if(jobs, [](const Job& old) { return old.work == Work::request; });
      }
      jobs.push_back(std::move(job));
    }
    wake.notify_one();
  }
};

ArtService::ArtService() : impl_(std::make_unique<Impl>()) {}
ArtService::~ArtService() { stop(); }

void ArtService::start(std::function<void()> prepare) {
  if (impl_->thread.joinable()) return;
  mkdir(kThumbDir, 0777);
  curl_global_init(CURL_GLOBAL_DEFAULT);
  impl_->stopping = false;
  impl_->thread = std::thread([this, prepare = std::move(prepare)] {
    if (prepare) prepare();
    impl_->run();
    impl_->drop_connection();
  });
}

void ArtService::stop() {
  if (!impl_->thread.joinable()) return;
  {
    const std::lock_guard lock(impl_->mutex);
    impl_->stopping = true;
  }
  impl_->wake.notify_all();
  impl_->thread.join();
  curl_global_cleanup();
}

void ArtService::set_key(const std::string& key) {
  const std::lock_guard lock(impl_->mutex);
  impl_->key = key;
}

void ArtService::search(ArtKind kind, const std::string& name) {
  Impl::Job job;
  job.work = Impl::Work::search;
  job.kind = kind;
  job.name = name;
  {
    const std::lock_guard lock(impl_->mutex);
    job.turn = ++impl_->turn;
    impl_->found.clear();
    impl_->searching = true;
  }
  impl_->push(std::move(job));
}

void ArtService::search_themes(const ThemeQuery& query) {
  Impl::Job job;
  job.work = Impl::Work::search;
  job.kind = ArtKind::theme;
  job.themes = query;
  {
    const std::lock_guard lock(impl_->mutex);
    job.turn = ++impl_->turn;
    impl_->found.clear();
    impl_->searching = true;
  }
  impl_->push(std::move(job));
}

void ArtService::search_startups(const std::string& text, int page) {
  Impl::Job job;
  job.work = Impl::Work::search;
  job.kind = ArtKind::startup;
  job.themes.text = text;
  job.themes.page = page;
  {
    const std::lock_guard lock(impl_->mutex);
    job.turn = ++impl_->turn;
    impl_->found.clear();
    impl_->searching = true;
  }
  impl_->push(std::move(job));
}

void ArtService::trophies(TrophyAsk what, int game, const std::string& user, const std::string& key) {
  Impl::Job job;
  job.work = Impl::Work::trophies;
  job.ask = what;
  job.id = static_cast<std::uint64_t>(game);
  job.name = user;
  job.stem = key;
  impl_->push(std::move(job));
}
bool ArtService::trophy_page(TrophyPage& page) {
  if (impl_->trophy_news == 0) return false;
  const std::lock_guard lock(impl_->mutex);
  if (impl_->pages.empty()) return false;
  page = std::move(impl_->pages.front());
  impl_->pages.pop_front();
  --impl_->trophy_news;
  return true;
}
bool ArtService::trophy_icon(int& id, std::string& path) {
  if (impl_->trophy_news == 0) return false;
  const std::lock_guard lock(impl_->mutex);
  if (impl_->icons.empty()) return false;
  id = impl_->icons.front().first;
  path = std::move(impl_->icons.front().second);
  impl_->icons.pop_front();
  --impl_->trophy_news;
  return true;
}

void ArtService::stop_download() { impl_->halt = true; }

void ArtService::cancel() {
  const std::lock_guard lock(impl_->mutex);
  ++impl_->turn;
  impl_->found.clear();
  impl_->searching = false;
}

bool ArtService::results(std::vector<ArtItem>& out) {
  const std::lock_guard lock(impl_->mutex);
  for (ArtItem& item : impl_->found) out.push_back(std::move(item));
  impl_->found.clear();
  return impl_->searching;
}

void ArtService::fetch(const ArtItem& item, const std::string& stem) {
  impl_->state = 1;
  impl_->percent = 0;
  impl_->halt = false;
  Impl::Job job;
  job.work = Impl::Work::fetch;
  job.item = item;
  job.stem = stem;
  impl_->push(std::move(job));
}

ArtDownload ArtService::download() const {
  ArtDownload out;
  out.state = static_cast<ArtDownload::State>(impl_->state.load());
  out.percent = impl_->percent;
  return out;
}

void ArtService::request(std::uint64_t id, const std::string& name, const std::string& stem,
                         bool everywhere) {
  Impl::Job job;
  job.work = Impl::Work::request;
  job.id = id;
  job.name = name;
  job.stem = stem;
  job.everywhere = everywhere;
  impl_->push(std::move(job));
}

std::uint64_t ArtService::poll() { return impl_->arrived.exchange(0); }

void ArtService::covers(std::vector<CoverWanted> list) {
  {
    const std::lock_guard lock(impl_->mutex);
    impl_->covers.assign(std::make_move_iterator(list.begin()), std::make_move_iterator(list.end()));
  }
  impl_->wake.notify_one();
}

bool ArtService::cover(std::uint64_t& id, std::string& path) {
  if (impl_->boxes_found == 0) return false;
  const std::lock_guard lock(impl_->mutex);
  if (impl_->boxes.empty()) return false;
  id = impl_->boxes.front().first;
  path = std::move(impl_->boxes.front().second);
  impl_->boxes.pop_front();
  impl_->boxes_found = static_cast<int>(impl_->boxes.size());
  return true;
}

}  // namespace xmb
