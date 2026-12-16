#pragma once

#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>

#include <cstdint>

// GPU frame time through GL_EXT_disjoint_timer_query, split per render pass.
//
// The extension's entry points are not linked directly: they are resolved with
// SDL_GL_GetProcAddress at init, so a driver without the extension stays a
// clean "disabled" state instead of a link-time dependency.
//
// GL_TIME_ELAPSED_EXT queries cannot nest (beginning a second query of the same
// target while one is active is GL_INVALID_OPERATION), so the frame is measured
// as a sequence of non-overlapping stages: background, additive effects, the
// two blur passes (stage B1), the blit, rounded shapes and UI. The frame total
// is the sum of the stage averages.
//
// Each stage owns a ring of four query objects. Results are read
// asynchronously on later frames. GL_GPU_DISJOINT_EXT is checked on every
// poll, and any sample that may have crossed a disjoint event is discarded.

enum class gpu_stage {
  background = 0,
  effects,
  blur_horizontal,
  blur_vertical,
  blit,
  rounded,
  ui,
  count,
};

inline constexpr int kGpuStageCount = static_cast<int>(gpu_stage::count);

class GpuTimer {
 public:
  struct Report {
    bool available = false;
    bool have_samples = false;
    double stage_ms[kGpuStageCount] = {};
    unsigned stage_samples[kGpuStageCount] = {};
    // Sum of the stage averages in this window, i.e. the measured frame cost
    // without the parts no stage covers.
    double total_ms = 0.0;
    unsigned samples = 0;
    unsigned long long disjoint_events = 0;
    unsigned long long skipped_frames = 0;
  };

  GpuTimer() = default;
  ~GpuTimer();

  GpuTimer(const GpuTimer&) = delete;
  GpuTimer& operator=(const GpuTimer&) = delete;

  // Requires a current GL context. Logs either the enabled state (extension,
  // GL_QUERY_COUNTER_BITS_EXT, ring size) or the exact reason it is disabled.
  void init();
  void shutdown();

  // Call once per frame: begin_frame() polls completed queries and starts the
  // frame bookkeeping, end_frame() is the matching close.
  void begin_frame();
  void end_frame();

  // Sequential, non-overlapping stages inside one frame.
  void begin_stage(gpu_stage stage);
  void end_stage(gpu_stage stage);

  // Called once per second. Returns the per-stage averages collected since the
  // previous call and resets the per-second counters.
  Report take_report();

  static const char* stage_name(gpu_stage stage);

 private:
  static constexpr int kQueryRing = 4;

  struct Query {
    GLuint id = 0;
    bool pending = false;
  };

  struct Stage {
    Query queries[kQueryRing];
    int next = 0;
    int active = -1;
    bool active_disjoint = false;
    double sum_ms = 0.0;
    unsigned samples = 0;
  };

  void poll();

  Stage stages_[kGpuStageCount];
  bool in_frame_ = false;
  bool available_ = false;
  unsigned long long disjoint_events_ = 0;
  unsigned long long skipped_frames_ = 0;

  PFNGLGENQUERIESEXTPROC gen_queries_ = nullptr;
  PFNGLDELETEQUERIESEXTPROC delete_queries_ = nullptr;
  PFNGLBEGINQUERYEXTPROC begin_query_ = nullptr;
  PFNGLENDQUERYEXTPROC end_query_ = nullptr;
  PFNGLGETQUERYIVEXTPROC get_queryiv_ = nullptr;
  PFNGLGETQUERYOBJECTUIVEXTPROC get_query_objectuiv_ = nullptr;
  PFNGLGETQUERYOBJECTUI64VEXTPROC get_query_objectui64v_ = nullptr;
};
