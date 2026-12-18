#pragma once
// Included by launcher.cpp after `import xmb.render`.
//
// Textures by path. Pictures are decoded on a worker thread and uploaded a few
// per frame, so neither a large library nor a grid of themes waits for them.

#include "image_texture.hpp"
#include "launcher/video.hpp"
#include "log.hpp"

#include <algorithm>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <new>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace xmb {

class TextureStore {
 public:
  // After a path: the same picture once more, in its full size.
  static constexpr std::string_view kFull = "|full";

  struct Entry {
    xmb::render::texture texture;
    bool loading = false;
    bool failed = false;
    std::uint64_t used = 0;
    float fade = 0.0f;
  };

  void start(xmb::render::renderer& renderer, Platform& platform) {
    renderer_ = &renderer;
    platform_ = &platform;
    stop_ = false;
    worker_ = std::thread([this, &platform] {
      platform.prepare_worker();
      work();
    });
  }

  void stop() {
    {
      const std::lock_guard lock(mutex_);
      stop_ = true;
      queue_.clear();
    }
    wake_.notify_all();
    if (worker_.joinable()) worker_.join();
    if (renderer_ != nullptr) {
      for (auto& [path, entry] : entries_) renderer_->destroy_texture(entry.texture);
    }
    entries_.clear();
    done_.clear();
    bytes_ = waiting_ = 0;
  }

  // Returns the entry when its texture is ready, else nullptr (still loading or
  // missing). `max_size` > 0 shrinks large pictures while decoding.
  const Entry* get(const std::string& path, int max_size = 0) {
    if (path.empty() || renderer_ == nullptr) return nullptr;
    const auto found = entries_.find(path);
    if (found != entries_.end()) {
      found->second.used = frame_;
      return found->second.texture.valid() ? &found->second : nullptr;
    }
    Entry& entry = entries_[path];
    entry.used = frame_;
    entry.loading = true;
    {
      const std::lock_guard lock(mutex_);
      queue_.push_back({path, max_size});
    }
    wake_.notify_one();
    return nullptr;
  }

  [[nodiscard]] bool failed(const std::string& path) const {
    const auto found = entries_.find(path);
    return found != entries_.end() && found->second.failed;
  }

  // Drops a path so the next get() reads the file again.
  void forget(const std::string& path) {
    const auto found = entries_.find(path);
    if (found == entries_.end() || found->second.loading) return;
    bytes_ -= size_of(found->second);
    renderer_->destroy_texture(found->second.texture);
    entries_.erase(found);
  }

  // Memory of the pictures on the graphics side.
  [[nodiscard]] std::size_t bytes() const { return bytes_; }

  // Uploads finished pictures and evicts old ones. Call once per frame, before
  // any get() of that frame.
  void pump(float dt) {
    ++frame_;
    std::vector<Done> ready;
    {
      const std::lock_guard lock(mutex_);
      std::size_t count = 0;
      std::size_t bytes = 0;  // about one large picture per frame, or a few icons
      while (count < done_.size() && count < 6 && bytes < (1u << 20)) {
        bytes += done_[count].pixels.rgba.size();
        ready.push_back(std::move(done_[count++]));
      }
      done_.erase(done_.begin(), done_.begin() + static_cast<std::ptrdiff_t>(count));
      waiting_ -= bytes;
    }
    if (!ready.empty()) wake_.notify_one();
    for (Done& item : ready) {
      const auto found = entries_.find(item.path);
      if (found == entries_.end()) continue;
      Entry& entry = found->second;
      entry.loading = false;
      entry.failed = item.pixels.rgba.empty() ||
                     !renderer_->create_texture(item.pixels.width, item.pixels.height,
                                                item.pixels.rgba.data(), entry.texture);
      bytes_ += size_of(entry);
    }
    for (auto& [path, entry] : entries_) {
      if (entry.texture.valid()) entry.fade = std::min(1.0f, entry.fade + dt * 6.0f);
    }
    if (frame_ % 30 == 0) short_ = platform_->free_memory() < kKeepFree;
    make_room();
  }

  [[nodiscard]] bool busy() const {
    return std::any_of(entries_.begin(), entries_.end(),
                       [](const auto& item) { return item.second.loading; });
  }

 private:
  // The menu has about 190 MB for everything. One picture as large as the screen
  // takes 5 MB, at 1080p 11 MB.
  static constexpr std::size_t kMaxBytes = 72u << 20;
  static constexpr std::size_t kKeepFree = 48u << 20;
  static constexpr std::size_t kMaxWaiting = 24u << 20;  // decoded, not uploaded yet
  static constexpr std::size_t kMaxEntries = 600;

  static std::size_t size_of(const Entry& entry) {  // with its smaller copies
    return static_cast<std::size_t>(entry.texture.width()) * static_cast<std::size_t>(entry.texture.height()) * 16 / 3;
  }

  // Lets go of what was not on the screen for the longest time. The glyphs of
  // the menu itself stay.
  void make_room() {
    const std::uint64_t rest = short_ ? 2 : 30;
    for (int gone = 0; gone < 8; ++gone) {
      if (!short_ && bytes_ <= kMaxBytes && entries_.size() <= kMaxEntries) return;
      auto oldest = entries_.end();
      for (auto it = entries_.begin(); it != entries_.end(); ++it) {
        if (it->second.loading || it->second.used + rest > frame_ || it->first.starts_with("romfs:/icons/")) continue;
        if (oldest == entries_.end() || it->second.used < oldest->second.used) oldest = it;
      }
      if (oldest == entries_.end()) return;
      bytes_ -= size_of(oldest->second);
      renderer_->destroy_texture(oldest->second.texture);
      entries_.erase(oldest);
    }
  }

  struct Job {
    std::string path;
    int max_size = 0;
  };
  struct Done {
    std::string path;
    ImagePixels pixels;
  };

  static void shrink(ImagePixels& image, int max_size) {
    const int factor =
        max_size <= 0 ? 1 : std::max(image.width, image.height) / max_size;
    if (factor < 2) return;
    const int width = image.width / factor;
    const int height = image.height / factor;
    std::vector<std::uint8_t> out(static_cast<std::size_t>(width) * height * 4);
    for (int y = 0; y < height; ++y) {
      for (int x = 0; x < width; ++x) {
        for (int c = 0; c < 4; ++c) {
          unsigned sum = 0;
          for (int j = 0; j < factor; ++j) {
            const std::size_t row =
                static_cast<std::size_t>(y * factor + j) * image.width;
            for (int i = 0; i < factor; ++i) {
              sum += image.rgba[(row + x * factor + i) * 4 + c];
            }
          }
          out[(static_cast<std::size_t>(y) * width + x) * 4 + c] =
              static_cast<std::uint8_t>(sum / (factor * factor));
        }
      }
    }
    image.rgba = std::move(out);
    image.width = width;
    image.height = height;
  }

  void work() {
    while (true) {
      Job job;
      {
        std::unique_lock lock(mutex_);
        wake_.wait(lock, [this] { return stop_ || (!queue_.empty() && waiting_ < kMaxWaiting); });
        if (stop_) return;
        // Newest first: what the user is looking at now matters most.
        job = std::move(queue_.back());
        queue_.pop_back();
      }
      Done done{job.path, {}};
      if (job.path.ends_with(kFull)) job.path.resize(job.path.size() - kFull.size());
      const std::string kind = job.path.substr(job.path.rfind('.') + 1);
      const bool film = kind == "mp4" || kind == "webm" || kind == "mkv";
      try {
        if (film ? video_still(job.path, done.pixels) : load_image_pixels(job.path.c_str(), done.pixels, job.max_size)) {
          shrink(done.pixels, job.max_size);
        } else {
          done.pixels = {};
        }
      } catch (const std::bad_alloc&) {
        done.pixels = {};
        log_line("[xmb] no memory for %s", job.path.c_str());
      }
      const std::lock_guard lock(mutex_);
      waiting_ += done.pixels.rgba.size();
      done_.push_back(std::move(done));
    }
  }

  xmb::render::renderer* renderer_ = nullptr;
  Platform* platform_ = nullptr;
  std::size_t bytes_ = 0;
  std::size_t waiting_ = 0;  // under mutex_
  bool short_ = false;       // of memory
  std::unordered_map<std::string, Entry> entries_;
  std::uint64_t frame_ = 0;
  std::thread worker_;
  std::mutex mutex_;
  std::condition_variable wake_;
  std::vector<Job> queue_;
  std::vector<Done> done_;
  bool stop_ = false;
};

}  // namespace xmb
