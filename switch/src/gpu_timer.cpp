#include "gpu_timer.hpp"

#include "log.hpp"

#include <SDL2/SDL.h>

#include <cstddef>
#include <cstring>

namespace {

bool has_extension_token(const char* list, const char* name) {
  if (list == nullptr || name == nullptr) {
    return false;
  }
  const std::size_t length = std::strlen(name);
  const char* match = list;
  while ((match = std::strstr(match, name)) != nullptr) {
    const bool at_start = match == list || match[-1] == ' ';
    const bool at_end = match[length] == ' ' || match[length] == '\0';
    if (at_start && at_end) {
      return true;
    }
    match += length;
  }
  return false;
}

bool has_extension(const char* name) {
  GLint count = 0;
  glGetIntegerv(GL_NUM_EXTENSIONS, &count);
  if (count > 0) {
    for (GLint index = 0; index < count; ++index) {
      const GLubyte* extension = glGetStringi(GL_EXTENSIONS, index);
      if (extension != nullptr &&
          std::strcmp(reinterpret_cast<const char*>(extension), name) == 0) {
        return true;
      }
    }
    return false;
  }

  // Pre-GLES3 context: fall back to the space-separated extension string.
  return has_extension_token(
      reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS)), name);
}

template <typename T>
T load_proc(const char* name) {
  return reinterpret_cast<T>(SDL_GL_GetProcAddress(name));
}

}  // namespace

const char* GpuTimer::stage_name(gpu_stage stage) {
  switch (stage) {
    case gpu_stage::background:
      return "background";
    case gpu_stage::rounded:
      return "rounded";
    case gpu_stage::effects:
      return "effects";
    case gpu_stage::blur_horizontal:
      return "blur_h";
    case gpu_stage::blur_vertical:
      return "blur_v";
    case gpu_stage::blit:
      return "blit";
    case gpu_stage::ui:
      return "ui";
    case gpu_stage::count:
      break;
  }
  return "unknown";
}

GpuTimer::~GpuTimer() { shutdown(); }

void GpuTimer::init() {
  shutdown();

  if (!has_extension("GL_EXT_disjoint_timer_query")) {
    log_line("[OpenXMB] gpu timer: disabled: GL_EXT_disjoint_timer_query not "
             "advertised");
    return;
  }

  gen_queries_ =
      load_proc<PFNGLGENQUERIESEXTPROC>("glGenQueriesEXT");
  delete_queries_ =
      load_proc<PFNGLDELETEQUERIESEXTPROC>("glDeleteQueriesEXT");
  begin_query_ = load_proc<PFNGLBEGINQUERYEXTPROC>("glBeginQueryEXT");
  end_query_ = load_proc<PFNGLENDQUERYEXTPROC>("glEndQueryEXT");
  get_queryiv_ = load_proc<PFNGLGETQUERYIVEXTPROC>("glGetQueryivEXT");
  get_query_objectuiv_ =
      load_proc<PFNGLGETQUERYOBJECTUIVEXTPROC>("glGetQueryObjectuivEXT");
  get_query_objectui64v_ =
      load_proc<PFNGLGETQUERYOBJECTUI64VEXTPROC>("glGetQueryObjectui64vEXT");

  struct EntryPoint {
    const char* name;
    const void* address;
  };
  const EntryPoint entry_points[] = {
      {"glGenQueriesEXT", reinterpret_cast<const void*>(gen_queries_)},
      {"glDeleteQueriesEXT", reinterpret_cast<const void*>(delete_queries_)},
      {"glBeginQueryEXT", reinterpret_cast<const void*>(begin_query_)},
      {"glEndQueryEXT", reinterpret_cast<const void*>(end_query_)},
      {"glGetQueryivEXT", reinterpret_cast<const void*>(get_queryiv_)},
      {"glGetQueryObjectuivEXT",
       reinterpret_cast<const void*>(get_query_objectuiv_)},
      {"glGetQueryObjectui64vEXT",
       reinterpret_cast<const void*>(get_query_objectui64v_)},
  };
  for (const EntryPoint& entry : entry_points) {
    if (entry.address == nullptr) {
      log_line("[OpenXMB] gpu timer: disabled: "
               "SDL_GL_GetProcAddress(%s) returned null",
               entry.name);
      shutdown();
      return;
    }
  }

  GLint counter_bits = 0;
  get_queryiv_(GL_TIME_ELAPSED_EXT, GL_QUERY_COUNTER_BITS_EXT, &counter_bits);
  if (counter_bits <= 0) {
    log_line("[OpenXMB] gpu timer: disabled: "
             "GL_QUERY_COUNTER_BITS_EXT(GL_TIME_ELAPSED_EXT)=%d",
             counter_bits);
    shutdown();
    return;
  }

  constexpr int kTotalQueries = kGpuStageCount * kQueryRing;
  GLuint ids[kTotalQueries] = {};
  gen_queries_(kTotalQueries, ids);
  int created = 0;
  for (int index = 0; index < kTotalQueries; ++index) {
    if (ids[index] == 0) {
      break;
    }
    stages_[index / kQueryRing].queries[index % kQueryRing].id = ids[index];
    ++created;
  }
  if (created != kTotalQueries) {
    log_line("[OpenXMB] gpu timer: disabled: glGenQueriesEXT created %d/%d "
             "query objects",
             created, kTotalQueries);
    shutdown();
    return;
  }

  for (Stage& stage : stages_) {
    stage.next = 0;
    stage.active = -1;
    stage.active_disjoint = false;
    stage.sum_ms = 0.0;
    stage.samples = 0;
  }
  in_frame_ = false;
  disjoint_events_ = 0;
  skipped_frames_ = 0;
  available_ = true;

  log_line("[OpenXMB] gpu timer: GL_EXT_disjoint_timer_query enabled, "
           "GL_TIME_ELAPSED_EXT counter bits=%d, stages=%d, ring=%d",
           counter_bits, kGpuStageCount, kQueryRing);
}

void GpuTimer::shutdown() {
  if (available_ && end_query_ != nullptr) {
    for (Stage& stage : stages_) {
      if (stage.active >= 0) {
        end_query_(GL_TIME_ELAPSED_EXT);
        stage.active = -1;
      }
    }
  }

  if (delete_queries_ != nullptr) {
    constexpr int kTotalQueries = kGpuStageCount * kQueryRing;
    GLuint ids[kTotalQueries] = {};
    int count = 0;
    for (Stage& stage : stages_) {
      for (const Query& query : stage.queries) {
        if (query.id != 0) {
          ids[count] = query.id;
          ++count;
        }
      }
    }
    if (count > 0) {
      delete_queries_(count, ids);
    }
  }

  for (Stage& stage : stages_) {
    stage = {};
  }
  in_frame_ = false;
  available_ = false;
  disjoint_events_ = 0;
  skipped_frames_ = 0;
  gen_queries_ = nullptr;
  delete_queries_ = nullptr;
  begin_query_ = nullptr;
  end_query_ = nullptr;
  get_queryiv_ = nullptr;
  get_query_objectuiv_ = nullptr;
  get_query_objectui64v_ = nullptr;
}

void GpuTimer::begin_frame() {
  if (!available_ || in_frame_) {
    return;
  }
  poll();
  in_frame_ = true;
}

void GpuTimer::end_frame() { in_frame_ = false; }

void GpuTimer::begin_stage(gpu_stage stage_id) {
  if (!available_ || !in_frame_) {
    return;
  }
  const int index = static_cast<int>(stage_id);
  if (index < 0 || index >= kGpuStageCount) {
    return;
  }
  Stage& stage = stages_[index];
  if (stage.active >= 0) {
    return;
  }

  int slot = -1;
  for (int offset = 0; offset < kQueryRing; ++offset) {
    const int candidate = (stage.next + offset) % kQueryRing;
    if (!stage.queries[candidate].pending) {
      slot = candidate;
      break;
    }
  }
  if (slot < 0) {
    ++skipped_frames_;
    return;
  }

  stage.next = (slot + 1) % kQueryRing;
  begin_query_(GL_TIME_ELAPSED_EXT, stage.queries[slot].id);
  stage.active = slot;
}

void GpuTimer::end_stage(gpu_stage stage_id) {
  if (!available_) {
    return;
  }
  const int index = static_cast<int>(stage_id);
  if (index < 0 || index >= kGpuStageCount) {
    return;
  }
  Stage& stage = stages_[index];
  if (stage.active < 0) {
    return;
  }

  end_query_(GL_TIME_ELAPSED_EXT);
  Query& query = stage.queries[stage.active];
  if (stage.active_disjoint) {
    // The query was active while GL reported a disjoint event, so its result
    // is undefined and must not enter the average.
    query.pending = false;
    stage.active_disjoint = false;
  } else {
    query.pending = true;
  }
  stage.active = -1;
}

void GpuTimer::poll() {
  if (!available_) {
    return;
  }

  // Reading the flag clears it. Any query that was active or pending while a
  // disjoint event happened is discarded below.
  GLint disjoint = 0;
  glGetIntegerv(GL_GPU_DISJOINT_EXT, &disjoint);
  if (disjoint != 0) {
    ++disjoint_events_;
    for (Stage& stage : stages_) {
      if (stage.active >= 0) {
        stage.active_disjoint = true;
      }
      for (Query& query : stage.queries) {
        query.pending = false;
      }
    }
  }

  for (Stage& stage : stages_) {
    for (Query& query : stage.queries) {
      if (!query.pending) {
        continue;
      }

      GLuint ready = 0;
      get_query_objectuiv_(query.id, GL_QUERY_RESULT_AVAILABLE_EXT, &ready);
      if (ready == 0) {
        continue;
      }

      GLuint64 elapsed_ns = 0;
      get_query_objectui64v_(query.id, GL_QUERY_RESULT_EXT, &elapsed_ns);
      query.pending = false;
      stage.sum_ms += static_cast<double>(elapsed_ns) / 1.0e6;
      ++stage.samples;
    }
  }
}

GpuTimer::Report GpuTimer::take_report() {
  Report report;
  report.available = available_;
  report.disjoint_events = disjoint_events_;
  report.skipped_frames = skipped_frames_;

  poll();

  for (int index = 0; index < kGpuStageCount; ++index) {
    Stage& stage = stages_[index];
    if (stage.samples == 0) {
      continue;
    }
    report.have_samples = true;
    report.stage_ms[index] =
        stage.sum_ms / static_cast<double>(stage.samples);
    report.stage_samples[index] = stage.samples;
    report.total_ms += report.stage_ms[index];
    if (stage.samples > report.samples) {
      report.samples = stage.samples;
    }
    stage.sum_ms = 0.0;
    stage.samples = 0;
  }

  disjoint_events_ = 0;
  skipped_frames_ = 0;
  return report;
}
