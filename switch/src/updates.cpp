#include "updates.hpp"

#include "install.hpp"
#include "log.hpp"

extern "C" {
#include <libavutil/mem.h>
#include <libavutil/sha.h>
}

#include <curl/curl.h>
#include <jansson.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <new>
#include <string_view>
#include <thread>
#include <utility>

namespace xmb {
namespace {

constexpr const char* kRepository = XMB_REPOSITORY;
constexpr std::size_t kMaxAnswer = 1U << 20;
constexpr std::uint64_t kMaxProgram = 256U << 20;

std::string text_of(const json_t* object, const char* key) {
  const char* value = json_string_value(json_object_get(object, key));
  return value != nullptr ? value : "";
}

// Markdown without its signs, as much of it as a window holds.
std::string plain_notes(const std::string& text) {
  std::string out;
  bool start = true;
  int blank = 0;
  for (const char c : text) {
    if (c == '\r' || c == '*' || c == '`') continue;
    if (c == '\n') {
      start = true;
      if (++blank <= 1 && !out.empty()) out += '\n';
      continue;
    }
    if (start && (c == '#' || c == ' ' || c == '-')) continue;
    start = false;
    blank = 0;
    out += c;
  }
  constexpr int kLines = 8;
  constexpr int kLetters = 54;  // of a line, about
  int line = 1, letters = 0;
  std::size_t end = 0;
  for (; end < out.size(); ++end) {
    const bool next = out[end] == '\n';
    if (!next && (static_cast<unsigned char>(out[end]) & 0xC0) == 0x80) continue;  // the rest of a letter
    if (!next && ++letters <= kLetters) continue;
    letters = next ? 0 : 1;
    if (++line > kLines) break;
  }
  if (end < out.size()) {
    out.resize(end);
    out += "…";
  }
  while (!out.empty() && out.back() == '\n') out.pop_back();
  return out;
}

}  // namespace

UpdateStatus read_release(const std::string& json, const std::string& repository, const std::string& current) {
  UpdateStatus out;
  out.state = UpdateStatus::State::failed;
  const std::unique_ptr<json_t, decltype(&json_decref)> root(json_loadb(json.data(), json.size(), 0, nullptr),
                                                             json_decref);
  std::string version = text_of(root.get(), "tag_name");
  if (version.starts_with('v') || version.starts_with('V')) version.erase(0, 1);
  // It becomes part of a file name.
  const bool good = !version.empty() && version.size() <= 12 &&
                    std::all_of(version.begin(), version.end(), [](char c) { return (c >= '0' && c <= '9') || c == '.'; });
  if (!good) return out;
  out.version = version;
  out.state = UpdateStatus::State::newest;
  if (!home::newer_version(version, current)) return out;
  const json_t* assets = json_object_get(root.get(), "assets");
  const std::string place = "https://github.com/" + repository + "/releases/download/";
  for (std::size_t i = 0; i < json_array_size(assets); ++i) {
    const json_t* asset = json_array_get(assets, i);
    const std::string name = text_of(asset, "name");
    const std::string url = text_of(asset, "browser_download_url");
    const json_int_t size = json_integer_value(json_object_get(asset, "size"));
    if (!name.starts_with("SwitchXMB") || !name.ends_with(".nro") || !url.starts_with(place)) continue;
    if (size <= 0 || static_cast<std::uint64_t>(size) > kMaxProgram) continue;
    out.url = url;
    out.size = static_cast<std::uint64_t>(size);
    out.digest = text_of(asset, "digest");
    out.notes = plain_notes(text_of(root.get(), "body"));
    out.state = UpdateStatus::State::found;
    return out;
  }
  return out;  // a release without the program yet
}

struct Updater::Impl {
  mutable std::mutex mutex;
  UpdateStatus now;
  std::atomic<int> percent{0};
  std::atomic<bool> halt{false};
  std::atomic<bool> busy{false};
  std::thread thread;

  struct Sink {
    std::string* text = nullptr;
    std::FILE* file = nullptr;
    AVSHA* sha = nullptr;
    std::uint64_t size = 0;
    std::uint64_t limit = 0;
  };
  static std::size_t receive(char* data, std::size_t size, std::size_t count, void* opaque) {
    auto& sink = *static_cast<Sink*>(opaque);
    const std::size_t bytes = size * count;
    if (sink.size + bytes > sink.limit) return 0;
    sink.size += bytes;
    if (sink.text != nullptr) sink.text->append(data, bytes);
    if (sink.file == nullptr) return bytes;
    av_sha_update(sink.sha, reinterpret_cast<const std::uint8_t*>(data), bytes);
    return std::fwrite(data, 1, bytes, sink.file);
  }
  static int progress(void* opaque, curl_off_t total, curl_off_t done, curl_off_t, curl_off_t) {
    auto& self = *static_cast<Impl*>(opaque);
    if (total > 0) self.percent = static_cast<int>(done * 100 / total);
    return self.halt ? 1 : 0;
  }

  // The HTTP status, 0 = no answer.
  long get(const std::string& url, Sink& sink) {
    CURL* handle = curl_easy_init();
    if (handle == nullptr) return 0;
    curl_easy_setopt(handle, CURLOPT_URL, url.c_str());
    curl_easy_setopt(handle, CURLOPT_WRITEFUNCTION, receive);
    curl_easy_setopt(handle, CURLOPT_WRITEDATA, &sink);
    curl_easy_setopt(handle, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(handle, CURLOPT_MAXREDIRS, 4L);
    curl_easy_setopt(handle, CURLOPT_FAILONERROR, 1L);
#if LIBCURL_VERSION_NUM >= 0x075500
    curl_easy_setopt(handle, CURLOPT_PROTOCOLS_STR, "https");
    curl_easy_setopt(handle, CURLOPT_REDIR_PROTOCOLS_STR, "https");
#else
    curl_easy_setopt(handle, CURLOPT_PROTOCOLS, CURLPROTO_HTTPS);
    curl_easy_setopt(handle, CURLOPT_REDIR_PROTOCOLS, CURLPROTO_HTTPS);
#endif
    curl_easy_setopt(handle, CURLOPT_CONNECTTIMEOUT, 8L);
    curl_easy_setopt(handle, CURLOPT_LOW_SPEED_LIMIT, 200L);
    curl_easy_setopt(handle, CURLOPT_LOW_SPEED_TIME, 20L);
    curl_easy_setopt(handle, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(handle, CURLOPT_USERAGENT, "SwitchXMB/" XMB_VERSION);
    curl_easy_setopt(handle, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(handle, CURLOPT_XFERINFOFUNCTION, progress);
    curl_easy_setopt(handle, CURLOPT_XFERINFODATA, this);
    const CURLcode result = curl_easy_perform(handle);
    long status = 0;
    curl_easy_getinfo(handle, CURLINFO_RESPONSE_CODE, &status);
    curl_easy_cleanup(handle);
    if (result != CURLE_OK) log_line("[update] %s, HTTP %ld", curl_easy_strerror(result), status);
    return result == CURLE_OK || status >= 400 ? status : 0;
  }

  void set(UpdateStatus next) {
    const std::lock_guard lock(mutex);
    now = std::move(next);
  }
  void set(UpdateStatus::State state) {
    const std::lock_guard lock(mutex);
    now.state = state;
  }

  void do_check() {
    std::string answer;
    Sink sink;
    sink.text = &answer;
    sink.limit = kMaxAnswer;
    const long status = get(std::string("https://api.github.com/repos/") + kRepository + "/releases/latest", sink);
    UpdateStatus next;
    next.state = UpdateStatus::State::failed;
    if (status == 200) next = read_release(answer, kRepository, XMB_VERSION);
    if (status == 404) next.state = UpdateStatus::State::newest;  // nothing has been released
    log_line("[update] HTTP %ld, latest release %s", status, next.version.empty() ? "unknown" : next.version.c_str());
    set(std::move(next));
  }

  bool download(const UpdateStatus& what, const std::string& path) {
    const std::string temp = path + ".part";
    std::FILE* file = std::fopen(temp.c_str(), "wb");
    if (file == nullptr) return false;
    const std::unique_ptr<AVSHA, decltype(&av_free)> sha(av_sha_alloc(), av_free);
    bool good = sha != nullptr && av_sha_init(sha.get(), 256) == 0;
    Sink sink;
    sink.file = file;
    sink.sha = sha.get();
    sink.limit = what.size;
    good = good && get(what.url, sink) == 200 && sink.size == what.size;
    good = std::fclose(file) == 0 && good;
    if (good && what.digest.starts_with("sha256:")) {
      std::uint8_t sum[32];
      av_sha_final(sha.get(), sum);
      std::string text = "sha256:";
      char two[3];
      for (const std::uint8_t byte : sum) {
        std::snprintf(two, sizeof(two), "%02x", byte);
        text += two;
      }
      good = text == what.digest;
      if (!good) log_line("[update] the checksum is wrong");
    }
    if (good) {
      std::remove(path.c_str());
      good = std::rename(temp.c_str(), path.c_str()) == 0;
    }
    if (!good) std::remove(temp.c_str());
    log_line("[update] %s: %s", path.c_str(), good ? "downloaded" : "not downloaded");
    return good;
  }

  template <typename Work>
  void begin(Work work, std::function<void()> prepare) {
    if (thread.joinable()) thread.join();
    halt = false;
    busy = true;
    percent = 0;
    thread = std::thread([this, work = std::move(work), prepare = std::move(prepare)] {
      if (prepare) prepare();
      try {
        work();
      } catch (const std::bad_alloc&) {
        set(UpdateStatus::State::failed);
      }
      busy = false;
    });
  }
};

Updater::Updater() : impl_(std::make_unique<Impl>()) {}
Updater::~Updater() { stop(); }

void Updater::check(std::function<void()> prepare) {
  if (impl_->busy) return;
  impl_->set(UpdateStatus::State::asking);
  impl_->begin([this] { impl_->do_check(); }, std::move(prepare));
}

void Updater::fetch(const std::string& path, std::function<void()> prepare) {
  if (impl_->busy) return;
  const UpdateStatus what = status();
  if (what.url.empty()) return;
  impl_->set(UpdateStatus::State::loading);
  impl_->begin([this, what, path] {
    const bool good = impl_->download(what, path);
    impl_->set(good ? UpdateStatus::State::ready : impl_->halt ? UpdateStatus::State::found : UpdateStatus::State::broken);
  }, std::move(prepare));
}

void Updater::cancel() { impl_->halt = true; }

void Updater::stop() {
  cancel();
  if (impl_->thread.joinable()) impl_->thread.join();
}

UpdateStatus Updater::status() const {
  const std::lock_guard lock(impl_->mutex);
  UpdateStatus out = impl_->now;
  out.percent = impl_->percent;
  return out;
}

}  // namespace xmb
