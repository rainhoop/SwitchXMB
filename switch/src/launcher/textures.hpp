#pragma once
// Included by launcher.cpp after `import xmb.render`.
//
// Textures by path. Pictures are decoded on a worker thread and uploaded a few
// per frame, so neither a large library nor a grid of themes waits for them.

#include "image_texture.hpp"
#include "launcher/video.hpp"

#include <algorithm>
#include <condition_variable>
#include <cstdint>
#include <mutex>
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
    renderer_->destroy_texture(found->second.texture);
    entries_.erase(found);
  }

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
    }
    for (Done& item : ready) {
      const auto found = entries_.find(item.path);
      if (found == entries_.end()) continue;
      Entry& entry = found->second;
      entry.loading = false;
      entry.failed = item.pixels.rgba.empty() ||
                     !renderer_->create_texture(item.pixels.width, item.pixels.height,
                                                item.pixels.rgba.data(), entry.texture);
    }
    std::size_t pictures = 0;
    for (auto& [path, entry] : entries_) {
      if (entry.texture.valid()) entry.fade = std::min(1.0f, entry.fade + dt * 6.0f);
      if (!path.starts_with("romfs:/")) ++pictures;
    }
    if (pictures > kMaxPictures) {
      std::erase_if(entries_, [&](auto& item) {
        Entry& entry = item.second;
        if (item.first.starts_with("romfs:/") || entry.loading ||
            entry.used + 240 > frame_) {
          return false;
        }
        renderer_->destroy_texture(entry.texture);
        return true;
      });
    }
  }

  [[nodiscard]] bool busy() const {
    return std::any_of(entries_.begin(), entries_.end(),
                       [](const auto& item) { return item.second.loading; });
  }

 private:
  static constexpr std::size_t kMaxPictures = 160;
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
        wake_.wait(lock, [this] { return stop_ || !queue_.empty(); });
        if (stop_) return;
        // Newest first: what the user is looking at now matters most.
        job = std::move(queue_.back());
        queue_.pop_back();
      }
      Done done{job.path, {}};
      if (job.path.ends_with(kFull)) job.path.resize(job.path.size() - kFull.size());
      const std::string kind = job.path.substr(job.path.rfind('.') + 1);
      const bool film = kind == "mp4" || kind == "webm" || kind == "mkv";
      if (film ? video_still(job.path, done.pixels) : load_image_pixels(job.path.c_str(), done.pixels)) {
        shrink(done.pixels, job.max_size);
      } else {
        done.pixels = {};
      }
      const std::lock_guard lock(mutex_);
      done_.push_back(std::move(done));
    }
  }

  xmb::render::renderer* renderer_ = nullptr;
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
