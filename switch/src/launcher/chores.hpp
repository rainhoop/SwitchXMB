#pragma once

// Work with the card that nobody waits for: one thread does it in order, so
// that a slow card never holds up a frame.

#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <new>
#include <thread>
#include <utility>

namespace xmb {

class Chores {
 public:
  Chores() = default;
  ~Chores() {
    {
      const std::lock_guard lock(mutex_);
      over_ = true;
    }
    wake_.notify_all();
    if (thread_.joinable()) thread_.join();  // what was asked for is still done
  }
  Chores(const Chores&) = delete;
  Chores& operator=(const Chores&) = delete;

  // `prepare` runs first on the new thread. Call before add().
  void set_prepare(std::function<void()> prepare) { prepare_ = std::move(prepare); }

  void add(std::function<void()> chore) {
    {
      const std::lock_guard lock(mutex_);
      waiting_.push_back(std::move(chore));
    }
    if (!thread_.joinable()) thread_ = std::thread([this] { run(); });
    wake_.notify_all();
  }
  [[nodiscard]] bool busy() {
    const std::lock_guard lock(mutex_);
    return working_ || !waiting_.empty();
  }
  void finish() {
    std::unique_lock lock(mutex_);
    done_.wait(lock, [this] { return !working_ && waiting_.empty(); });
  }

 private:
  void run() {
    if (prepare_) prepare_();
    std::unique_lock lock(mutex_);
    while (true) {
      wake_.wait(lock, [this] { return over_ || !waiting_.empty(); });
      if (waiting_.empty()) return;
      std::function<void()> chore = std::move(waiting_.front());
      waiting_.pop_front();
      working_ = true;
      lock.unlock();
      try {
        chore();
      } catch (const std::bad_alloc&) {  // the next one may fit
      }
      chore = nullptr;
      lock.lock();
      working_ = false;
      if (waiting_.empty()) done_.notify_all();
    }
  }

  std::function<void()> prepare_;
  std::mutex mutex_;
  std::condition_variable wake_, done_;
  std::deque<std::function<void()>> waiting_;
  bool working_ = false;
  bool over_ = false;
  std::thread thread_;
};

}  // namespace xmb
