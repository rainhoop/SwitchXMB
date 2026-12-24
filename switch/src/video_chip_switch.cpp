// A correction for the video chip in FFmpeg (the patch for Tegra, 7.1).
//
// ff_nvtegra_start_frame() hangs its notes on the picture, together with the
// function that frees them, and then asks for memory. Without memory it frees
// the notes and leaves them on the picture, which frees them once more when it
// goes: by then something else lies there. The linker sends the calls here
// (-wrap in CMakeLists.txt).
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavcodec/version.h>
#include <libavutil/buffer.h>
#include <libavutil/frame.h>
}

#include "log.hpp"

static_assert(LIBAVCODEC_VERSION_MAJOR == 61, "look at FrameDecodeData in libavcodec/decode.h again");

namespace {
// FrameDecodeData of libavcodec/decode.h, not a public header.
struct DecodeData {
  int (*post_process)(void*, AVFrame*);
  void* post_process_opaque;
  void (*post_process_opaque_free)(void*);
  void* notes;  // hwaccel_priv
  void (*free_notes)(void*);
};
static_assert(sizeof(DecodeData) == 40);
}  // namespace

extern "C" {
int __real_ff_nvtegra_start_frame(AVCodecContext* codec, AVFrame* picture, void* context);

int __wrap_ff_nvtegra_start_frame(AVCodecContext* codec, AVFrame* picture, void* context) {
  auto* const data = picture->private_ref != nullptr ? reinterpret_cast<DecodeData*>(picture->private_ref->data) : nullptr;
  const bool had_notes = data != nullptr && data->notes != nullptr;
  const int result = __real_ff_nvtegra_start_frame(codec, picture, context);
  if (result == AVERROR(ENOMEM) && data != nullptr && !had_notes && data->notes != nullptr) {
    data->notes = nullptr;
    data->free_notes = nullptr;
    log_line("[video] no memory for the next picture of the video chip");
  }
  return result;
}
}
