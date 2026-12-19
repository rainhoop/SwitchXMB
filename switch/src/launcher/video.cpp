#include "launcher/video.hpp"

#include "launcher/media_source.hpp"
#include "log.hpp"

extern "C" {
#include <libavutil/imgutils.h>
}

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <new>
#include <thread>
#include <utility>

namespace xmb {
struct VideoPlayer::Impl {
  std::string path;
  std::thread thread;
  std::atomic<bool> stop{false};
  std::atomic<bool> failed{false};
  std::atomic<bool> paused{false};
  std::atomic<bool> ended{false};
  std::atomic<double> position{0.0};
  std::atomic<double> duration{0.0};
  bool loop = true;
  double seek_to = -1.0;  // under `mutex`; < 0 = nowhere
  std::mutex mutex;
  std::condition_variable wake;
  Frame ready;
  bool fresh = false;

  // Sound: one second of interleaved stereo in a ring. `round` counts the
  // repeats and jumps of the film; sound of an earlier round is thrown away, and the
  // ring is only played while pictures run (`rolling`).
  static constexpr std::size_t kRing = kSampleRate * 2;
  std::thread sound_thread;
  std::mutex sound_mutex;
  std::condition_variable sound_wake;
  std::vector<std::int16_t> ring = std::vector<std::int16_t>(kRing);
  std::size_t ring_at = 0;
  std::size_t ring_size = 0;
  int round = 0;
  double round_from = 0.0;  // the second of the film it starts at
  bool rolling = false;
  std::atomic<bool> sound{false};
  std::atomic<float> volume{0.0f};
  float volume_now = 0.0f;  // audio thread only

  void roll(bool on) {
    const std::lock_guard lock(sound_mutex);
    rolling = on;
  }

  void next_round(double from) {
    {
      const std::lock_guard lock(sound_mutex);
      ++round;
      round_from = from;
      ring_size = 0;
      rolling = false;
    }
    sound_wake.notify_all();
  }

  // Waits for room; false when the film stopped or started over.
  bool push(const std::int16_t* data, std::size_t count, int mine) {
    while (count > 0) {
      std::unique_lock lock(sound_mutex);
      sound_wake.wait(lock, [&] { return stop || round != mine || ring_size < kRing; });
      if (stop || round != mine) return false;
      const std::size_t at = (ring_at + ring_size) % kRing;
      const std::size_t part = std::min({count, kRing - ring_size, kRing - at});
      std::copy_n(data, part, ring.begin() + static_cast<std::ptrdiff_t>(at));
      ring_size += part;
      data += part;
      count -= part;
    }
    return true;
  }

  void run_sound(const std::string& film) {
    MediaSource source;
    std::string file = film.substr(0, film.rfind('.')) + ".m4a";
    const char* problem = source.open(file.c_str(), AVMEDIA_TYPE_AUDIO);
    if (problem != nullptr) {
      MediaSource own;
      std::swap(source.file, own.file);
      std::swap(source.io, own.io);
      std::swap(source.format, own.format);
      std::swap(source.codec, own.codec);
      file = film;
      problem = source.open(file.c_str(), AVMEDIA_TYPE_AUDIO);
    }
    if (problem != nullptr) {
      log_line("[video] %s: silent (%s)", film.c_str(), problem);
      return;
    }
    StereoConverter convert;
    if (!convert.open(*source.codec, kSampleRate)) {
      log_line("[video] %s: sound format not supported", file.c_str());
      return;
    }
    log_line("[video] %s: sound %s %d Hz", file.c_str(),
             avcodec_get_name(source.codec->codec_id), source.codec->sample_rate);
    sound = true;
    std::vector<std::int16_t> work;
    int mine = 0;
    double skip_to = 0.0;
    bool finished = false;
    while (!stop) {
      {
        std::unique_lock lock(sound_mutex);
        if (finished) sound_wake.wait(lock, [&] { return stop || round != mine; });
        if (round != mine) {
          mine = round;
          skip_to = round_from;
          finished = false;
          lock.unlock();
          if (!source.seek(skip_to)) break;
          continue;
        }
      }
      if (stop) break;
      if (av_read_frame(source.format, source.packet) < 0) {
        finished = true;
        continue;
      }
      if (source.packet->stream_index == source.stream) {
        avcodec_send_packet(source.codec, source.packet);
        while (avcodec_receive_frame(source.codec, source.frame) >= 0) {
          const int made = convert.run(*source.frame, work);
          if (made <= 0) continue;
          std::size_t first = 0;
          if (skip_to > 0.0 && source.frame->best_effort_timestamp != AV_NOPTS_VALUE) {
            const double time =
                static_cast<double>(source.frame->best_effort_timestamp) * source.unit() - source.start();
            const double early = (skip_to - time) * kSampleRate;
            if (early >= made) continue;
            first = early > 0.0 ? static_cast<std::size_t>(early) : 0;
          }
          skip_to = 0.0;
          if (!push(work.data() + first * 2, (static_cast<std::size_t>(made) - first) * 2, mine)) break;
        }
      }
      av_packet_unref(source.packet);
    }
  }

  // Waits while the film is paused; `origin` moves by that time. False = the
  // film was stopped or sent elsewhere.
  bool hold(std::chrono::steady_clock::time_point& origin) {
    if (!paused) return true;
    const auto since = std::chrono::steady_clock::now();
    roll(false);
    std::unique_lock lock(mutex);
    wake.wait(lock, [this] { return stop || !paused || seek_to >= 0.0; });
    const bool resumed = !stop && seek_to < 0.0;
    lock.unlock();
    origin += std::chrono::steady_clock::now() - since;
    if (resumed) roll(true);
    return resumed;
  }

  void run(const std::string& file) {
    using clock = std::chrono::steady_clock;
    MediaSource source;
    if (const char* problem = source.open(file.c_str(), AVMEDIA_TYPE_VIDEO)) {
      log_line("[video] %s: %s", file.c_str(), problem);
      failed = true;
      return;
    }
    log_line("[video] %s: %dx%d %s", file.c_str(), source.codec->width, source.codec->height,
             avcodec_get_name(source.codec->codec_id));
    const double unit = source.unit();
    const double start = source.start();
    duration = source.duration();
    clock::time_point origin = clock::now();
    double first = -1.0;
    int shown = 0;
    bool rolled = false;  // this round
    double skip_to = 0.0;
    Frame work;
    while (!stop) {
      {
        std::unique_lock lock(mutex);
        if (ended) wake.wait(lock, [this] { return stop || seek_to >= 0.0; });
        if (stop) break;
        if (seek_to >= 0.0) {
          skip_to = std::exchange(seek_to, -1.0);
          ended = false;
          lock.unlock();
          if (!source.seek(skip_to)) skip_to = 0.0;
          first = -1.0;
          rolled = false;
          next_round(skip_to);
          continue;
        }
      }
      const int got = av_read_frame(source.format, source.packet);
      const bool end = got < 0;
      if (!end && source.packet->stream_index != source.stream) {
        av_packet_unref(source.packet);
        continue;
      }
      const int sent = avcodec_send_packet(source.codec, end ? nullptr : source.packet);
      av_packet_unref(source.packet);
      if (sent < 0 && sent != AVERROR_EOF && sent != AVERROR_INVALIDDATA) break;
      while (!stop && avcodec_receive_frame(source.codec, source.frame) >= 0) {
        const AVFrame& picture = *source.frame;
        if (picture.format != AV_PIX_FMT_YUV420P && picture.format != AV_PIX_FMT_YUVJ420P) {
          log_line("[video] %s: only 8-bit 4:2:0 video is supported", file.c_str());
          failed = true;
          return;
        }
        const double at = static_cast<double>(picture.best_effort_timestamp) * unit;
        if (skip_to > 0.0 && at - start < skip_to - 0.02 && !end) continue;
        if (first < 0.0) {
          skip_to = 0.0;
          first = at;
          origin = clock::now();
        }
        const auto due = origin + std::chrono::duration_cast<clock::duration>(
                                      std::chrono::duration<double>(at - first));
        const auto now = clock::now();
        if (now > due + std::chrono::milliseconds(400)) {
          origin += now - due;  // too slow to keep up: continue, do not race
        } else if (now > due + std::chrono::milliseconds(70)) {
          continue;             // a little late: skip this picture
        }
        work.width = picture.width;
        work.height = picture.height;
        for (std::size_t i = 0; i < 3; ++i) {
          const int w = i == 0 ? picture.width : (picture.width + 1) / 2;
          const int h = i == 0 ? picture.height : (picture.height + 1) / 2;
          work.planes[i].resize(static_cast<std::size_t>(w) * static_cast<std::size_t>(h));
          av_image_copy_plane(work.planes[i].data(), w, picture.data[i], picture.linesize[i], w, h);
        }
        std::unique_lock lock(mutex);
        if (wake.wait_until(lock, due, [this] { return stop || seek_to >= 0.0; })) break;
        std::swap(ready, work);
        fresh = true;
        position = at - start;
        lock.unlock();
        ++shown;
        if (!rolled && !paused) roll(true);
        rolled = true;
        if (!hold(origin)) break;
      }
      if (end) {
        if (shown == 0) {
          failed = true;
          return;
        }
        {
          const std::lock_guard lock(mutex);
          if (stop || seek_to >= 0.0) continue;
        }
        if (!loop) {
          ended = true;
          continue;
        }
        if (!source.seek(0.0)) break;
        first = -1.0;
        rolled = false;
        next_round(0.0);
      }
    }
  }
};

VideoPlayer::VideoPlayer() : impl_(std::make_unique<Impl>()) { av_log_set_level(AV_LOG_QUIET); }
VideoPlayer::~VideoPlayer() { stop(); }

void VideoPlayer::play(const std::string& path, std::function<void()> prepare,
                       bool loop) {
  if (path == impl_->path) return;
  stop();
  if (path.empty()) return;
  impl_->path = path;
  impl_->stop = false;
  impl_->failed = false;
  impl_->loop = loop;
  impl_->sound_thread = std::thread([this, path, prepare] {
    if (prepare) prepare();
    try {
      impl_->run_sound(path);
    } catch (const std::bad_alloc&) {  // a film without sound
    }
  });
  impl_->thread = std::thread([this, path, prepare = std::move(prepare)] {
    if (prepare) prepare();
    try {
      impl_->run(path);
    } catch (const std::bad_alloc&) {
      impl_->failed = true;
    }
  });
}

void VideoPlayer::stop() {
  {
    const std::scoped_lock lock(impl_->mutex, impl_->sound_mutex);
    impl_->stop = true;
    impl_->rolling = false;
  }
  impl_->wake.notify_all();
  impl_->sound_wake.notify_all();
  if (impl_->thread.joinable()) impl_->thread.join();
  if (impl_->sound_thread.joinable()) impl_->sound_thread.join();
  {
    const std::lock_guard lock(impl_->sound_mutex);
    impl_->ring_at = impl_->ring_size = 0;
    impl_->round = 0;
    impl_->round_from = 0.0;
    impl_->rolling = false;
  }
  impl_->sound = false;
  impl_->volume = 0.0f;
  impl_->path.clear();
  impl_->fresh = false;
  impl_->seek_to = -1.0;
  impl_->paused = impl_->ended = false;
  impl_->position = impl_->duration = 0.0;
}

void VideoPlayer::pause(bool on) {
  {
    const std::lock_guard lock(impl_->mutex);
    impl_->paused = on;
  }
  impl_->wake.notify_all();
}
void VideoPlayer::seek(double seconds) {
  {
    const std::lock_guard lock(impl_->mutex);
    const double length = impl_->duration;
    impl_->seek_to = std::max(0.0, length > 0.0 ? std::min(seconds, length - 0.3) : seconds);
    impl_->position = impl_->seek_to;
  }
  impl_->wake.notify_all();
}
bool VideoPlayer::paused() const { return impl_->paused; }
bool VideoPlayer::ended() const { return impl_->ended; }
double VideoPlayer::position() const { return impl_->position; }
double VideoPlayer::duration() const { return impl_->duration; }

const std::string& VideoPlayer::path() const { return impl_->path; }
bool VideoPlayer::failed() const { return impl_->failed; }

bool VideoPlayer::has_sound() const { return impl_->sound; }
void VideoPlayer::set_volume(float volume) { impl_->volume = volume; }

void VideoPlayer::mix(std::int16_t* out, std::size_t frames) {
  Impl& d = *impl_;
  {
    const std::lock_guard lock(d.sound_mutex);
    const float target = d.volume;
    if (!d.rolling) {
      d.volume_now = 0.0f;
      return;
    }
    const std::size_t count = std::min(frames, d.ring_size / 2);
    for (std::size_t i = 0; i < count; ++i) {
      d.volume_now += std::clamp(target - d.volume_now, -0.00012f, 0.00005f);
      for (std::size_t side = 0; side < 2; ++side) {
        const float sample = static_cast<float>(out[i * 2 + side]) +
                             d.volume_now * static_cast<float>(d.ring[(d.ring_at + side) % Impl::kRing]);
        out[i * 2 + side] = static_cast<std::int16_t>(std::clamp(sample, -32768.0f, 32767.0f));
      }
      d.ring_at = (d.ring_at + 2) % Impl::kRing;
    }
    d.ring_size -= count * 2;
  }
  d.sound_wake.notify_all();
}

bool VideoPlayer::take(Frame& out) {
  const std::unique_lock lock(impl_->mutex, std::try_to_lock);
  if (!lock.owns_lock() || !impl_->fresh) return false;
  std::swap(out, impl_->ready);
  impl_->fresh = false;
  return true;
}

bool video_still(const std::string& path, ImagePixels& out) {
  MediaSource source;
  if (source.open(path.c_str(), AVMEDIA_TYPE_VIDEO) != nullptr) return false;
  while (av_read_frame(source.format, source.packet) >= 0) {
    if (source.packet->stream_index == source.stream) avcodec_send_packet(source.codec, source.packet);
    av_packet_unref(source.packet);
    if (avcodec_receive_frame(source.codec, source.frame) < 0) continue;
    const AVFrame& picture = *source.frame;
    if (picture.format != AV_PIX_FMT_YUV420P && picture.format != AV_PIX_FMT_YUVJ420P) return false;
    const int step = std::max(1, picture.width / 640);  // a tile needs no more
    out.width = picture.width / step;
    out.height = picture.height / step;
    out.rgba.resize(static_cast<std::size_t>(out.width) * static_cast<std::size_t>(out.height) * 4);
    std::uint8_t* to = out.rgba.data();
    for (int y = 0; y < out.height; ++y) {
      const std::uint8_t* luma = picture.data[0] + y * step * picture.linesize[0];
      const std::uint8_t* cb = picture.data[1] + y * step / 2 * picture.linesize[1];
      const std::uint8_t* cr = picture.data[2] + y * step / 2 * picture.linesize[2];
      for (int x = 0; x < out.width; ++x) {  // BT.709, limited range
        const int l = (luma[x * step] - 16) * 298;
        const int u = cb[x * step / 2] - 128;
        const int v = cr[x * step / 2] - 128;
        const auto byte = [](int value) {
          return static_cast<std::uint8_t>(std::clamp((value + 128) >> 8, 0, 255));
        };
        *to++ = byte(l + 459 * v);
        *to++ = byte(l - 55 * u - 136 * v);
        *to++ = byte(l + 541 * u);
        *to++ = 255;
      }
    }
    return true;
  }
  return false;
}

}  // namespace xmb
