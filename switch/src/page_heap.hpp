#pragma once
// Large blocks of memory in whole pages.
//
// newlib keeps everything in one heap. Pictures of a megabyte and strings of
// twenty bytes end up side by side there, and after an hour 50 MB can be free
// without one place for a picture. This heap gives out whole pages from the end
// of the memory downwards and joins neighbours as soon as they are free; the
// small allocations keep growing upwards from the start. Knows nothing about
// the console: memory_switch.cpp puts it behind malloc(), the tests use it on
// an ordinary array.

#include <cstddef>
#include <cstdint>

namespace xmb {

class PageHeap {
 public:
  static constexpr std::size_t kPage = 4096;
  static constexpr std::size_t kMostPages = (512u << 20) / kPage;

  // [start, end) may be used from its end. The last `reserve` bytes are only
  // given to allocations that must not fail.
  void open(std::uintptr_t start, std::uintptr_t end, std::size_t reserve) {
    end &= ~(kPage - 1);
    start = (start + kPage - 1) & ~(kPage - 1);
    if (end <= start) return;
    if (end - start > kMostPages * kPage) start = end - kMostPages * kPage;
    base_ = start;
    pages_ = static_cast<std::uint32_t>((end - start) / kPage);
    low_ = pages_;
    used_ = 0;
    reserve_ = 0;
    if (reserve / kPage < pages_) {
      low_ = pages_ - static_cast<std::uint32_t>(reserve / kPage);
      reserve_ = static_cast<std::uint32_t>(reserve / kPage);
      if (reserve_ > 0) mark(low_, reserve_, false);
    }
  }

  [[nodiscard]] bool opened() const { return pages_ != 0; }
  [[nodiscard]] bool owns(const void* pointer) const {
    const auto at = reinterpret_cast<std::uintptr_t>(pointer);
    return at >= base_ + std::uintptr_t{low_} * kPage && at < base_ + std::uintptr_t{pages_} * kPage;
  }
  // Where the large blocks begin: the small ones may grow up to here.
  [[nodiscard]] std::uintptr_t low() const { return base_ + std::uintptr_t{low_} * kPage; }

  // `floor`: how far the small allocations have grown. nullptr when there is no
  // place. `must`: may take the reserve.
  void* take(std::size_t size, std::size_t alignment, std::uintptr_t floor, bool must) {
    if (pages_ == 0 || size == 0 || size > std::size_t{pages_} * kPage) return nullptr;
    const auto want = static_cast<std::uint32_t>((size + kPage - 1) / kPage);
    const std::uint32_t step = alignment > kPage ? static_cast<std::uint32_t>(alignment / kPage) : 1;
    const std::uint32_t common = pages_ - reserve_;
    // The smallest place that fits; of equal ones the last.
    std::uint32_t best = kNone, best_size = kNone, best_at = 0;
    const auto look = [&](std::uint32_t from, std::uint32_t to) {
      for (std::uint32_t at = from; at < to; at += length(at)) {
        if (in_use(at)) continue;
        const std::uint32_t here = aligned(at, step);
        if (here - at + want > length(at) || length(at) > best_size) continue;
        best = at;
        best_size = length(at);
        best_at = here;
      }
    };
    look(low_, common);
    if (best == kNone) {
      if (void* const out = grow(want, step, floor)) return out;
      if (must) look(common, pages_);  // the last resort
    }
    if (best == kNone) return nullptr;
    const std::uint32_t whole = length(best);
    if (best_at > best) mark(best, best_at - best, false);
    mark(best_at, want, true);
    const std::uint32_t rest = whole - (best_at - best) - want;
    if (rest > 0) mark(best_at + want, rest, false);
    used_ += want;
    return address(best_at);
  }

  void give_back(void* pointer) {
    std::uint32_t at = index(pointer);
    std::uint32_t count = length(at);
    if (!in_use(at)) return;  // freed twice: the place is free already
    used_ -= count;
    const std::uint32_t common = pages_ - reserve_;
    const std::uint32_t after = at + count;
    if (after < pages_ && after != common && !in_use(after)) count += length(after);
    if (at > low_ && at != common && !in_use(at - 1)) {
      const std::uint32_t before = length(at - 1);
      at -= before;
      count += before;
    }
    if (at == low_ && at < common) {  // back to the space in the middle
      low_ = at + count;
      return;
    }
    mark(at, count, false);
  }

  [[nodiscard]] std::size_t size_of(const void* pointer) const { return std::size_t{length(index(pointer))} * kPage; }

  // Shortens or lengthens a block where it lies. False: it has to move.
  bool resize(void* pointer, std::size_t size) {
    const std::uint32_t at = index(pointer);
    const std::uint32_t had = length(at);
    const auto want = static_cast<std::uint32_t>((size + kPage - 1) / kPage);
    if (want == 0) return false;
    if (want == had) return true;
    const std::uint32_t common = pages_ - reserve_;
    if (want < had) {
      mark(at, want, true);
      mark(at + want, had - want, true);  // freed like a block of its own
      give_back(address(at + want));
      return true;
    }
    const std::uint32_t next = at + had;
    if (at >= common || next >= common || in_use(next) || had + length(next) < want) return false;
    const std::uint32_t rest = had + length(next) - want;
    mark(at, want, true);
    if (rest > 0) mark(at + want, rest, false);
    used_ += want - had;
    return true;
  }

  struct Sum {
    std::size_t free = 0;     // between the blocks, without the reserve
    std::size_t largest = 0;  // one piece of it
    std::size_t used = 0;
    bool reserve_touched = false;
  };
  [[nodiscard]] Sum sum() const {
    Sum out;
    out.used = std::size_t{used_} * kPage;
    const std::uint32_t common = pages_ - reserve_;
    for (std::uint32_t at = low_; at < pages_; at += length(at)) {
      const std::size_t bytes = std::size_t{length(at)} * kPage;
      if (at >= common) {
        out.reserve_touched = out.reserve_touched || in_use(at);
      } else if (!in_use(at)) {
        out.free += bytes;
        out.largest = bytes > out.largest ? bytes : out.largest;
      }
    }
    return out;
  }

  template <typename See>
  void each_used(See see) const {
    for (std::uint32_t at = low_; at < pages_; at += length(at)) {
      if (in_use(at)) see(address(at), std::size_t{length(at)} * kPage);
    }
  }

 private:
  static constexpr std::uint32_t kNone = 0xFFFFFFFFu;
  static constexpr std::uint32_t kUsed = 0x80000000u;

  // Takes from the space in the middle.
  void* grow(std::uint32_t want, std::uint32_t step, std::uintptr_t floor) {
    const std::uint32_t lowest =
        floor <= base_ ? 0 : static_cast<std::uint32_t>((floor - base_ + kPage - 1) / kPage);
    if (low_ < want) return nullptr;
    const std::uintptr_t unit = std::uintptr_t{step} * kPage;
    const std::uintptr_t place = (base_ + std::uintptr_t{low_ - want} * kPage) & ~(unit - 1);
    if (place < base_) return nullptr;
    const auto at = static_cast<std::uint32_t>((place - base_) / kPage);
    if (at < lowest) return nullptr;
    const std::uint32_t old = low_;
    low_ = at;
    mark(at, want, true);
    if (at + want < old) mark(at + want, old - at - want, false);
    used_ += want;
    return address(at);
  }

  // The first and the last page of every piece know its length.
  void mark(std::uint32_t at, std::uint32_t count, bool used) {
    map_[at] = map_[at + count - 1] = count | (used ? kUsed : 0u);
  }
  [[nodiscard]] std::uint32_t length(std::uint32_t at) const { return map_[at] & ~kUsed; }
  [[nodiscard]] bool in_use(std::uint32_t at) const { return (map_[at] & kUsed) != 0; }
  [[nodiscard]] std::uint32_t index(const void* pointer) const {
    return static_cast<std::uint32_t>((reinterpret_cast<std::uintptr_t>(pointer) - base_) / kPage);
  }
  [[nodiscard]] void* address(std::uint32_t at) const {
    return reinterpret_cast<void*>(base_ + std::uintptr_t{at} * kPage);
  }
  [[nodiscard]] std::uint32_t aligned(std::uint32_t at, std::uint32_t step) const {
    const std::uintptr_t unit = std::uintptr_t{step} * kPage;
    const std::uintptr_t place = (base_ + std::uintptr_t{at} * kPage + unit - 1) & ~(unit - 1);
    return static_cast<std::uint32_t>((place - base_) / kPage);
  }

  std::uintptr_t base_ = 0;
  std::uint32_t pages_ = 0;
  std::uint32_t low_ = 0;
  std::uint32_t used_ = 0;
  std::uint32_t reserve_ = 0;
  std::uint32_t map_[kMostPages]{};
};

}  // namespace xmb
