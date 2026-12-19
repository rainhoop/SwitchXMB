#pragma once

#include "launcher/p3t.hpp"
#include "log.hpp"

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <mutex>
#include <new>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace xmb {

// Reads the pictures of a moving background from the card, on its own thread:
// the one that is shown next waits in memory, the rest stays on the card.
class MovingReader {
 public:
  ~MovingReader() { stop(); }

  void start(std::string path, std::function<void()> prepare) {
    stop();
    thread_ = std::thread([this, path = std::move(path), prepare = std::move(prepare)] {
      prepare();
      bool ok = false;
      if (std::FILE* file = open_moving(path, picture_); file != nullptr) {
        try {
          ok = work(file);
        } catch (const std::bad_alloc&) {
          log_line("[theme] no memory for a picture of %s", path.c_str());
        }
        std::fclose(file);
      }
      ok_ = false;
      if (!ok) log_line("[theme] cannot read %s", path.c_str());
      done_ = true;
    });
  }

  void stop() {
    {
      const std::lock_guard lock(mutex_);
      stop_ = true;
    }
    wake_.notify_all();
    if (thread_.joinable()) thread_.join();
    stop_ = false;
    done_ = ok_ = false;
    picture_ = {};
    wanted_ = {0, 1};
    for (Slot& slot : slots_) slot = {};
  }

  [[nodiscard]] bool busy() const { return thread_.joinable() && !done_; }  // has not opened the file yet
  [[nodiscard]] bool ok() const { return ok_; }
  [[nodiscard]] const MovingPicture& picture() const { return picture_; }  // once ok()

  void want(int now, int next) {
    {
      const std::lock_guard lock(mutex_);
      if (wanted_[0] == now && wanted_[1] == next) return;
      wanted_ = {now, next};
    }
    wake_.notify_one();
  }

  // Calls `use` with the bytes when the picture is in memory.
  template <typename Use>
  bool with(int index, Use use) {
    const std::lock_guard lock(mutex_);
    for (const Slot& slot : slots_) {
      if (slot.index == index) return use(slot.data);
    }
    return false;
  }

 private:
  struct Slot {
    int index = -1;
    std::vector<std::uint8_t> data;
  };

  // Under mutex_: a wanted picture that is not here, -1 = none.
  [[nodiscard]] int missing() const {
    for (const int index : wanted_) {
      if (index < picture_.frames && slots_[0].index != index && slots_[1].index != index) return index;
    }
    return -1;
  }

  bool work(std::FILE* file) {
    while (true) {
      int index = -1;
      Slot* slot = nullptr;
      {
        std::unique_lock lock(mutex_);
        if (missing() < 0) {
          ok_ = true;
          done_ = true;
        }
        wake_.wait(lock, [this] { return stop_ || missing() >= 0; });
        if (stop_) return true;
        index = missing();
        for (Slot& one : slots_) {
          if (one.index < 0 || (one.index != wanted_[0] && one.index != wanted_[1])) slot = &one;
        }
        if (slot == nullptr) return false;  // cannot be: one of two is missing
        slot->index = -1;
      }
      if (!read_moving(file, picture_, index, slot->data)) return false;
      const std::lock_guard lock(mutex_);
      slot->index = index;
    }
  }

  std::thread thread_;
  std::mutex mutex_;
  std::condition_variable wake_;
  MovingPicture picture_;
  std::array<int, 2> wanted_{0, 1};
  std::array<Slot, 2> slots_;
  bool stop_ = false;
  std::atomic<bool> done_{false};
  std::atomic<bool> ok_{false};
};

}  // namespace xmb
