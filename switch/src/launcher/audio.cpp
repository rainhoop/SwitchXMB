#include "launcher/audio.hpp"

#include "launcher/media_source.hpp"
#include "log.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <new>
#include <thread>
#include <utility>
#include <vector>

namespace xmb {

struct AudioPlayer::Impl {
  static constexpr std::size_t kRing = kSampleRate * 2 * 2;  // two seconds
  std::string path;
  std::thread thread;
  std::atomic<bool> stop{false};
  std::atomic<bool> failed{false};
  std::atomic<bool> paused{false};
  std::atomic<double> duration{0.0};
  std::atomic<float> volume{1.0f};
  std::atomic<float> level{0.0f};

  mutable std::mutex mutex;
  std::condition_variable wake;
  std::vector<std::int16_t> ring = std::vector<std::int16_t>(kRing);
  std::size_t at = 0;
  std::size_t size = 0;
  int round = 0;            // counts the seeks; sound of an earlier round is dropped
  double from = 0.0;        // where this round starts
  std::uint64_t heard = 0;  // samples per side since then
  bool drained = false;     // everything is decoded
  float gain = 0.0f;        // follows the volume without clicks

  bool push(const std::int16_t* data, std::size_t count, int mine) {
    while (count > 0) {
      std::unique_lock lock(mutex);
      wake.wait(lock, [&] { return stop || round != mine || size < kRing; });
      if (stop || round != mine) return false;
      const std::size_t to = (at + size) % kRing;
      const std::size_t part = std::min({count, kRing - size, kRing - to});
      std::copy_n(data, part, ring.begin() + static_cast<std::ptrdiff_t>(to));
      size += part;
      data += part;
      count -= part;
    }
    return true;
  }

  void run(const std::string& file) {
    MediaSource source;
    StereoConverter convert;
    const char* problem = source.open(file.c_str(), AVMEDIA_TYPE_AUDIO);
    if (problem == nullptr && !convert.open(*source.codec, kSampleRate)) problem = "sound format not supported";
    if (problem != nullptr) {
      log_line("[music] %s: %s", file.c_str(), problem);
      failed = true;
      return;
    }
    duration = source.duration();
    log_line("[music] %s: %s %d Hz", file.c_str(), avcodec_get_name(source.codec->codec_id),
             source.codec->sample_rate);
    const bool counted = source.codec->codec_id == AV_CODEC_ID_MP3;
    std::vector<std::int16_t> work;
    int mine = 0;
    double skip_to = 0.0;
    bool finished = false;
    bool any = false;
    const auto take_frames = [&] {
      while (avcodec_receive_frame(source.codec, source.frame) >= 0) {
        const int made = convert.run(*source.frame, work);
        if (made <= 0) continue;
        any = true;
        std::size_t first = 0;
        if (skip_to > 0.0 && source.frame->best_effort_timestamp != AV_NOPTS_VALUE) {
          const double time =
              static_cast<double>(source.frame->best_effort_timestamp) * source.unit() - source.start();
          const double early = (skip_to - time) * kSampleRate;
          if (early >= made) continue;
          first = early > 0.0 ? static_cast<std::size_t>(early) : 0;
        }
        skip_to = 0.0;
        if (!push(work.data() + first * 2, (static_cast<std::size_t>(made) - first) * 2, mine)) return;
      }
    };
    while (!stop) {
      {
        std::unique_lock lock(mutex);
        if (finished) wake.wait(lock, [&] { return stop || round != mine; });
        if (round != mine) {
          mine = round;
          skip_to = from;
          finished = false;
          lock.unlock();
          // MP3 only knows roughly where a moment lies, with a variable bit rate
          // many seconds off. Counting from the start is exact and takes a moment.
          if (!source.seek(counted ? 0.0 : skip_to)) skip_to = 0.0;
          continue;
        }
      }
      if (stop) break;
      if (av_read_frame(source.format, source.packet) < 0) {
        avcodec_send_packet(source.codec, nullptr);
        take_frames();
        finished = true;
        if (!any) failed = true;
        const std::lock_guard lock(mutex);
        if (round == mine) drained = true;
        continue;
      }
      const bool early = counted && skip_to > 0.0 && source.packet->pts != AV_NOPTS_VALUE &&
                         static_cast<double>(source.packet->pts) * source.unit() - source.start() + 0.5 < skip_to;
      if (source.packet->stream_index == source.stream && !early) {
        avcodec_send_packet(source.codec, source.packet);
        take_frames();
      }
      av_packet_unref(source.packet);
    }
  }
};

AudioPlayer::AudioPlayer() : impl_(std::make_unique<Impl>()) { av_log_set_level(AV_LOG_QUIET); }
AudioPlayer::~AudioPlayer() { stop(); }

void AudioPlayer::play(const std::string& path, std::function<void()> prepare) {
  stop();
  if (path.empty()) return;
  impl_->path = path;
  impl_->stop = false;
  impl_->thread = std::thread([this, path, prepare = std::move(prepare)] {
    if (prepare) prepare();
    try {
      impl_->run(path);
    } catch (const std::bad_alloc&) {
      impl_->failed = true;
    }
  });
}

void AudioPlayer::stop() {
  Impl& d = *impl_;
  {
    const std::lock_guard lock(d.mutex);
    d.stop = true;
    d.size = 0;
  }
  d.wake.notify_all();
  if (d.thread.joinable()) d.thread.join();
  const std::lock_guard lock(d.mutex);
  d.at = d.size = 0;
  d.round = 0;
  d.from = 0.0;
  d.heard = 0;
  d.drained = false;
  d.failed = false;
  d.paused = false;
  d.duration = 0.0;
  d.level = 0.0f;
  d.path.clear();
}

const std::string& AudioPlayer::path() const { return impl_->path; }
void AudioPlayer::pause(bool on) { impl_->paused = on; }
bool AudioPlayer::paused() const { return impl_->paused; }
double AudioPlayer::duration() const { return impl_->duration; }
float AudioPlayer::level() const { return impl_->level; }
bool AudioPlayer::failed() const { return impl_->failed; }
void AudioPlayer::set_volume(float volume) { impl_->volume = volume; }

void AudioPlayer::seek(double seconds) {
  Impl& d = *impl_;
  {
    const std::lock_guard lock(d.mutex);
    const double length = d.duration;
    d.from = std::max(0.0, length > 0.0 ? std::min(seconds, length - 0.5) : seconds);
    d.heard = 0;
    d.at = d.size = 0;
    d.drained = false;
    ++d.round;
  }
  d.wake.notify_all();
}

double AudioPlayer::position() const {
  const std::lock_guard lock(impl_->mutex);
  return impl_->from + static_cast<double>(impl_->heard) / kSampleRate;
}

bool AudioPlayer::ended() const {
  const std::lock_guard lock(impl_->mutex);
  return impl_->drained && impl_->size == 0;
}

void AudioPlayer::mix(std::int16_t* out, std::size_t frames) {
  Impl& d = *impl_;
  {
    const std::lock_guard lock(d.mutex);
    const float target = d.paused ? 0.0f : d.volume.load();
    float peak = 0.0f;
    if (!d.paused || d.gain > 0.0f) {
      const std::size_t count = std::min(frames, d.size / 2);
      for (std::size_t i = 0; i < count; ++i) {
        d.gain += std::clamp(target - d.gain, -0.00025f, 0.00025f);
        for (std::size_t side = 0; side < 2; ++side) {
          const float own = static_cast<float>(d.ring[d.at + side]);
          peak = std::max(peak, std::abs(own));
          const float sample = static_cast<float>(out[i * 2 + side]) + d.gain * own;
          out[i * 2 + side] = static_cast<std::int16_t>(std::clamp(sample, -32768.0f, 32767.0f));
        }
        d.at = (d.at + 2) % Impl::kRing;
      }
      d.size -= count * 2;
      d.heard += count;
    }
    d.level = std::max(peak / 32768.0f, d.level * 0.90f);
  }
  d.wake.notify_all();
}

}  // namespace xmb
