#pragma once
// One open media file for video.cpp, audio.cpp and music.cpp.

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/hwcontext.h>
#include <libswresample/swresample.h>
}

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <vector>

namespace xmb {

// Plain stdio underneath: FFmpeg would read "sdmc:" as a network protocol.
struct MediaFile {
  std::FILE* file = nullptr;
  const std::atomic<bool>* halt = nullptr;  // set: the rest of the file is not wanted any more
};
inline int media_read(void* opaque, std::uint8_t* buffer, int size) {
  const auto& from = *static_cast<const MediaFile*>(opaque);
  if (from.halt != nullptr && *from.halt) return AVERROR_EXIT;
  const std::size_t count = std::fread(buffer, 1, static_cast<std::size_t>(size), from.file);
  return count > 0 ? static_cast<int>(count) : AVERROR_EOF;
}

inline std::int64_t media_seek(void* opaque, std::int64_t offset, int whence) {
  std::FILE* file = static_cast<const MediaFile*>(opaque)->file;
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
struct MediaSource {
  MediaFile file;  // set `file.halt` before open
  AVIOContext* io = nullptr;
  AVFormatContext* format = nullptr;
  AVCodecContext* codec = nullptr;
  AVBufferRef* chip = nullptr;  // the video decoder of the console
  AVPacket* packet = av_packet_alloc();
  AVFrame* frame = av_frame_alloc();
  int stream = -1;
  bool quick = false;  // set before open: H.264 whose header says enough is not decoded to learn more

  MediaSource() = default;
  MediaSource(const MediaSource&) = delete;
  MediaSource& operator=(const MediaSource&) = delete;
  ~MediaSource() {
    av_frame_free(&frame);
    av_packet_free(&packet);
    avcodec_free_context(&codec);
    av_buffer_unref(&chip);
    avformat_close_input(&format);
    if (io != nullptr) av_freep(&io->buffer);
    avio_context_free(&io);
    if (file.file != nullptr) std::fclose(file.file);
  }

  // Reads the container only. `probe` limits how much is read to guess what
  // the headers do not say, 0 = FFmpeg's own limit.
  const char* open_file(const char* path, std::int64_t probe = 0) {
    file.file = std::fopen(path, "rb");
    if (file.file == nullptr) return "cannot open";
    constexpr int kBuffer = 64 * 1024;
    auto* buffer = static_cast<std::uint8_t*>(av_malloc(kBuffer));
    io = avio_alloc_context(buffer, kBuffer, 0, &file, media_read, nullptr, media_seek);
    format = avformat_alloc_context();
    if (io == nullptr || format == nullptr) return "out of memory";
    format->pb = io;
    if (probe > 0) format->probesize = probe;
    if (avformat_open_input(&format, nullptr, nullptr, nullptr) < 0) return "unknown format";
    if (quick && described()) return nullptr;
    if (avformat_find_stream_info(format, nullptr) < 0) return "no stream info";
    return nullptr;
  }

  // An MP4 with H.264: the size and the settings of the decoder are in the header.
  [[nodiscard]] bool described() const {
    const int at = av_find_best_stream(format, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (at < 0) return false;
    const AVCodecParameters& film = *format->streams[at]->codecpar;
    return film.codec_id == AV_CODEC_ID_H264 && film.width > 0 && film.height > 0 && film.extradata_size > 6 && film.extradata[0] == 1;
  }

  // `with_chip` asks the video decoder of the console first; `chip` says whether it took the film.
  const char* open(const char* path, AVMediaType type, bool with_chip = false, bool one_picture = false) {
    if (const char* problem = open_file(path)) return problem;
    const AVCodec* decoder = nullptr;
    stream = av_find_best_stream(format, type, -1, -1, &decoder, 0);
    if (stream < 0 || decoder == nullptr) return "no stream this build can decode";
    codec = avcodec_alloc_context3(decoder);
    if (codec == nullptr ||
        avcodec_parameters_to_context(codec, format->streams[stream]->codecpar) < 0) {
      return "bad stream";
    }
    codec->pkt_timebase = format->streams[stream]->time_base;
    if (codec->framerate.num == 0) codec->framerate = format->streams[stream]->avg_frame_rate;
#ifdef __SWITCH__
    if (with_chip && av_hwdevice_ctx_create(&chip, AV_HWDEVICE_TYPE_NVTEGRA, nullptr, nullptr, 0) >= 0) {
      codec->hw_device_ctx = av_buffer_ref(chip);
      codec->get_format = [](AVCodecContext* self, const AVPixelFormat* offered) {
        for (const AVPixelFormat* one = offered; *one != AV_PIX_FMT_NONE; ++one) {
          if (*one == AV_PIX_FMT_NVTEGRA) return *one;
        }
        return avcodec_default_get_format(self, offered);
      };
    }
#else
    (void)with_chip;
#endif
    const int pixels = codec->width * codec->height;
    if (type == AVMEDIA_TYPE_VIDEO && pixels > 1920 * 1088 && chip == nullptr && !one_picture) return "larger than 1920x1080";
    if (pixels > 2560 * 1440) return "larger than 2560x1440";
    codec->thread_count = 1;  // one core for the film, the others for the menu
    codec->skip_loop_filter = codec->height > 540 ? AVDISCARD_NONREF : AVDISCARD_DEFAULT;
    if (avcodec_open2(codec, decoder, nullptr) < 0) return "decoder refused the file";
    return nullptr;
  }

  [[nodiscard]] double unit() const { return av_q2d(format->streams[stream]->time_base); }
  [[nodiscard]] double start() const {
    const std::int64_t at = format->streams[stream]->start_time;
    return at == AV_NOPTS_VALUE ? 0.0 : static_cast<double>(at) * unit();
  }
  [[nodiscard]] double duration() const {
    if (format->duration > 0) return static_cast<double>(format->duration) / AV_TIME_BASE;
    const std::int64_t own = stream >= 0 ? format->streams[stream]->duration : 0;
    return own > 0 ? static_cast<double>(own) * unit() : 0.0;
  }
  // To the last key frame before `seconds` of the file.
  bool seek(double seconds) {
    avcodec_flush_buffers(codec);
    const auto at = static_cast<std::int64_t>((seconds + start()) / unit());
    return av_seek_frame(format, stream, seconds <= 0.0 ? 0 : at, AVSEEK_FLAG_BACKWARD) >= 0;
  }
};

// Any sound -> 16-bit stereo of one rate.
class StereoConverter {
 public:
  StereoConverter() = default;
  StereoConverter(const StereoConverter&) = delete;
  StereoConverter& operator=(const StereoConverter&) = delete;
  ~StereoConverter() { swr_free(&convert_); }

  bool open(const AVCodecContext& codec, int rate) {
    const AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
    return swr_alloc_set_opts2(&convert_, &stereo, AV_SAMPLE_FMT_S16, rate, &codec.ch_layout,
                               codec.sample_fmt, codec.sample_rate, 0, nullptr) >= 0 &&
           swr_init(convert_) >= 0;
  }
  // Returns how many samples per side `out` holds.
  int run(const AVFrame& frame, std::vector<std::int16_t>& out) {
    const int room = swr_get_out_samples(convert_, frame.nb_samples);
    if (room <= 0) return 0;
    out.resize(static_cast<std::size_t>(room) * 2);
    auto* to = reinterpret_cast<std::uint8_t*>(out.data());
    return swr_convert(convert_, &to, room, const_cast<const std::uint8_t**>(frame.extended_data),
                       frame.nb_samples);
  }

 private:
  SwrContext* convert_ = nullptr;
};

}  // namespace xmb
