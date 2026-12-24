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
  // The same picture in exactly the size of the screen. Lists use a small copy
  // under the plain path, which must not end up as a background.
  static constexpr std::string_view kScreen = "|screen";

  struct Entry {
    xmb::render::texture texture;
    bool loading = false;
    bool failed = false;
    bool whole = false;      // a picture of the whole screen
    std::uint64_t used = 0;
    float fade = 0.0f;
    int max_size = 0;
    int refused = 0;         // times there was no memory for it
    std::uint64_t again = 0;  // the frame of the next attempt
  };

  void start(xmb::render::renderer& renderer, Platform& platform) {
    renderer_ = &renderer;
    platform_ = &platform;
    stop_ = false;
    set_aside();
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
      for (xmb::render::texture& one : spare_) renderer_->destroy_texture(one);
    }
    spare_.clear();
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
      Entry& known = found->second;
      known.used = frame_;
      if (known.texture.valid()) return &known;
      if (!known.loading && known.refused > 0 && frame_ >= known.again) {
        known.loading = true;
        order(path, known.max_size);
      }
      return nullptr;
    }
    Entry& entry = entries_[path];
    entry.used = frame_;
    entry.loading = true;
    entry.max_size = max_size;
    entry.whole = path.ends_with(kScreen);
    order(path, max_size);
    return nullptr;
  }

  // The background of the menu: while there is no memory for it, every other
  // picture waits and makes room.
  void first(const std::string& path) {
    if (path == first_) return;
    leaving_ = std::exchange(first_, path);
    const std::lock_guard lock(mutex_);
    first_job_ = path;
    hold_ = false;
  }

  // Sets the memory for backgrounds aside: later on it is in pieces that are too
  // small for a picture of the whole screen.
  void screen(int width, int height) {
    {
      const std::lock_guard lock(mutex_);
      if (screen_.width == width && screen_.height == height) return;
      screen_ = {width, height};
      if (canvas_here_) canvas_ = {};  // the old one goes first: both may not fit
    }
    for (auto it = entries_.begin(); it != entries_.end();) {  // of the old size
      if (!it->first.ends_with(kScreen) || it->second.loading) {
        ++it;
        continue;
      }
      bytes_ -= size_of(it->second);
      renderer_->destroy_texture(it->second.texture);
      it = entries_.erase(it);
    }
    if (renderer_ != nullptr) set_aside();
    const std::lock_guard lock(mutex_);
    if (!canvas_here_) return;
    try {
      canvas_.reserve(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u);
    } catch (const std::bad_alloc&) {  // the worker asks for it again with every background
      log_line("[xmb] no memory for backgrounds of %dx%d", width, height);
    }
  }

  // There was no memory for something: everything that is not on the screen goes.
  void let_go() { squeeze(false); }

  [[nodiscard]] bool failed(const std::string& path) const {
    const auto found = entries_.find(path);
    return found != entries_.end() && found->second.failed;
  }

  // The background was asked for and is not there (yet).
  [[nodiscard]] bool without_first() const {
    const auto found = entries_.find(first_);
    return found != entries_.end() && !found->second.texture.valid();
  }

  // Drops a path so the next get() reads the file again.
  void forget(const std::string& path) {
    drop(path);
    drop(path + std::string(kScreen));
  }
  void drop(const std::string& path) {
    const auto found = entries_.find(path);
    if (found == entries_.end() || found->second.loading) return;
    release(found->second);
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
    if (!leaving_.empty()) drop(std::exchange(leaving_, {}));
    bool all = false, some = false;
    for (Done& item : ready) {
      const auto found = entries_.find(item.path);
      if (found == entries_.end()) {
        take_canvas_back(item);
        continue;
      }
      Entry& entry = found->second;
      entry.loading = false;
      const bool read = !item.pixels.rgba.empty() && !platform_->refuses_picture(item.path);
      const bool filled =
          read && (item.canvas ? fill(item.pixels, item.path == first_, entry.texture)
                               : renderer_->create_texture(item.pixels.width, item.pixels.height,
                                                           item.pixels.rgba.data(), entry.texture));
      entry.failed = !filled;
      bytes_ += size_of(entry);
      if (!entry.failed) {
        entry.refused = 0;
      } else if (item.pixels.no_memory || !item.pixels.rgba.empty()) {
        ++entry.refused;
        entry.again = frame_ + (entry.refused <= 2 ? 20 : entry.refused <= kPatience ? 60 : 600);
        some = true;
        if (item.path == first_) {
          all = all || entry.refused > 1;
          log_line("[xmb] no memory for the background, attempt %d, %zu MB free", entry.refused,
                   platform_->free_memory() >> 20);
        }
      }
      take_canvas_back(item);
    }
    if (some) squeeze(all);
    {
      const auto found = entries_.find(first_);
      const std::lock_guard lock(mutex_);
      hold_ = found != entries_.end() && !found->second.texture.valid() && found->second.refused > 0 &&
              found->second.refused <= kPatience && found->second.used + 60 > frame_;
    }
    wake_.notify_one();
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
  // takes 4 MB, at 1080p 8 MB.
  static constexpr std::size_t kMaxBytes = 72u << 20;
  static constexpr std::size_t kKeepFree = 32u << 20;
  static constexpr std::size_t kMaxWaiting = 24u << 20;  // decoded, not uploaded yet
  static constexpr std::size_t kMaxEntries = 600;
  static constexpr int kPatience = 5;  // attempts the others wait for
  // Pictures of the whole screen kept ready: of the menu and of two games. On a
  // television they are twice as large.
  [[nodiscard]] std::size_t spares() const { return screen_.width > 1280 ? 2 : 3; }

  void set_aside() {
    for (xmb::render::texture& one : spare_) renderer_->destroy_texture(one);
    spare_.clear();
    while (spare_.size() < spares()) {
      xmb::render::texture one;
      if (!renderer_->create_picture(screen_.width, screen_.height, one)) return;
      spare_.push_back(std::move(one));
    }
  }

  // The texture of a background goes back to the others of its size.
  void release(Entry& entry) {
    bytes_ -= size_of(entry);
    if (entry.whole && entry.texture.valid() && spare_.size() < spares() && fits(entry.texture)) {
      spare_.push_back(std::move(entry.texture));
      entry.texture = {};
    } else {
      renderer_->destroy_texture(entry.texture);
    }
  }
  [[nodiscard]] bool fits(const xmb::render::texture& one) const {  // screen_ is only written by this thread
    return one.width() == screen_.width && one.height() == screen_.height;
  }

  // A background. When there is no texture left, that of the menu takes the one
  // that was not shown for the longest time.
  bool fill(const ImagePixels& pixels, bool menu, xmb::render::texture& out) {
    if (pixels.width != screen_.width || pixels.height != screen_.height) {  // the television was plugged in meanwhile
      return renderer_->create_texture(pixels.width, pixels.height, pixels.rgba.data(), out);
    }
    if (spare_.empty()) {
      xmb::render::texture one;
      if (renderer_->create_picture(pixels.width, pixels.height, one)) spare_.push_back(std::move(one));
    }
    if (spare_.empty() && menu) {
      auto oldest = entries_.end();
      for (auto it = entries_.begin(); it != entries_.end(); ++it) {
        if (!it->second.whole || !it->second.texture.valid() || !fits(it->second.texture)) continue;
        if (oldest == entries_.end() || it->second.used < oldest->second.used) oldest = it;
      }
      if (oldest == entries_.end()) return false;
      release(oldest->second);
      oldest->second.failed = true;  // read again when it is wanted
      oldest->second.refused = 1;
      oldest->second.again = frame_ + 30;
    }
    if (spare_.empty()) return false;
    if (!renderer_->fill_picture(spare_.back(), pixels.rgba.data())) return false;
    out = std::move(spare_.back());
    spare_.back() = {};
    spare_.pop_back();
    return true;
  }

  void order(const std::string& path, int max_size) {
    {
      const std::lock_guard lock(mutex_);
      queue_.push_back({path, max_size});
    }
    wake_.notify_one();
  }

  // Lets go of everything that is not on the screen, with `all` of that too:
  // small free places between the pictures become large ones.
  void squeeze(bool all) {
    for (auto it = entries_.begin(); it != entries_.end();) {
      const Entry& entry = it->second;
      const bool keep = !entry.texture.valid() || it->first == first_ || it->first.starts_with("romfs:/icons/") ||
                        (!all && entry.used + 2 > frame_);
      if (keep) {
        ++it;
        continue;
      }
      release(it->second);
      it = entries_.erase(it);
    }
  }

  static std::size_t size_of(const Entry& entry) {  // with its smaller copies, which a background does not have
    return static_cast<std::size_t>(entry.texture.width()) * static_cast<std::size_t>(entry.texture.height()) * 4 *
           (entry.whole ? 3 : 4) / 3;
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
      release(oldest->second);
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
    bool canvas = false;  // its pixels lie in the memory of canvas_
  };

  void take_canvas_back(Done& item) {
    if (!item.canvas) return;
    {
      const std::lock_guard lock(mutex_);
      canvas_ = std::move(item.pixels.rgba);
      canvas_.clear();
      canvas_here_ = true;
    }
    wake_.notify_one();
  }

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

  // Under mutex_: the background, else the newest, for that is what the user
  // is looking at now. -1 = nothing to do.
  [[nodiscard]] int pick() const {
    if (canvas_here_) {
      for (std::size_t i = 0; i < queue_.size(); ++i) {
        if (queue_[i].path == first_job_) return static_cast<int>(i);
      }
    }
    if (hold_) return -1;
    for (std::size_t i = queue_.size(); i-- > 0;) {
      if (canvas_here_ || !queue_[i].path.ends_with(kScreen)) return static_cast<int>(i);
    }
    return -1;
  }

  void work() {
    while (true) {
      Job job;
      ScreenSize screen;
      bool canvas = false;
      std::vector<std::uint8_t> memory;
      {
        std::unique_lock lock(mutex_);
        wake_.wait(lock, [this] { return stop_ || (waiting_ < kMaxWaiting && pick() >= 0); });
        if (stop_) return;
        const int at = pick();
        job = std::move(queue_[static_cast<std::size_t>(at)]);
        queue_.erase(queue_.begin() + at);
        screen = screen_;
        if (job.path.ends_with(kScreen)) canvas = std::exchange(canvas_here_, false);
        if (canvas) memory = std::move(canvas_);
      }
      Done done{job.path, {}, canvas};
      done.pixels.rgba = std::move(memory);
      if (job.path.ends_with(kFull)) job.path.resize(job.path.size() - kFull.size());
      if (job.path.ends_with(kScreen)) {
        job.path.resize(job.path.size() - kScreen.size());
      } else {
        screen = {};
      }
      const std::string kind = job.path.substr(job.path.rfind('.') + 1);
      const bool film = kind == "mp4" || kind == "webm" || kind == "mkv";
      try {
        if (film ? video_still(job.path, done.pixels) : load_image_pixels(job.path.c_str(), done.pixels, job.max_size, screen)) {
          if (!canvas) shrink(done.pixels, job.max_size);
        } else {
          done.pixels.rgba.clear();
        }
      } catch (const std::bad_alloc&) {
        done.pixels.rgba.clear();
        if (!canvas) done.pixels.rgba.shrink_to_fit();
        done.pixels.no_memory = true;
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
  std::string first_;        // the background, with kScreen
  std::string leaving_;      // the one before it
  std::string first_job_;    // = first_, under mutex_
  bool hold_ = false;        // under mutex_
  ScreenSize screen_;        // under mutex_
  std::vector<xmb::render::texture> spare_;  // of the size of the screen, empty
  std::vector<std::uint8_t> canvas_;         // the pixels of a background, under mutex_
  bool canvas_here_ = true;                  // nobody uses it, under mutex_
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
