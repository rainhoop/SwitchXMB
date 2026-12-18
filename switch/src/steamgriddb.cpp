// Stage V7: optional SteamGridDB artwork provider.
//
// The render loop must stay at 60 fps, so the API search and the image download
// run on one background worker. The main thread only enqueues the highlighted
// title and uploads the finished file as a texture. The worker writes the
// artwork to the SD-card cache first, so later runs never touch the network for
// an already downloaded title.

#include "steamgriddb.hpp"

#include "log.hpp"
#include "title_media.hpp"

#include <switch.h>

#include <curl/curl.h>
#include <jansson.h>

#include <atomic>
#include <cctype>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <sys/stat.h>
#include <thread>

namespace openxmb::switch_port {
namespace {

constexpr const char* kApiBase = "https://www.steamgriddb.com/api/v2";
constexpr const char* kBaseDir = "sdmc:/switch/SwitchXMB";
constexpr const char* kCacheDir = "sdmc:/switch/SwitchXMB/cache";
constexpr const char* kArtDir = "sdmc:/switch/SwitchXMB/cache/steamgriddb";
constexpr std::size_t kMaxJsonBytes = 4U * 1024U * 1024U;
constexpr std::size_t kMaxImageBytes = 24U * 1024U * 1024U;
constexpr std::size_t kAttemptedCapacity = 256;

struct request {
  std::uint64_t application_id = 0;
  char title[256] = {};
};

struct download_buffer {
  std::string bytes;
  std::size_t limit = 0;
};

std::mutex g_mutex;
std::condition_variable g_condition;
request g_pending{};
bool g_has_pending = false;
std::uint64_t g_inflight = 0;
std::atomic<bool> g_shutdown{false};
std::atomic<std::uint64_t> g_wanted{0};
std::thread g_worker;
bool g_started = false;
bool g_key_present = false;
char g_key[96] = {};

bool g_socket_ready = false;
bool g_socket_owned = false;
bool g_ssl_ready = false;
bool g_ssl_owned = false;

std::mutex g_ready_mutex;
std::uint64_t g_ready_id = 0;
char g_ready_path[512] = {};

std::uint64_t g_attempted[kAttemptedCapacity] = {};
std::size_t g_attempted_count = 0;

void ensure_directories() {
  mkdir(kBaseDir, 0777);
  mkdir(kCacheDir, 0777);
  mkdir(kArtDir, 0777);
}

std::string cache_path(std::uint64_t application_id,
                       const char* extension) {
  char path[256] = {};
  make_steamgriddb_cache_path(application_id, extension, path, sizeof(path));
  return std::string(path);
}

bool was_attempted(std::uint64_t application_id) {
  for (std::size_t index = 0; index < g_attempted_count; ++index) {
    if (g_attempted[index] == application_id) {
      return true;
    }
  }
  return false;
}

void remember_attempt(std::uint64_t application_id) {
  if (g_attempted_count < kAttemptedCapacity) {
    g_attempted[g_attempted_count++] = application_id;
  }
}

void mark_no_match(std::uint64_t application_id) {
  const std::string path = cache_path(application_id, ".none");
  FILE* file = std::fopen(path.c_str(), "wb");
  if (file == nullptr) {
    log_line("[OpenXMB] steamgriddb: cannot write miss marker %s",
             path.c_str());
    return;
  }
  std::fputs("no SteamGridDB artwork\n", file);
  std::fclose(file);
}

std::size_t receive(char* data, std::size_t size, std::size_t count,
                    void* opaque) {
  auto& buffer = *static_cast<download_buffer*>(opaque);
  if (size == 0 || count == 0) {
    return 0;
  }
  if (count > buffer.limit / size) {
    return 0;
  }
  const std::size_t bytes = size * count;
  if (bytes > buffer.limit - buffer.bytes.size()) {
    return 0;
  }
  buffer.bytes.append(data, bytes);
  return bytes;
}

int progress(void*, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
  return g_shutdown.load(std::memory_order_relaxed) ? 1 : 0;
}

bool http_get(const std::string& url, const char* bearer, bool json_request,
              std::string& out, long& status, std::size_t limit) {
  CURL* handle = curl_easy_init();
  if (handle == nullptr) {
    log_line("[OpenXMB] steamgriddb: curl_easy_init failed");
    return false;
  }

  download_buffer buffer;
  buffer.limit = limit;
  curl_slist* headers = nullptr;
  if (bearer != nullptr && bearer[0] != '\0') {
    std::string authorization = "Authorization: Bearer ";
    authorization += bearer;
    headers = curl_slist_append(headers, authorization.c_str());
  }
  headers = curl_slist_append(
      headers, json_request ? "Accept: application/json"
                            : "Accept: image/png, image/jpeg");

  curl_easy_setopt(handle, CURLOPT_URL, url.c_str());
  if (headers != nullptr) {
    curl_easy_setopt(handle, CURLOPT_HTTPHEADER, headers);
  }
  curl_easy_setopt(handle, CURLOPT_WRITEFUNCTION, receive);
  curl_easy_setopt(handle, CURLOPT_WRITEDATA, &buffer);
  curl_easy_setopt(handle, CURLOPT_FOLLOWLOCATION, 1L);
  curl_easy_setopt(handle, CURLOPT_MAXREDIRS, 3L);
  curl_easy_setopt(handle, CURLOPT_PROTOCOLS,
                   static_cast<long>(CURLPROTO_HTTPS));
  curl_easy_setopt(handle, CURLOPT_REDIR_PROTOCOLS,
                   static_cast<long>(CURLPROTO_HTTPS));
  curl_easy_setopt(handle, CURLOPT_CONNECTTIMEOUT, 5L);
  curl_easy_setopt(handle, CURLOPT_TIMEOUT, 20L);
  curl_easy_setopt(handle, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(handle, CURLOPT_USERAGENT,
                   "OpenXMB/0.3 (Nintendo Switch)");
  curl_easy_setopt(handle, CURLOPT_SSL_VERIFYPEER, 1L);
  curl_easy_setopt(handle, CURLOPT_SSL_VERIFYHOST, 2L);
  curl_easy_setopt(handle, CURLOPT_NOPROGRESS, 0L);
  curl_easy_setopt(handle, CURLOPT_XFERINFOFUNCTION, progress);

  const CURLcode result = curl_easy_perform(handle);
  status = 0;
  curl_easy_getinfo(handle, CURLINFO_RESPONSE_CODE, &status);
  curl_slist_free_all(headers);
  curl_easy_cleanup(handle);

  if (result != CURLE_OK) {
    if (!g_shutdown.load(std::memory_order_relaxed)) {
      log_line("[OpenXMB] steamgriddb: request failed: %s (%s)",
               curl_easy_strerror(result), url.c_str());
    }
    return false;
  }
  if (status != 200) {
    log_line("[OpenXMB] steamgriddb: HTTP %ld for %s", status, url.c_str());
    return false;
  }
  out.swap(buffer.bytes);
  return true;
}

std::string url_encode(const char* text) {
  static constexpr char kHex[] = "0123456789ABCDEF";
  std::string encoded;
  for (const unsigned char* cursor =
           reinterpret_cast<const unsigned char*>(text);
       cursor != nullptr && *cursor != '\0'; ++cursor) {
    const unsigned char value = *cursor;
    if ((value >= 'a' && value <= 'z') || (value >= 'A' && value <= 'Z') ||
        (value >= '0' && value <= '9') || value == '-' || value == '_' ||
        value == '.' || value == '~') {
      encoded.push_back(static_cast<char>(value));
    } else {
      encoded.push_back('%');
      encoded.push_back(kHex[value >> 4]);
      encoded.push_back(kHex[value & 0x0F]);
    }
  }
  return encoded;
}

bool names_equal(const char* left, const char* right) {
  if (left == nullptr || right == nullptr) {
    return false;
  }
  while (*left != '\0' && *right != '\0') {
    unsigned char a = static_cast<unsigned char>(*left);
    unsigned char b = static_cast<unsigned char>(*right);
    if (a >= 'A' && a <= 'Z') {
      a = static_cast<unsigned char>(a - 'A' + 'a');
    }
    if (b >= 'A' && b <= 'Z') {
      b = static_cast<unsigned char>(b - 'A' + 'a');
    }
    if (a != b) {
      return false;
    }
    ++left;
    ++right;
  }
  return *left == '\0' && *right == '\0';
}

std::uint64_t find_game_id(const char* title) {
  const std::string url =
      std::string(kApiBase) + "/search/autocomplete/" + url_encode(title);
  std::string body;
  long status = 0;
  if (!http_get(url, g_key, true, body, status, kMaxJsonBytes)) {
    return 0;
  }

  json_error_t error{};
  json_t* root = json_loads(body.c_str(), 0, &error);
  if (root == nullptr) {
    log_line("[OpenXMB] steamgriddb: invalid search JSON at line %d: %s",
             error.line, error.text);
    return 0;
  }

  std::uint64_t result = 0;
  json_t* success = json_object_get(root, "success");
  json_t* data = json_object_get(root, "data");
  if (!json_is_true(success) || !json_is_array(data)) {
    log_line("[OpenXMB] steamgriddb: search response has no data");
  } else {
    const std::size_t count = json_array_size(data);
    for (std::size_t index = 0; index < count; ++index) {
      json_t* item = json_array_get(data, index);
      if (!json_is_object(item)) {
        continue;
      }
      json_t* id_value = json_object_get(item, "id");
      if (!json_is_integer(id_value)) {
        continue;
      }
      const auto id =
          static_cast<std::uint64_t>(json_integer_value(id_value));
      if (result == 0) {
        result = id;
      }
      json_t* name_value = json_object_get(item, "name");
      if (json_is_string(name_value) &&
          names_equal(json_string_value(name_value), title)) {
        result = id;
        break;
      }
    }
  }

  json_decref(root);
  if (result == 0) {
    log_line("[OpenXMB] steamgriddb: no game match for \"%s\"", title);
  } else {
    log_line("[OpenXMB] steamgriddb: \"%s\" -> game id %llu", title,
             static_cast<unsigned long long>(result));
  }
  return result;
}

const char* image_extension(const std::string& url) {
  std::string path = url;
  const std::size_t query = path.find('?');
  if (query != std::string::npos) {
    path.resize(query);
  }
  const std::size_t dot = path.rfind('.');
  if (dot == std::string::npos) {
    return nullptr;
  }
  std::string extension = path.substr(dot);
  for (char& character : extension) {
    character = static_cast<char>(
        std::tolower(static_cast<unsigned char>(character)));
  }
  if (extension == ".png") {
    return ".png";
  }
  if (extension == ".jpg" || extension == ".jpeg") {
    return ".jpg";
  }
  return nullptr;
}

std::string find_hero_url(std::uint64_t game_id) {
  const std::string url = std::string(kApiBase) + "/heroes/game/" +
                          std::to_string(game_id);
  std::string body;
  long status = 0;
  if (!http_get(url, g_key, true, body, status, kMaxJsonBytes)) {
    return {};
  }

  json_error_t error{};
  json_t* root = json_loads(body.c_str(), 0, &error);
  if (root == nullptr) {
    log_line("[OpenXMB] steamgriddb: invalid hero JSON at line %d: %s",
             error.line, error.text);
    return {};
  }

  std::string first_any;
  std::string first_png;
  json_t* success = json_object_get(root, "success");
  json_t* data = json_object_get(root, "data");
  if (json_is_true(success) && json_is_array(data)) {
    const std::size_t count = json_array_size(data);
    for (std::size_t index = 0; index < count; ++index) {
      json_t* item = json_array_get(data, index);
      if (!json_is_object(item)) {
        continue;
      }
      json_t* url_value = json_object_get(item, "url");
      if (!json_is_string(url_value)) {
        continue;
      }
      const char* value = json_string_value(url_value);
      const char* extension = image_extension(value);
      if (extension == nullptr) {
        continue;
      }
      if (first_any.empty()) {
        first_any = value;
      }
      if (first_png.empty() && std::strcmp(extension, ".png") == 0) {
        first_png = value;
      }
    }
  }

  json_decref(root);
  if (!first_png.empty()) {
    return first_png;
  }
  return first_any;
}

bool download_image(const std::string& url, const std::string& final_path,
                    const std::string& temp_path) {
  std::string body;
  long status = 0;
  if (!http_get(url, nullptr, false, body, status, kMaxImageBytes)) {
    return false;
  }
  if (body.empty()) {
    log_line("[OpenXMB] steamgriddb: empty image response");
    return false;
  }

  FILE* file = std::fopen(temp_path.c_str(), "wb");
  if (file == nullptr) {
    log_line("[OpenXMB] steamgriddb: cannot write %s", temp_path.c_str());
    return false;
  }
  const std::size_t written =
      std::fwrite(body.data(), 1, body.size(), file);
  const bool closed = std::fclose(file) == 0;
  if (!closed || written != body.size()) {
    std::remove(temp_path.c_str());
    log_line("[OpenXMB] steamgriddb: short write for %s", temp_path.c_str());
    return false;
  }

  std::remove(final_path.c_str());
  if (std::rename(temp_path.c_str(), final_path.c_str()) != 0) {
    std::remove(temp_path.c_str());
    log_line("[OpenXMB] steamgriddb: cannot rename %s", temp_path.c_str());
    return false;
  }
  return true;
}

void fetch_artwork(const request& pending) {
  if (g_shutdown.load(std::memory_order_relaxed)) {
    return;
  }
  if (was_attempted(pending.application_id) ||
      steamgriddb_cache_miss(pending.application_id)) {
    return;
  }
  char existing[512] = {};
  if (resolve_steamgriddb_art(pending.application_id, existing,
                              sizeof(existing))) {
    return;
  }

  const std::uint64_t game_id = find_game_id(pending.title);
  if (g_shutdown.load(std::memory_order_relaxed)) {
    return;
  }
  if (game_id == 0) {
    mark_no_match(pending.application_id);
    remember_attempt(pending.application_id);
    return;
  }

  const std::string hero_url = find_hero_url(game_id);
  if (g_shutdown.load(std::memory_order_relaxed)) {
    return;
  }
  if (hero_url.empty()) {
    log_line("[OpenXMB] steamgriddb: game id %llu has no PNG/JPEG hero",
             static_cast<unsigned long long>(game_id));
    mark_no_match(pending.application_id);
    remember_attempt(pending.application_id);
    return;
  }

  const char* extension = image_extension(hero_url);
  if (extension == nullptr) {
    mark_no_match(pending.application_id);
    remember_attempt(pending.application_id);
    return;
  }

  const std::string final_path = cache_path(pending.application_id, extension);
  const std::string temp_path = cache_path(pending.application_id, ".tmp");
  if (!download_image(hero_url, final_path, temp_path)) {
    // Do not write a miss marker: a temporary network failure should be
    // retried the next time the user highlights this title.
    return;
  }

  log_line("[OpenXMB] steamgriddb: %016llx -> %s",
           static_cast<unsigned long long>(pending.application_id),
           final_path.c_str());
  remember_attempt(pending.application_id);

  {
    std::lock_guard<std::mutex> lock(g_ready_mutex);
    g_ready_id = pending.application_id;
    std::snprintf(g_ready_path, sizeof(g_ready_path), "%s",
                  final_path.c_str());
  }
}

void worker_main() {
  for (;;) {
    request pending{};
    {
      std::unique_lock<std::mutex> lock(g_mutex);
      g_condition.wait(lock, [] {
        return g_shutdown.load(std::memory_order_relaxed) || g_has_pending;
      });
      if (g_shutdown.load(std::memory_order_relaxed)) {
        break;
      }
      pending = g_pending;
      g_has_pending = false;
      g_inflight = pending.application_id;
    }

    if (pending.application_id ==
        g_wanted.load(std::memory_order_relaxed)) {
      fetch_artwork(pending);
    }

    {
      std::lock_guard<std::mutex> lock(g_mutex);
      g_inflight = 0;
    }
  }
}

void release_services() {
  if (g_ssl_owned) {
    sslExit();
    g_ssl_owned = false;
  }
  g_ssl_ready = false;
  if (g_socket_owned) {
    socketExit();
    g_socket_owned = false;
  }
  g_socket_ready = false;
}

}  // namespace

void steamgriddb_initialize(const char* api_key) {
  if (g_started) {
    return;
  }

  g_key_present = api_key != nullptr && api_key[0] != '\0';
  std::memset(g_key, 0, sizeof(g_key));
  if (g_key_present) {
    std::snprintf(g_key, sizeof(g_key), "%s", api_key);
  }
  if (!g_key_present) {
    log_line("[OpenXMB] steamgriddb: disabled (no steamgriddb_key in config)");
    return;
  }

  ensure_directories();

  const Result socket_result = socketInitializeDefault();
  g_socket_ready =
      R_SUCCEEDED(socket_result) ||
      socket_result == MAKERESULT(Module_Libnx, LibnxError_AlreadyInitialized);
  g_socket_owned = R_SUCCEEDED(socket_result);
  if (!g_socket_ready) {
    log_line("[OpenXMB] steamgriddb: socketInitializeDefault failed: 0x%08x",
             socket_result);
    return;
  }

  const Result ssl_result = sslInitialize(3);
  g_ssl_ready =
      R_SUCCEEDED(ssl_result) ||
      ssl_result == MAKERESULT(Module_Libnx, LibnxError_AlreadyInitialized);
  g_ssl_owned = R_SUCCEEDED(ssl_result);
  if (!g_ssl_ready) {
    log_line("[OpenXMB] steamgriddb: sslInitialize failed: 0x%08x", ssl_result);
    release_services();
    return;
  }

  const CURLcode curl_result = curl_global_init(CURL_GLOBAL_DEFAULT);
  if (curl_result != CURLE_OK) {
    log_line("[OpenXMB] steamgriddb: curl_global_init failed: %s",
             curl_easy_strerror(curl_result));
    release_services();
    return;
  }

  g_shutdown.store(false);
  g_wanted.store(0);
  g_has_pending = false;
  g_inflight = 0;
  g_attempted_count = 0;
  {
    std::lock_guard<std::mutex> lock(g_ready_mutex);
    g_ready_id = 0;
    g_ready_path[0] = '\0';
  }

  g_worker = std::thread(worker_main);
  g_started = true;
  log_line("[OpenXMB] steamgriddb: enabled, cache %s", kArtDir);
}

void steamgriddb_shutdown() {
  if (!g_started) {
    return;
  }

  g_shutdown.store(true);
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_has_pending = false;
  }
  g_condition.notify_all();
  if (g_worker.joinable()) {
    g_worker.join();
  }
  g_started = false;

  curl_global_cleanup();
  release_services();

  g_key_present = false;
  std::memset(g_key, 0, sizeof(g_key));
  log_line("[OpenXMB] steamgriddb: stopped");
}

void steamgriddb_request(std::uint64_t application_id,
                         const char* title_name) {
  if (!g_started || !g_key_present || application_id == 0 ||
      title_name == nullptr || title_name[0] == '\0') {
    return;
  }

  char existing[512] = {};
  if (resolve_steamgriddb_art(application_id, existing, sizeof(existing)) ||
      steamgriddb_cache_miss(application_id)) {
    return;
  }

  g_wanted.store(application_id);
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_inflight == application_id ||
        (g_has_pending && g_pending.application_id == application_id)) {
      return;
    }
    g_pending.application_id = application_id;
    std::snprintf(g_pending.title, sizeof(g_pending.title), "%s", title_name);
    g_has_pending = true;
  }
  g_condition.notify_one();
}

bool steamgriddb_take_ready(std::uint64_t& application_id, char* out,
                            std::size_t size) {
  if (out == nullptr || size == 0) {
    return false;
  }
  std::lock_guard<std::mutex> lock(g_ready_mutex);
  if (g_ready_id == 0) {
    return false;
  }
  application_id = g_ready_id;
  std::snprintf(out, size, "%s", g_ready_path);
  g_ready_id = 0;
  return true;
}

}  // namespace openxmb::switch_port
