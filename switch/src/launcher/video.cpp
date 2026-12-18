#include "launcher/video.hpp"

#include "log.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/imgutils.h>
}

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>
#include <utility>

namespace xmb {
namespace {

// Plain stdio underneath: FFmpeg would read "sdmc:" as a network protocol.
int read_packet(void* file, std::uint8_t* buffer, int size) {
  const std::size_t count =
      std::fread(buffer, 1, static_cast<std::size_t>(size), static_cast<std::FILE*>(file));
  return count > 0 ? static_cast<int>(count) : AVERROR_EOF;
}

std::int64_t seek_file(void* opaque, std::int64_t offset, int whence) {
  auto* file = static_cast<std::FILE*>(opaque);
  if (whence == AVSEEK_SIZE) {
    const long at = std::ftell(file);
    std::fseek(file, 0, SEEK_END);
    const long size = std::ftell(file);
    std::fseek(file, at, SEEK_SET);
    return size;
  }
  if (std::fseek(file, static_cast<long>(offset), whence & 3) != 0) return -1;
  return std::ftell(file);
}

// Everything one open file needs, released in the right order.
struct Source {
  std::FILE* file = nullptr;
  AVIOContext* io = nullptr;
  AVFormatContext* format = nullptr;
  AVCodecContext* codec = nullptr;
  AVPacket* packet = av_packet_alloc();
  AVFrame* frame = av_frame_alloc();
  int stream = -1;

  Source() = default;
  Source(const Source&) = delete;
  Source& operator=(const Source&) = delete;
  ~Source() {
    av_frame_free(&frame);
    av_packet_free(&packet);
    avcodec_free_context(&codec);
    avformat_close_input(&format);
    if (io != nullptr) av_freep(&io->buffer);
    avio_context_free(&io);
    if (file != nullptr) std::fclose(file);
  }

  const char* open(const char* path) {
    file = std::fopen(path, "rb");
    if (file == nullptr) return "cannot open";
    constexpr int kBuffer = 64 * 1024;
    auto* buffer = static_cast<std::uint8_t*>(av_malloc(kBuffer));
    io = avio_alloc_context(buffer, kBuffer, 0, file, read_packet, nullptr, seek_file);
    format = avformat_alloc_context();
    if (io == nullptr || format == nullptr) return "out of memory";
    format->pb = io;
    if (avformat_open_input(&format, nullptr, nullptr, nullptr) < 0) return "unknown format";
    if (avformat_find_stream_info(format, nullptr) < 0) return "no stream info";
    const AVCodec* decoder = nullptr;
    stream = av_find_best_stream(format, AVMEDIA_TYPE_VIDEO, -1, -1, &decoder, 0);
    if (stream < 0 || decoder == nullptr) return "no video stream this build can decode";
    codec = avcodec_alloc_context3(decoder);
    if (codec == nullptr ||
        avcodec_parameters_to_context(codec, format->streams[stream]->codecpar) < 0) {
      return "bad stream";
    }
    if (codec->width > 1920 || codec->height > 1088) return "larger than 1920x1080";
    codec->thread_count = 1;  // one core for the film, the others for the menu
    codec->skip_loop_filter = codec->height > 540 ? AVDISCARD_NONREF : AVDISCARD_DEFAULT;
    if (avcodec_open2(codec, decoder, nullptr) < 0) return "decoder refused the file";
    return nullptr;
  }
};

}  // namespace

struct VideoPlayer::Impl {
  std::string path;
  std::thread thread;
  std::atomic<bool> stop{false};
  std::atomic<bool> failed{false};
  std::mutex mutex;
  std::condition_variable wake;
  Frame ready;
  bool fresh = false;

  void run(const std::string& file) {
    using clock = std::chrono::steady_clock;
    Source source;
    if (const char* problem = source.open(file.c_str())) {
      log_line("[video] %s: %s", file.c_str(), problem);
      failed = true;
      return;
    }
    log_line("[video] %s: %dx%d %s", file.c_str(), source.codec->width, source.codec->height,
             avcodec_get_name(source.codec->codec_id));
    const double unit = av_q2d(source.format->streams[source.stream]->time_base);
    clock::time_point origin = clock::now();
    double first = -1.0;
    int shown = 0;
    Frame work;
    while (!stop) {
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
        if (first < 0.0) {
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
        wake.wait_until(lock, due, [this] { return stop.load(); });
        std::swap(ready, work);
        fresh = true;
        ++shown;
      }
      if (end) {
        if (shown == 0) {
          failed = true;
          return;
        }
        avcodec_flush_buffers(source.codec);
        if (av_seek_frame(source.format, source.stream, 0, AVSEEK_FLAG_BACKWARD) < 0) break;
        first = -1.0;
      }
    }
  }
};

VideoPlayer::VideoPlayer() : impl_(std::make_unique<Impl>()) { av_log_set_level(AV_LOG_QUIET); }
VideoPlayer::~VideoPlayer() { stop(); }

void VideoPlayer::play(const std::string& path, std::function<void()> prepare) {
  if (path == impl_->path) return;
  stop();
  if (path.empty()) return;
  impl_->path = path;
  impl_->stop = false;
  impl_->failed = false;
  impl_->thread = std::thread([this, path, prepare = std::move(prepare)] {
    if (prepare) prepare();
    impl_->run(path);
  });
}

void VideoPlayer::stop() {
  {
    const std::lock_guard lock(impl_->mutex);
    impl_->stop = true;
  }
  impl_->wake.notify_all();
  if (impl_->thread.joinable()) impl_->thread.join();
  impl_->path.clear();
  impl_->fresh = false;
}

const std::string& VideoPlayer::path() const { return impl_->path; }
bool VideoPlayer::failed() const { return impl_->failed; }

bool VideoPlayer::take(Frame& out) {
  const std::unique_lock lock(impl_->mutex, std::try_to_lock);
  if (!lock.owns_lock() || !impl_->fresh) return false;
  std::swap(out, impl_->ready);
  impl_->fresh = false;
  return true;
}

}  // namespace xmb
