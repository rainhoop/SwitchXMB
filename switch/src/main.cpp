// MaXMB Switch port - Step 6: root XMB screen on the MaXMB view.
// SDL2 + OpenGL ES 3.x context. The app shell owns window/context setup,
// input, the GPU frame timer, memory sampling and logging. The background,
// theme, boot overlay and status bar are the Stage A/B/V shell; the XMB
// crossbar, category row and item rail are drawn by openxmb.switch_maxmb_app
// (maxmb::xmb_app_screen: xmb_navigator + xmb_view) instead of the legacy
// xmb_screen. Legacy settings/context menus, title media and the music rail
// are deferred to their MaXMB subsystems (see PORTING_NOTES.md).
//
// Stage 6 keeps the desktop 1920x1080 logical canvas and normalises it to the
// current drawable (720p handheld / 1080p dock). The MaXMB view draws icons,
// labels, the grid highlight and the content-information panel; glass/blur/
// MSAA targets stay in the shell for the background and status bar.

#include <SDL2/SDL.h>
#include <SDL2/SDL_image.h>
#include <GLES3/gl3.h>
#include <switch.h>

#include "app_config.hpp"
#include "gpu_timer.hpp"
#include "installed_titles.hpp"
#include "log.hpp"
#include "memory_stats.hpp"
#include "maxmb/xmb_layout.hpp"
#include "maxmb/xmb_model.hpp"
#include "ui_sound.hpp"
#include "theme_order.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <string>
#include <string_view>
#include <unistd.h>
#include <vector>

import openxmb.switch_boot;
import openxmb.switch_maxmb_app;
import openxmb.switch_render;
import openxmb.switch_scene;
import openxmb.switch_status_bar;
import openxmb.switch_theme;

namespace {

using openxmb::render::background_mode;
using openxmb::render::background_params;
using openxmb::render::color;
using openxmb::render::render_target;
using openxmb::render::renderer;
using openxmb::switch_port::boot_milestones;
using openxmb::switch_port::boot_overlay;
using openxmb::switch_port::launch_installed_title;
using openxmb::switch_port::load_installed_titles;
using openxmb::switch_port::sample_boot;
using openxmb::switch_port::set_ui_language;
using openxmb::switch_port::status_bar;
using openxmb::switch_port::theme_gradient;
using openxmb::switch_port::theme_order_self_test;
using openxmb::switch_port::ui_language;
using openxmb::switch_port::ui_sound;
using openxmb::switch_port::ui_sounds_initialize;
using openxmb::switch_port::ui_sounds_play;
using openxmb::switch_port::ui_sounds_shutdown;

constexpr int kWindowWidth = 1280;
constexpr int kWindowHeight = 720;
// Hold time that turns '-' into the FX debug-overlay toggle instead of the
// glass tap action.
constexpr uint64_t kDebugHoldMs = 700;
// '+' is the Game library context panel on a short press and the quit gesture
// when held, so an accidental panel toggle can never strand a user.
constexpr uint64_t kExitHoldMs = 700;
// Desktop app/input_timing.hpp and shell.cpp: first held direction repeats
// after 450 ms; CONFIG input.repeat defaults to 180 ms. Keep these named
// source-of-truth values instead of the previous hand-tuned 350/120 ms pair.
constexpr double kNavigationRepeatInitialDelaySeconds = 0.450;
constexpr double kNavigationRepeatIntervalSeconds = 0.180;

// devkitPro's SDL2 exposes the pad as "Switch Controller" with an
// Xbox-positional button mapping (SDL_gamecontrollerdb:
// "a:b1,b:b0,x:b3,y:b2"). The Switch driver enumerates buttons as
// 0 = A (right), 1 = B (bottom), 2 = X (top), 3 = Y (left), so:
//   physical A (right)  -> SDL_CONTROLLER_BUTTON_B
//   physical B (bottom) -> SDL_CONTROLLER_BUTTON_A
//   physical X (top)    -> SDL_CONTROLLER_BUTTON_Y
//   physical Y (left)   -> SDL_CONTROLLER_BUTTON_X
// Map by the printed labels, as in step 4d.
constexpr SDL_GameControllerButton kPhysicalA = SDL_CONTROLLER_BUTTON_B;
constexpr SDL_GameControllerButton kPhysicalB = SDL_CONTROLLER_BUTTON_A;
constexpr SDL_GameControllerButton kPhysicalX = SDL_CONTROLLER_BUTTON_Y;
constexpr SDL_GameControllerButton kPhysicalY = SDL_CONTROLLER_BUTTON_X;

// The desktop default is the dynamic month/day theme. The anchor comes from
// theme.cppm (measured xmb-web month HSV values); the console clock selects
// the month at startup and once per second.
constexpr float kDefaultBrightness = 1.0f;
// V10.2: Waves accumulate real seconds; the accumulator wraps once a day,
// far beyond a normal launcher session, because the soft shelf harmonics do
// not share a common short period. A speed change still eases instead of
// jumping phase, and float32 precision stays sub-pixel at 86400 s.
constexpr double kWaveClockWrapSeconds = 86400.0;
constexpr double kWaveRiseSeconds = 1.3;
constexpr double kWaveThemeBlendSeconds = 1.2;
constexpr double kWaveSpeedBlendSeconds = 1.5;
// Stage B3: background mode/month switches fade through the dark base instead
// of cutting. Desktop monthly uses a boot sweep; the port uses one u_brightness
// ramp for every mode so no extra target or allocation is required.
constexpr double kBackgroundFadeSeconds = 0.45;

const char* gl_string(GLenum name) {
  const GLubyte* value = glGetString(name);
  return value != nullptr ? reinterpret_cast<const char*>(value) : "(null)";
}

const char* controller_name(SDL_GameController* controller) {
  if (controller == nullptr) {
    return "(none)";
  }
  const char* name = SDL_GameControllerName(controller);
  return name != nullptr ? name : "(unnamed)";
}

struct ContextRequest {
  const char* label;
  bool es;
  int major;
  int minor;
};

void set_context_attributes(const ContextRequest& request) {
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_EGL, 1);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK,
                      request.es ? SDL_GL_CONTEXT_PROFILE_ES
                                 : SDL_GL_CONTEXT_PROFILE_CORE);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, request.major);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, request.minor);
  SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
  SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
  SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 0);
}

bool create_context(SDL_Window* window, const ContextRequest& request,
                    SDL_GLContext* context) {
  set_context_attributes(request);

  *context = SDL_GL_CreateContext(window);
  if (*context == nullptr) {
    log_line("[OpenXMB] %s context failed: %s", request.label,
             SDL_GetError());
    return false;
  }

  log_line("[OpenXMB] %s context created", request.label);
  return true;
}

void log_gl_info() {
  const GLenum error = glGetError();
  if (error != GL_NO_ERROR) {
    log_line("[OpenXMB] glGetError after context creation: 0x%04x", error);
  }

  GLint major = 0;
  GLint minor = 0;
  glGetIntegerv(GL_MAJOR_VERSION, &major);
  glGetIntegerv(GL_MINOR_VERSION, &minor);

  log_line("[OpenXMB] GL_VENDOR: %s", gl_string(GL_VENDOR));
  log_line("[OpenXMB] GL_RENDERER: %s", gl_string(GL_RENDERER));
  log_line("[OpenXMB] GL_VERSION: %s", gl_string(GL_VERSION));
  log_line("[OpenXMB] GL_SHADING_LANGUAGE_VERSION: %s",
           gl_string(GL_SHADING_LANGUAGE_VERSION));
  log_line("[OpenXMB] GL_MAJOR_VERSION: %d, GL_MINOR_VERSION: %d", major,
           minor);

  GLint extension_count = 0;
  glGetIntegerv(GL_NUM_EXTENSIONS, &extension_count);
  log_line("[OpenXMB] GL_NUM_EXTENSIONS: %d", extension_count);

  if (extension_count > 0) {
    for (GLint index = 0; index < extension_count; ++index) {
      const GLubyte* extension = glGetStringi(GL_EXTENSIONS, index);
      log_line("[OpenXMB] ext[%d]: %s", index,
               extension != nullptr ? reinterpret_cast<const char*>(extension)
                                    : "(null)");
    }
  } else {
    const char* extensions = gl_string(GL_EXTENSIONS);
    log_line("[OpenXMB] GL_EXTENSIONS: %s", extensions);
  }

  const GLenum extension_error = glGetError();
  if (extension_error != GL_NO_ERROR) {
    log_line("[OpenXMB] glGetError after extension query: 0x%04x",
             extension_error);
  }
}

// Background layer order cycled by physical Y. The persisted app_config
// background_choice is the single mode enum used by the shell; captured wave
// and monthly background are internal passes kept for shader parity and are
// migrated to original when read from config.
const char* background_mode_name(background_choice mode) {
  switch (mode) {
    case background_choice::wave:
      return "waves (PSP-style layered bands over the month gradient)";
    case background_choice::original:
      return "original (month gradient + ribbons)";
    case background_choice::captured_wave:
      return "captured wave (silk ribbon)";
    case background_choice::monthly:
      return "monthly background (clean gradient)";
  }
  return "(unknown)";
}

// Saved configs of the retired modes fall back to Original.
background_choice effective_background_choice(background_choice choice) {
  switch (choice) {
    case background_choice::wave:
      return background_choice::wave;
    case background_choice::original:
    case background_choice::captured_wave:
    case background_choice::monthly:
      return background_choice::original;
  }
  return background_choice::original;
}

// Current-month palette from the console clock. The desktop calls this
// resolve_background_gradient(tm_mon, effective hour). `month_override` is the
// persisted config value (-1 = auto/current month, 0..11 = fixed month); the
// local hour is mapped through the desktop Day/Night mode (utils.cpp
// xmb_effective_day_night_hour) so fixed modes and auto both use one path.
theme_gradient sample_theme_gradient(int month_override,
                                     day_night_choice day_night) {
  const std::time_t wall_time = std::time(nullptr);
  std::tm local_time{};
#if defined(_WIN32)
  localtime_s(&local_time, &wall_time);
#else
  localtime_r(&wall_time, &local_time);
#endif
  const float local_hour = static_cast<float>(local_time.tm_hour) +
                           static_cast<float>(local_time.tm_min) / 60.0F +
                           static_cast<float>(local_time.tm_sec) / 3600.0F;
  const float effective_hour =
      effective_day_night_hour(day_night, local_hour);
  const int month =
      month_override >= 0 && month_override < 12 ? month_override
                                                 : local_time.tm_mon;
  return openxmb::switch_port::month_gradient(month, effective_hour);
}

struct RenderScale {
  float value;
  const char* label;
};

constexpr RenderScale kRenderScales[] = {
    {1.0f, "1.0"},
    {0.75f, "0.75"},
    {0.5f, "0.5"},
};
constexpr int kRenderScaleCount =
    static_cast<int>(sizeof(kRenderScales) / sizeof(kRenderScales[0]));

int scaled_dimension(int base, float scale) {
  if (base <= 0) {
    return 1;
  }
  const int value = static_cast<int>(std::lround(base * scale));
  return value < 1 ? 1 : value;
}

// Accumulated GPU time per effect combination. GpuTimer reports are per
// one-second window; each window is attributed to the combination selected at
// the moment the report is logged.
struct EffectGpuAccumulator {
  double sum_ms = 0.0;
  unsigned long long samples = 0;
};

// Fatal handler: writes one line through the shared logger (which fflushes
// every line), then restores the default action and re-raises the signal so
// the crash still behaves like a crash. stdio inside a handler is not strictly
// async-signal-safe, but on devkitPro newlib it is the only practical way to
// record the signal in sdmc:/switch/OpenXMB/log.txt.
extern "C" void fatal_signal_handler(int signal_number) {
  const char* name = "signal";
  switch (signal_number) {
#ifdef SIGSEGV
  case SIGSEGV:
    name = "SIGSEGV";
    break;
#endif
#ifdef SIGABRT
  case SIGABRT:
    name = "SIGABRT";
    break;
#endif
#ifdef SIGFPE
  case SIGFPE:
    name = "SIGFPE";
    break;
#endif
#ifdef SIGILL
  case SIGILL:
    name = "SIGILL";
    break;
#endif
#ifdef SIGBUS
  case SIGBUS:
    name = "SIGBUS";
    break;
#endif
#ifdef SIGTERM
  case SIGTERM:
    name = "SIGTERM";
    break;
#endif
#ifdef SIGINT
  case SIGINT:
    name = "SIGINT";
    break;
#endif
  default:
    break;
  }

  log_line("[OpenXMB] fatal: %s, log flushed by handler", name);
  log_flush();

  std::signal(signal_number, SIG_DFL);
  std::raise(signal_number);
}

void install_fatal_signal_handlers() {
  const int signals[] = {
#ifdef SIGSEGV
      SIGSEGV,
#endif
#ifdef SIGABRT
      SIGABRT,
#endif
#ifdef SIGFPE
      SIGFPE,
#endif
#ifdef SIGILL
      SIGILL,
#endif
#ifdef SIGBUS
      SIGBUS,
#endif
#ifdef SIGTERM
      SIGTERM,
#endif
#ifdef SIGINT
      SIGINT,
#endif
  };
  for (const int signal_number : signals) {
    std::signal(signal_number, fatal_signal_handler);
  }
}

class App {
 public:
  ~App() { shutdown(); }

  // Stage V3: read the console UI language through libnx `set` (setInitialize,
  // setGetSystemLanguage, setMakeLanguage). Only Russian and English have
  // string tables; every other language falls back to English. The service is
  // optional, so any failure keeps English instead of aborting.
  static ui_language detect_system_language() {
    if (R_SUCCEEDED(setInitialize())) {
      u64 code = 0;
      SetLanguage language = SetLanguage_ENUS;
      const bool ok = R_SUCCEEDED(setGetSystemLanguage(&code)) &&
                      R_SUCCEEDED(setMakeLanguage(code, &language));
      setExit();
      if (ok) {
        log_line("[OpenXMB] system language: SetLanguage=%d (%s)",
                 static_cast<int>(language),
                 language == SetLanguage_RU ? "Russian" : "English fallback");
        return language == SetLanguage_RU ? ui_language::russian
                                          : ui_language::english;
      }
    }
    log_line("[OpenXMB] system language: unavailable, using English");
    return ui_language::english;
  }

  bool init() {
    open_log();
    log_line("[OpenXMB] step 6: SDL2 + GLES/EGL, MaXMB XMB view, background/"
             "theme/boot/status bar shell, 1920x1080 layout");
    log_line("[OpenXMB] file log: %s", log_file_open() ? "open" : "unavailable");

    nxlink_fd_ = nxlinkStdio();
    log_line("[OpenXMB] nxlinkStdio: %d", nxlink_fd_);

    const Result romfs_result = romfsInit();
    log_line("[OpenXMB] romfsInit: 0x%08x", romfs_result);
    romfs_initialized_ = R_SUCCEEDED(romfs_result);

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER |
                 SDL_INIT_AUDIO) != 0) {
      log_line("[OpenXMB] SDL_Init failed: %s", SDL_GetError());
      return false;
    }
    sdl_initialized_ = true;
    log_line("[OpenXMB] SDL video driver: %s", SDL_GetCurrentVideoDriver());

    // PNG for the port's own assets (romfs icons, status bar glyphs).
    const int image_flags = IMG_Init(IMG_INIT_PNG | IMG_INIT_JPG);
    image_initialized_ = (image_flags & (IMG_INIT_PNG | IMG_INIT_JPG)) != 0;
    log_line("[OpenXMB] IMG_Init(png|jpg): flags=0x%x, ok=%s", image_flags,
             image_initialized_ ? "yes" : "no");

    // Short UI sounds share the mixer; a failure leaves the launcher silent.
    ui_sounds_initialize();

    const ContextRequest requests[] = {
        {"OpenGL ES 3.2", true, 3, 2},
        {"OpenGL ES 3.1", true, 3, 1},
        {"OpenGL ES 3.0", true, 3, 0},
        {"desktop OpenGL 4.3 core", false, 4, 3},
    };

    // SDL reads some GL attributes while creating the window/pixel format.
    set_context_attributes(requests[0]);

    window_ = SDL_CreateWindow(
        "SwitchXMB", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
        kWindowWidth, kWindowHeight, SDL_WINDOW_OPENGL | SDL_WINDOW_SHOWN);
    if (window_ == nullptr) {
      log_line("[OpenXMB] SDL_CreateWindow failed: %s", SDL_GetError());
      return false;
    }

    for (const ContextRequest& request : requests) {
      if (create_context(window_, request, &context_)) {
        break;
      }
    }
    if (context_ == nullptr) {
      log_line("[OpenXMB] no usable GL context, exiting");
      return false;
    }

    if (SDL_GL_MakeCurrent(window_, context_) != 0) {
      log_line("[OpenXMB] SDL_GL_MakeCurrent failed: %s", SDL_GetError());
      return false;
    }
    const int swap_interval = SDL_GL_SetSwapInterval(1);
    log_line("[OpenXMB] SDL_GL_SetSwapInterval(1): %d (current: %d)",
             swap_interval, SDL_GL_GetSwapInterval());

    log_gl_info();
    gpu_timer_.init();

    if (!renderer_.initialize()) {
      log_line("[OpenXMB] renderer initialization failed, exiting");
      return false;
    }

    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);

    drawable_width_ = kWindowWidth;
    drawable_height_ = kWindowHeight;
    SDL_GL_GetDrawableSize(window_, &drawable_width_, &drawable_height_);
    if (drawable_width_ <= 0 || drawable_height_ <= 0) {
      drawable_width_ = kWindowWidth;
      drawable_height_ = kWindowHeight;
    }
    log_line("[OpenXMB] drawable size: %dx%d", drawable_width_,
             drawable_height_);

    // Stage B1/B3: the persisted config is read once, before the palette and
    // the first frame. It selects the blur quality, the background mode and an
    // optional fixed month (month=auto follows the console clock).
    load_app_config(config_);
    background_mode_ = effective_background_choice(config_.background);
    config_.background = background_mode_;

    // Stage V3: pick the string table before initialize_text() shapes labels.
    set_ui_language(detect_system_language());

    // Anti-aliasing: the desktop renderer defaults to 4x MSAA
    // (config.cppm sampleCount = e4). `aa=auto` therefore prefers 4x, clamped
    // to the driver's GL_MAX_SAMPLES; `aa=off` keeps the pre-MSAA path. The
    // MSAA targets are allocated later by sync_render_target(), outside the
    // render loop.
    const int requested_samples =
        config_.aa_samples == 0 ? 4 : config_.aa_samples;
    aa_samples_ = std::clamp(requested_samples, 1, renderer_.max_samples());
    log_line("[OpenXMB] aa: %s (%dx MSAA, requested=%s, GL_MAX_SAMPLES=%d)",
             aa_samples_ > 1 ? "on" : "off", aa_samples_,
             config_.aa_samples == 0
                 ? "auto"
                 : (config_.aa_samples == 1 ? "off" : "explicit"),
             renderer_.max_samples());

    // The default background is the desktop Original path: current month
    // gradient plus the procedural ribbon/dust layer. The theme anchor drives
    // the window clear, the background and the status bar palette.
    theme_ = sample_theme_gradient(config_.month, config_.day_night);
    log_line("[OpenXMB] theme: month=%s anchor=rgb(%.3f, %.3f, %.3f), "
             "gradient top=rgb(%.3f, %.3f, %.3f) bottom=rgb(%.3f, %.3f, %.3f), "
             "night=%.2f",
             openxmb::switch_port::month_name(theme_.month).data(),
             theme_.top[0], theme_.top[1], theme_.top[2], theme_.top[0],
             theme_.top[1], theme_.top[2], theme_.bottom[0], theme_.bottom[1],
             theme_.bottom[2], theme_.night_day_blend);

    log_line("[OpenXMB] applet type: %d (0=application, 1=system, "
             "2=library, 3=overlay, 4=system application)",
             static_cast<int>(appletGetAppletType()));

    log_line("[OpenXMB] background mode: %s (physical Y cycles, persisted)",
             background_mode_name(background_mode_));

    // Step 6: the root XMB crossbar is the MaXMB navigator + renderer-backed
    // view, seeded from the base column descriptors. The background FBO is
    // created on demand by sync_render_target() (render scale, blur, or the
    // status-bar glass frame need it); no allocation happens in a frame.
    if (!app_screen_.initialize(renderer_, drawable_width_, drawable_height_)) {
      log_line("[OpenXMB] xmb app: view initialization failed");
      return false;
    }
    maxmb::base_columns_options column_options;
    column_options.logged_in_once = true;
    column_options.media_categories = config_.media_categories;
    column_options.installed_titles = load_installed_titles();
    const std::size_t installed_title_count =
        column_options.installed_titles.size();
    app_screen_.set_columns(maxmb::build_base_columns(column_options));
    sync_render_target();
    log_line("[OpenXMB] blur: %s (ZL cycles off/simplified/full; radius 20 px "
             "at 1080p, scaled by target height)",
             blur_quality_name(config_.blur));

    status_bar_enabled_ = true;
    status_bar_.set_enabled(status_bar_enabled_);
    status_bar_.set_style(static_cast<int>(config_.status_style));
    if (!status_bar_.initialize(renderer_, drawable_width_,
                                drawable_height_)) {
      log_line("[OpenXMB] status bar initialization failed; frame, clock and "
               "button glyphs are disabled");
    }

    // Desktop startup intro: identity, photosensitivity warning, then the
    // one-second UI reveal. The overlay is initialized here (text shaped once)
    // and only draws until complete_seconds. startup=off skips it entirely.
    if (config_.startup) {
      if (!boot_overlay_.initialize(renderer_, drawable_width_,
                                    drawable_height_)) {
        log_line("[OpenXMB] boot: overlay initialization failed; startup "
                 "sequence disabled");
        config_.startup = false;
      } else {
        log_line("[OpenXMB] boot: identity %.2f-%.2f s, warning %.2f-%.2f s, "
                 "UI %.2f-%.2f s (A/Start dismisses)",
                 boot_milestones::identity_in_seconds,
                 boot_milestones::identity_out_seconds,
                 boot_milestones::warning_in_seconds,
                 boot_milestones::warning_out_seconds,
                 boot_milestones::ui_in_seconds,
                 boot_milestones::complete_seconds);
      }
    } else {
      log_line("[OpenXMB] boot: disabled by config (startup=off)");
    }
    log_line("[OpenXMB] day/night: %s (keyboard N cycles; daynight= in "
             "config.txt)",
             day_night_choice_name(config_.day_night));

    for (int index = 0; index < SDL_NumJoysticks(); ++index) {
      if (SDL_IsGameController(index) == SDL_TRUE) {
        controller_ = SDL_GameControllerOpen(index);
        if (controller_ != nullptr) {
          break;
        }
      }
    }
    log_line("[OpenXMB] controller: %s", controller_name(controller_));

    start_ticks_ = SDL_GetTicks64();
    perf_frequency_ = SDL_GetPerformanceFrequency();
    if (perf_frequency_ == 0) {
      perf_frequency_ = 1;
    }

    memory_failure_logged_ = !memory_stats_init(memory_);

    const bool theme_order_ok = theme_order_self_test();
    if (!theme_order_ok) {
      log_line("[OpenXMB] theme draw order self-test failed; painter order may "
               "be wrong once themes are ported");
    }
    log_line("[OpenXMB] render scale: %s (X cycles 1.0/0.75/0.5)",
             kRenderScales[scale_index_].label);
    log_line("[OpenXMB] quality: %s (auto reduces 1.0 -> 0.75 -> 0.5 after "
             "two 1 s windows above 20 ms; quality= in config.txt)",
             config_.auto_quality ? "auto" : "fixed");
    log_line("[OpenXMB] controls: d-pad/left stick = navigate (up/down rows, "
             "left/right categories in a picture grid), A = select/drill, "
             "B = back, L/R = category, physical X = render scale, physical "
             "Y = background mode, ZL = blur quality, ZR tap = status bar, "
             "ZR hold / - hold / + tap = hints, - tap = status bar, + hold = "
             "exit, N/M = day-night/month (keyboard). Options panel, title "
             "media and music rail are deferred to their MaXMB subsystems");
    log_line("[OpenXMB] xmb: MaXMB view + navigator, base columns=%zu "
             "(media_categories=%s, installed titles=%zu)",
             app_screen_.navigator().columns().size(),
             config_.media_categories ? "on" : "off", installed_title_count);
    log_line("[OpenXMB] theme: anchor=rgb(%.3f, %.3f, %.3f), brightness=%.2f",
             theme_.top[0], theme_.top[1], theme_.top[2], kDefaultBrightness);

    const GLenum setup_error = glGetError();
    if (setup_error != GL_NO_ERROR) {
      log_line("[OpenXMB] glGetError after step 6 setup: 0x%04x",
               setup_error);
    }
    return true;
  }

  void run() {
    bool running = true;
    uint64_t last_fps_ticks = SDL_GetTicks64();
    uint64_t frames = 0;
    uint64_t total_frames = 0;
    uint64_t gl_error_count = 0;
    double frame_ms_sum = 0.0;
    double frame_ms_min = 1.0e9;
    double frame_ms_max = 0.0;
    double render_ms_sum = 0.0;
    double render_ms_min = 1.0e9;
    double render_ms_max = 0.0;

    while (running && !exit_requested_) {
      const uint64_t elapsed_ticks = SDL_GetTicks64() - start_ticks_;
      const float elapsed_seconds =
          static_cast<float>(elapsed_ticks) / 1000.0f;
      update_wave_state(static_cast<double>(elapsed_seconds));
      const double boot_elapsed = boot_elapsed_seconds();
      if (boot_active() &&
          boot_elapsed >= boot_milestones::complete_seconds) {
        boot_complete_ = true;
        log_line("[OpenXMB] boot: complete, root UI interactive");
      }

      SDL_Event event{};
      while (SDL_PollEvent(&event) != 0) {
        switch (event.type) {
          case SDL_QUIT:
            exit_reason_ = "SDL quit";
            running = false;
            break;
          case SDL_KEYDOWN: {
            const SDL_Keycode key = event.key.keysym.sym;
            if (key == SDLK_ESCAPE) {
              exit_reason_ = "keyboard escape";
              running = false;
            } else if (boot_active()) {
              // Desktop parity: Return / Enter skip the intro. Nothing else
              // reaches the hidden menu while the boot overlay is visible.
              if (key == SDLK_RETURN || key == SDLK_KP_ENTER ||
                  key == SDLK_SPACE) {
                dismiss_boot();
              }
            } else if (key == SDLK_ESCAPE) {
              exit_reason_ = "keyboard escape";
              running = false;
            } else if (key == SDLK_h) {
              toggle_hints();
            } else if (key == SDLK_m) {
              // Keyboard-only development aid: cycle the 12 fixed months.
              // On the console the palette is pinned with month=auto|1..12
              // in config.txt, which this writes too.
              cycle_month();
            } else if (key == SDLK_n) {
              // Day/Night parity: auto -> day -> morning -> dusk -> evening ->
              // night. Console users pin it with daynight= in config.txt.
              cycle_day_night();
            }
            break;
          }
          case SDL_CONTROLLERAXISMOTION:
            if (event.caxis.axis == SDL_CONTROLLER_AXIS_LEFTX) {
              stick_x_ = event.caxis.value;
            } else if (event.caxis.axis == SDL_CONTROLLER_AXIS_LEFTY) {
              stick_y_ = event.caxis.value;
            } else if (event.caxis.axis ==
                       SDL_CONTROLLER_AXIS_TRIGGERRIGHT) {
              // SDL maps Switch ZR to the right trigger axis. A short press
              // toggles the status bar; holding it (kDebugHoldMs) toggles the
              // bottom button hints, mirroring the '-' tap/hold split. The
              // decision is made on release so a hold never does both.
              const bool pressed = event.caxis.value > 16384;
              if (pressed && !right_trigger_held_) {
                right_trigger_held_ = true;
                right_trigger_pressed_ticks_ = SDL_GetTicks64();
              } else if (!pressed && right_trigger_held_) {
                right_trigger_held_ = false;
                const uint64_t held_ms =
                    SDL_GetTicks64() - right_trigger_pressed_ticks_;
                if (held_ms >= kDebugHoldMs) {
                  toggle_hints();
                } else {
                  toggle_status_bar();
                }
              }
            } else if (event.caxis.axis ==
                       SDL_CONTROLLER_AXIS_TRIGGERLEFT) {
              // ZL: cycle the background blur quality
              // off -> simplified -> full (stage B1). Latched like ZR.
              const bool pressed = event.caxis.value > 16384;
              if (pressed && !left_trigger_held_) {
                left_trigger_held_ = true;
                cycle_blur_quality();
              } else if (!pressed) {
                left_trigger_held_ = false;
              }
            }
            break;
          case SDL_CONTROLLERBUTTONDOWN:
            if (boot_active()) {
              // Desktop parity: physical A / Start skips the intro. Do not let
              // the same press trigger menu navigation underneath.
              if (event.cbutton.button == kPhysicalA ||
                  event.cbutton.button == SDL_CONTROLLER_BUTTON_START) {
                dismiss_boot();
              }
              break;
            }
            if (event.cbutton.button == SDL_CONTROLLER_BUTTON_START) {
              // '+' short press toggles the Game library context panel; hold
              // exits. The decision is made on release (see BUTTONUP).
              start_pressed_ = true;
              start_pressed_ticks_ = SDL_GetTicks64();
            } else if (event.cbutton.button == kPhysicalX) {
              cycle_render_scale();
            } else if (event.cbutton.button == kPhysicalY) {
              cycle_background_mode();
            } else if (event.cbutton.button ==
                       SDL_CONTROLLER_BUTTON_BACK) {
              // '-' tap toggles the status bar, a hold (kDebugHoldMs) toggles
              // the bottom hints. The decision is made on release, so a hold
              // never toggles the bar first.
              back_pressed_ = true;
              back_pressed_ticks_ = SDL_GetTicks64();
            } else if (event.cbutton.button ==
                       SDL_CONTROLLER_BUTTON_DPAD_LEFT) {
              nav_category(-1);
            } else if (event.cbutton.button ==
                       SDL_CONTROLLER_BUTTON_DPAD_RIGHT) {
              nav_category(1);
            } else if (event.cbutton.button ==
                       SDL_CONTROLLER_BUTTON_DPAD_UP) {
              nav_vertical(-1, 0);
            } else if (event.cbutton.button ==
                       SDL_CONTROLLER_BUTTON_DPAD_DOWN) {
              nav_vertical(1, 0);
            } else if (event.cbutton.button ==
                       SDL_CONTROLLER_BUTTON_LEFTSHOULDER) {
              nav_category(-1);
            } else if (event.cbutton.button ==
                       SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) {
              nav_category(1);
            } else if (event.cbutton.button == kPhysicalA) {
              activate_selected();
            } else if (event.cbutton.button == kPhysicalB) {
              nav_back();
            }
            break;
          case SDL_CONTROLLERBUTTONUP:
            if (event.cbutton.button == SDL_CONTROLLER_BUTTON_START &&
                start_pressed_) {
              const uint64_t held_ms =
                  SDL_GetTicks64() - start_pressed_ticks_;
              start_pressed_ = false;
                if (held_ms >= kExitHoldMs) {
                  log_line("[OpenXMB] '+' held for %llu ms, exiting",
                           static_cast<unsigned long long>(held_ms));
                  exit_reason_ = "controller plus hold";
                  running = false;
                } else {
                  // The Game/options context panel is deferred to the MaXMB
                  // settings subsystem; a short '+' shows the button hints.
                  toggle_hints();
                }
              } else if (event.cbutton.button == SDL_CONTROLLER_BUTTON_BACK &&
                back_pressed_) {
              const uint64_t held_ms =
                  SDL_GetTicks64() - back_pressed_ticks_;
              back_pressed_ = false;
              if (held_ms >= kDebugHoldMs) {
                toggle_hints();
              } else {
                toggle_status_bar();
              }
            }
            break;
          case SDL_CONTROLLERDEVICEADDED:
            if (controller_ == nullptr) {
              controller_ = SDL_GameControllerOpen(event.cdevice.which);
              log_line("[OpenXMB] controller added: %s",
                       controller_name(controller_));
            }
            break;
          case SDL_CONTROLLERDEVICEREMOVED:
            if (controller_ != nullptr &&
                event.cdevice.which ==
                    SDL_JoystickInstanceID(
                        SDL_GameControllerGetJoystick(controller_))) {
              SDL_GameControllerClose(controller_);
              controller_ = nullptr;
              stick_x_ = 0;
              stick_y_ = 0;
              stick_direction_x_ = 0;
              stick_direction_y_ = 0;
              log_line("[OpenXMB] controller removed");
            }
            break;
          default:
            break;
        }
      }

      update_stick(static_cast<double>(elapsed_seconds));
      update_drawable_size();
      prepare_screen();

      const bool offscreen = render_target_.valid();
      const int render_width = offscreen ? render_target_.width() : drawable_width_;
      const int render_height =
          offscreen ? render_target_.height() : drawable_height_;

      const uint64_t render_start = SDL_GetPerformanceCounter();

      gpu_timer_.begin_frame();

      background_params background;
      switch (background_mode_) {
        case background_choice::wave:
          background.mode = background_mode::wave;
          break;
        case background_choice::original:
          background.mode = background_mode::original;
          break;
        case background_choice::captured_wave:
          background.mode = background_mode::captured_wave;
          break;
        case background_choice::monthly:
          background.mode = background_mode::monthly;
          break;
      }
      // Desktop shell.cpp passes boot.wave_boot_time_seconds to the procedural
      // wave, and BootTimeline::sample() derives it from the raw elapsed
      // seconds through startup_wave_time(). Dismissing the warning advances
      // the UI milestones only, so the ribbon phase never jumps.
      if (background.mode == background_mode::original) {
        background.time_seconds = static_cast<float>(
            openxmb::switch_port::startup_wave_time(
                original_wave_clock_));
      } else if (background.mode == background_mode::wave) {
        // V10.2: real-clock accumulator (wrapped, speed-eased) instead of
        // elapsed * constant, so speed changes never jump the phase.
        background.time_seconds = static_cast<float>(wave_clock_);
      } else {
        background.time_seconds = elapsed_seconds;
      }
      // Stage B3: background switches fade through the theme's dark base over
      // kBackgroundFadeSeconds. The ramp reuses u_brightness, so no extra
      // target or allocation is needed; the first frame also fades in, matching
      // the desktop boot fade. `elapsed_seconds` is already in scope.
      const double fade =
          std::clamp((static_cast<double>(elapsed_seconds) -
                      background_fade_start_seconds_) /
                         kBackgroundFadeSeconds,
                     0.0, 1.0);
      const float fade_smooth =
          static_cast<float>(fade * fade * (3.0 - 2.0 * fade));
      background.brightness = kDefaultBrightness * fade_smooth;
      background.waves_enabled = config_.original_ribbon;
      background.particles_enabled = config_.original_sparkles;
      if (background.mode == background_mode::original) {
        background.brightness *= config_.original_glow;
      }
      if (background.mode == background_mode::wave) {
        const auto effect =
            openxmb::switch_port::effect_colour(wave_bottom_);
        background.theme = {effect[0], effect[1], effect[2], 1.0f};
        background.top = {wave_top_[0], wave_top_[1], wave_top_[2], 1.0f};
        background.bottom = {wave_bottom_[0], wave_bottom_[1],
                             wave_bottom_[2], 1.0f};
        background.night = wave_night_;
      } else {
        if (background.mode == background_mode::original ||
            background.mode == background_mode::captured_wave) {
          const auto effect =
              openxmb::switch_port::effect_colour(theme_.bottom);
          background.theme = {effect[0], effect[1], effect[2], 1.0f};
        } else {
          background.theme = {theme_.top[0], theme_.top[1], theme_.top[2],
                              1.0f};
        }
        background.top = {theme_.top[0], theme_.top[1], theme_.top[2], 1.0f};
        background.bottom = {theme_.bottom[0], theme_.bottom[1],
                             theme_.bottom[2], 1.0f};
        background.night = theme_.night_day_blend;
      }
      background.direct_span = theme_.direct_gradient_span;

      const double rise_progress = std::clamp(
          static_cast<double>(elapsed_seconds) / kWaveRiseSeconds, 0.0, 1.0);
      background.wave_rise = static_cast<float>(
          1.0 - std::pow(1.0 - rise_progress, 3.0));
      background.wave_pulse_seconds =
          config_.reduced_motion
              ? 99.0f
              : static_cast<float>(static_cast<double>(elapsed_seconds) -
                                   wave_pulse_start_seconds_);
      background.wave_layers = std::clamp(config_.wave_layers, 2, 4);
      background.wave_amplitude = config_.wave_amplitude;

      // The Original shader is opaque; the clear is only a safety colour for
      // the frame between target creation and the first background draw.
      const color clear_color =
          background.mode == background_mode::wave
              ? color{0.01f, 0.02f, 0.06f, 1.0f}
              : color{theme_.top[0] * 0.18f, theme_.top[1] * 0.18f,
                      theme_.top[2] * 0.18f, 1.0f};

      if (offscreen) {
        // Stage C1: with MSAA the background and effects render into a
        // multisampled target and are resolved into render_target_, which stays
        // the single-sample glass/blur source. Without MSAA this is the
        // original direct-to-render_target_ path.
        render_target* scene_target =
            msaa_bg_.valid() ? &msaa_bg_ : &render_target_;
        renderer_.set_target(scene_target);
        renderer_.begin_frame(render_width, render_height, true, clear_color);
        gpu_timer_.begin_stage(gpu_stage::background);
        renderer_.draw_background(background);
        gpu_timer_.end_stage(gpu_stage::background);

        renderer_.end_frame();
        if (msaa_bg_.valid()) {
          gpu_timer_.begin_stage(gpu_stage::blit);
          renderer_.resolve_target(msaa_bg_, render_target_);
          gpu_timer_.end_stage(gpu_stage::blit);
        }

        // Stage B1: the desktop blurs the composited background (full-res
        // separable Gaussian from blur.comp, radius 20 px at 1080p) before the
        // overlay and feeds the blurred image to the glass shader. No
        // allocation happens here: the scratch targets were created by
        // sync_blur_targets().
        const int blur_radius =
            config_.blur == blur_quality::off
                ? 0
                : std::clamp(static_cast<int>(std::lround(
                                 20.0 * render_height / 1080.0)),
                             0, 64);
        const bool full_blur = config_.blur == blur_quality::full;
        const bool blur_this_frame =
            blur_radius > 0 && blur_a_.valid() &&
            (full_blur || blur_b_.valid());
        const render_target* display_target = &render_target_;
        if (blur_this_frame) {
          if (full_blur) {
            gpu_timer_.begin_stage(gpu_stage::blur_horizontal);
            renderer_.draw_blur(render_target_, blur_a_, 0, blur_radius);
            gpu_timer_.end_stage(gpu_stage::blur_horizontal);
            gpu_timer_.begin_stage(gpu_stage::blur_vertical);
            renderer_.draw_blur(blur_a_, render_target_, 1, blur_radius);
            gpu_timer_.end_stage(gpu_stage::blur_vertical);
          } else {
            // Half-res passes; the final blit performs the linear upscale.
            const int half_radius = std::max(1, (blur_radius + 1) / 2);
            gpu_timer_.begin_stage(gpu_stage::blur_horizontal);
            renderer_.draw_blur(render_target_, blur_a_, 0, half_radius);
            gpu_timer_.end_stage(gpu_stage::blur_horizontal);
            gpu_timer_.begin_stage(gpu_stage::blur_vertical);
            renderer_.draw_blur(blur_a_, blur_b_, 1, half_radius);
            gpu_timer_.end_stage(gpu_stage::blur_vertical);
            display_target = &blur_b_;
          }
        }

        // The glass shader refracts what is already on screen, i.e. the
        // composited (and, when enabled, blurred) background, exactly like the
        // desktop glassBackground.
        renderer_.set_glass_background(*display_target);

        if (msaa_ui_.valid() && ui_resolve_.valid()) {
          // Seed the multisampled overlay target with the composited
          // background, then draw the UI on top. The glass shader still samples
          // display_target directly, so refraction is unchanged; only the
          // geometry edges gain MSAA coverage.
          renderer_.set_target(&msaa_ui_);
          renderer_.begin_frame(drawable_width_, drawable_height_, true,
                                clear_color);
          renderer_.draw_target(
              *display_target,
              {0.0f, 0.0f, static_cast<float>(drawable_width_),
               static_cast<float>(drawable_height_)});
          renderer_.push_clip({0.0f, 0.0f,
                               static_cast<float>(drawable_width_),
                               static_cast<float>(drawable_height_)});
          draw_overlay(static_cast<double>(elapsed_seconds));
          renderer_.pop_clip();
          renderer_.end_frame();
          gpu_timer_.begin_stage(gpu_stage::blit);
          renderer_.resolve_target(msaa_ui_, ui_resolve_);
          renderer_.blit_target_to_default(ui_resolve_, drawable_width_,
                                           drawable_height_);
          gpu_timer_.end_stage(gpu_stage::blit);
        } else {
          renderer_.set_default_target();
          gpu_timer_.begin_stage(gpu_stage::blit);
          renderer_.blit_target_to_default(*display_target, drawable_width_,
                                           drawable_height_);
          gpu_timer_.end_stage(gpu_stage::blit);
          // The overlay always renders at the full drawable resolution; the X
          // render scale only affects the background and the halos.
          renderer_.begin_frame(drawable_width_, drawable_height_, false);
          renderer_.push_clip({0.0f, 0.0f,
                               static_cast<float>(drawable_width_),
                               static_cast<float>(drawable_height_)});
          draw_overlay(static_cast<double>(elapsed_seconds));
          renderer_.pop_clip();
          renderer_.end_frame();
        }
      } else {
        if (msaa_ui_.valid() && ui_resolve_.valid()) {
          renderer_.set_target(&msaa_ui_);
          renderer_.begin_frame(drawable_width_, drawable_height_, true,
                                clear_color);
          gpu_timer_.begin_stage(gpu_stage::background);
          renderer_.draw_background(background);
          gpu_timer_.end_stage(gpu_stage::background);
          renderer_.push_clip({0.0f, 0.0f,
                               static_cast<float>(drawable_width_),
                               static_cast<float>(drawable_height_)});
          draw_overlay(static_cast<double>(elapsed_seconds));
          renderer_.pop_clip();
          renderer_.end_frame();
          gpu_timer_.begin_stage(gpu_stage::blit);
          renderer_.resolve_target(msaa_ui_, ui_resolve_);
          renderer_.blit_target_to_default(ui_resolve_, drawable_width_,
                                           drawable_height_);
          gpu_timer_.end_stage(gpu_stage::blit);
        } else {
          renderer_.set_default_target();
          renderer_.begin_frame(drawable_width_, drawable_height_, true,
                                clear_color);
          gpu_timer_.begin_stage(gpu_stage::background);
          renderer_.draw_background(background);
          gpu_timer_.end_stage(gpu_stage::background);
          renderer_.push_clip({0.0f, 0.0f,
                               static_cast<float>(drawable_width_),
                               static_cast<float>(drawable_height_)});
          draw_overlay(static_cast<double>(elapsed_seconds));
          renderer_.pop_clip();
          renderer_.end_frame();
        }
      }

      gpu_timer_.end_frame();

      const uint64_t render_end = SDL_GetPerformanceCounter();

      GLenum error = GL_NO_ERROR;
      while ((error = glGetError()) != GL_NO_ERROR) {
        ++gl_error_count;
        if (gl_error_count <= 10) {
          log_line("[OpenXMB] glGetError in frame %llu: 0x%04x",
                   static_cast<unsigned long long>(total_frames), error);
        }
      }

      SDL_GL_SwapWindow(window_);
      const uint64_t frame_end = SDL_GetPerformanceCounter();

      const double render_ms =
          static_cast<double>(render_end - render_start) * 1000.0 /
          static_cast<double>(perf_frequency_);
      const double frame_ms =
          static_cast<double>(frame_end - render_start) * 1000.0 /
          static_cast<double>(perf_frequency_);

      frame_ms_sum += frame_ms;
      if (frame_ms < frame_ms_min) {
        frame_ms_min = frame_ms;
      }
      if (frame_ms > frame_ms_max) {
        frame_ms_max = frame_ms;
      }
      render_ms_sum += render_ms;
      if (render_ms < render_ms_min) {
        render_ms_min = render_ms;
      }
      if (render_ms > render_ms_max) {
        render_ms_max = render_ms;
      }

      ++frames;
      ++total_frames;

      const uint64_t now = SDL_GetTicks64();
      if (now - last_fps_ticks >= 1000) {
        refresh_theme();
        const double elapsed_ms =
            static_cast<double>(now - last_fps_ticks);
        const double fps =
            static_cast<double>(frames) * 1000.0 / elapsed_ms;
        const double inverse_frames =
            frames > 0 ? 1.0 / static_cast<double>(frames) : 0.0;

        status_bar_.update();
        const GpuTimer::Report gpu = gpu_timer_.take_report();
        char gpu_text[160];
        if (gpu.have_samples) {
          std::snprintf(gpu_text, sizeof(gpu_text),
                        "gpu ms avg=%.2f (samples=%u, disjoint=%llu, "
                        "skipped=%llu)",
                        gpu.total_ms, gpu.samples, gpu.disjoint_events,
                        gpu.skipped_frames);
        } else if (gpu.available) {
          std::snprintf(gpu_text, sizeof(gpu_text),
                        "gpu ms: n/a (waiting for samples, disjoint=%llu, "
                        "skipped=%llu)",
                        gpu.disjoint_events, gpu.skipped_frames);
        } else {
          std::snprintf(gpu_text, sizeof(gpu_text), "gpu ms: n/a");
        }

        log_line(
            "[OpenXMB] fps: %.1f (frames=%llu, frame ms avg/min/max="
            "%.2f/%.2f/%.2f, render ms avg/min/max=%.2f/%.2f/%.2f, %s, "
            "mode=%s, xmb=%s level=%zu row=%d/%d, scale=%s, target=%dx%d, "
            "drawable=%dx%d, time=%.2fs)",
            fps, static_cast<unsigned long long>(frames),
            frame_ms_sum * inverse_frames, frame_ms_min, frame_ms_max,
            render_ms_sum * inverse_frames, render_ms_min, render_ms_max,
            gpu_text, background_mode_name(background_mode_),
            xmb_category_id(), app_screen_.level_count(),
            app_screen_.selected_row() + 1, app_screen_.row_count(),
            kRenderScales[scale_index_].label, render_width, render_height,
            drawable_width_, drawable_height_, elapsed_seconds);
        log_pass_gpu(gpu);
        update_auto_quality(frame_ms_sum * inverse_frames);

        if (memory_stats_sample(memory_)) {
          memory_stats_log(memory_);
        } else if (!memory_failure_logged_) {
          log_line("[OpenXMB] mem: svcGetInfo(%s, CUR_PROCESS_HANDLE) failed: "
                   "0x%08x (memory stats disabled)",
                   memory_.failed_info != nullptr ? memory_.failed_info : "?",
                   memory_.error);
          memory_failure_logged_ = true;
        }

        frames = 0;
        frame_ms_sum = 0.0;
        frame_ms_min = 1.0e9;
        frame_ms_max = 0.0;
        render_ms_sum = 0.0;
        render_ms_min = 1.0e9;
        render_ms_max = 0.0;
        last_fps_ticks = now;
      }
    }

    log_line("[OpenXMB] exit after %llu frames, gl errors: %llu "
             "(reason: %s, log lines flushed per line)",
             static_cast<unsigned long long>(total_frames),
             static_cast<unsigned long long>(gl_error_count), exit_reason_);
    log_pass_gpu(gpu_timer_.take_report());
    log_flush();
  }

 private:
  // Re-reads the console clock once per second. Only a month or day/night
  // change alters the palette; logging stays quiet otherwise.
  void refresh_theme() {
    const theme_gradient next =
        sample_theme_gradient(config_.month, config_.day_night);
    if (next.month == theme_.month &&
        std::abs(next.night_day_blend - theme_.night_day_blend) < 0.001f) {
      return;
    }
    theme_ = next;
    background_fade_start_seconds_ = current_elapsed_seconds();
    log_line("[OpenXMB] theme: month=%s anchor=rgb(%.3f, %.3f, %.3f), "
             "night=%.2f",
             openxmb::switch_port::month_name(theme_.month).data(),
             theme_.top[0], theme_.top[1], theme_.top[2],
             theme_.night_day_blend);
  }

  float current_scale() const {
    return kRenderScales[scale_index_].value;
  }

  void cycle_render_scale() {
    // A manual choice wins over the automatic reduction for this session;
    // otherwise the next slow window would immediately undo it.
    if (config_.auto_quality) {
      config_.auto_quality = false;
      log_line("[OpenXMB] auto quality disabled (manual render scale)");
    }
    scale_index_ = (scale_index_ + 1) % kRenderScaleCount;
    // The offscreen target is created or released here, before the frame that
    // uses it, so the render loop never allocates.
    sync_render_target();
    log_line("[OpenXMB] render scale -> %s (offscreen %s, target %dx%d)",
             kRenderScales[scale_index_].label,
             render_target_.valid() ? "yes" : "no (direct)",
             scaled_dimension(drawable_width_, current_scale()),
             scaled_dimension(drawable_height_, current_scale()));
  }

  // Stage C0: reduction-only automatic quality. The one-second stats window is
  // the measurement point: a 60 Hz vblank miss turns 16.7 ms into 33.3 ms, so
  // a sustained average above 20 ms means frames were dropped for the whole
  // window. Two consecutive slow windows lower the render scale one step
  // (1.0 -> 0.75 -> 0.5); it is never raised automatically, which avoids
  // oscillation between two stops. Physical X opts out for the session.
  void update_auto_quality(double average_frame_ms) {
    if (!config_.auto_quality) {
      return;
    }
    constexpr double kSlowFrameMs = 20.0;
    constexpr int kSlowWindowsBeforeReduction = 2;
    if (average_frame_ms <= kSlowFrameMs) {
      slow_windows_ = 0;
      return;
    }
    ++slow_windows_;
    if (slow_windows_ < kSlowWindowsBeforeReduction) {
      return;
    }
    slow_windows_ = 0;
    if (scale_index_ + 1 >= kRenderScaleCount) {
      if (!auto_quality_floor_logged_) {
        auto_quality_floor_logged_ = true;
        log_line("[OpenXMB] auto quality: frame ms %.2f > %.2f at the lowest "
                 "render scale (%s); not reducing further",
                 average_frame_ms, kSlowFrameMs,
                 kRenderScales[scale_index_].label);
      }
      return;
    }
    ++scale_index_;
    // Frame boundary: the target is recreated before the next frame, exactly
    // like the manual X path, so no allocation happens inside a frame.
    sync_render_target();
    log_line("[OpenXMB] auto quality: frame ms %.2f > %.2f for %d s, render "
             "scale -> %s (target %dx%d)",
             average_frame_ms, kSlowFrameMs, kSlowWindowsBeforeReduction,
             kRenderScales[scale_index_].label,
             scaled_dimension(drawable_width_, current_scale()),
             scaled_dimension(drawable_height_, current_scale()));
  }

  // ZL cycles the blur quality and persists it. The FBOs are created or
  // released here, before the frame that uses the new mode, so the render loop
  // never allocates. The FX bit mirrors "quality != off" for the debug line.
  void cycle_blur_quality() {
    switch (config_.blur) {
      case blur_quality::off:
        config_.blur = blur_quality::simplified;
        break;
      case blur_quality::simplified:
        config_.blur = blur_quality::full;
        break;
      case blur_quality::full:
        config_.blur = blur_quality::off;
        break;
    }
    save_app_config(config_);
    sync_render_target();
    const int radius =
        std::clamp(static_cast<int>(std::lround(
                       20.0 * static_cast<double>(drawable_height_) / 1080.0)),
                   0, 64);
    log_line("[OpenXMB] blur -> %s (ZL cycles off/simplified/full; %d px at "
             "%dp)",
             blur_quality_name(config_.blur), radius, drawable_height_);
  }

  double current_elapsed_seconds() const {
    return static_cast<double>(SDL_GetTicks64() - start_ticks_) / 1000.0;
  }

  // V10.2: the Waves clock is accumulated from real seconds, so a frame drop
  // cannot speed it up and a speed change (night, reduced motion) cannot jump
  // the phase. Palette and night blend ease toward the active theme over ~25 s,
  // giving the requested slow day/night and month colour transition.
  void update_wave_state(double elapsed_seconds) {
    if (!wave_theme_ready_) {
      wave_top_ = theme_.top;
      wave_bottom_ = theme_.bottom;
      wave_night_ = theme_.night_day_blend;
      wave_last_update_seconds_ = elapsed_seconds;
      wave_theme_ready_ = true;
      return;
    }
    const double dt =
        std::clamp(elapsed_seconds - wave_last_update_seconds_, 0.0, 0.25);
    wave_last_update_seconds_ = elapsed_seconds;

    const float theme_blend = static_cast<float>(
        std::clamp(dt / kWaveThemeBlendSeconds, 0.0, 1.0));
    for (std::size_t channel = 0; channel < wave_top_.size(); ++channel) {
      wave_top_[channel] +=
          (theme_.top[channel] - wave_top_[channel]) * theme_blend;
      wave_bottom_[channel] +=
          (theme_.bottom[channel] - wave_bottom_[channel]) * theme_blend;
    }
    wave_night_ += (theme_.night_day_blend - wave_night_) * theme_blend;

    const float reduced = config_.reduced_motion ? 0.3f : 1.0f;
    const float night_speed = 1.0f - 0.3f * std::clamp(wave_night_, 0.0f, 1.0f);
    const float target_speed = config_.wave_speed * reduced * night_speed;
    const float speed_blend = static_cast<float>(
        std::clamp(dt / kWaveSpeedBlendSeconds, 0.0, 1.0));
    wave_speed_scale_ += (target_speed - wave_speed_scale_) * speed_blend;

    wave_clock_ += dt * static_cast<double>(wave_speed_scale_);
    wave_clock_ = std::fmod(wave_clock_, kWaveClockWrapSeconds);

    // Original background: same eased-speed idea, but its shader consumes
    // startup_wave_time(). Accumulating here keeps a speed change from jumping
    // the ribbon phase.
    const float original_target = config_.original_speed * reduced;
    original_speed_scale_ += (original_target - original_speed_scale_) *
                             speed_blend;
    original_wave_clock_ += dt * static_cast<double>(original_speed_scale_);
  }

  void cycle_background_mode() {
    switch (background_mode_) {
      case background_choice::original:
        background_mode_ = background_choice::wave;
        break;
      case background_choice::wave:
        background_mode_ = background_choice::original;
        break;
      case background_choice::captured_wave:
      case background_choice::monthly:
        background_mode_ = background_choice::original;
        break;
    }
    background_fade_start_seconds_ = current_elapsed_seconds();
    config_.background = background_mode_;
    save_app_config(config_);
    log_line("[OpenXMB] background mode -> %s (saved to config, fade %.0f ms)",
             background_mode_name(background_mode_),
             kBackgroundFadeSeconds * 1000.0);
  }

  // M is a keyboard-only development aid; on the console a fixed palette is
  // selected with month=1..12 in config.txt. Cycling writes the same key.
  void cycle_month() {
    const int next = (theme_.month + 1) % 12;
    config_.month = next;
    save_app_config(config_);
    theme_ = sample_theme_gradient(config_.month, config_.day_night);
    background_fade_start_seconds_ = current_elapsed_seconds();
    log_line("[OpenXMB] theme month -> %s (M cycles 12 fixed months; "
             "config month=%d)",
             openxmb::switch_port::month_name(theme_.month).data(),
             config_.month + 1);
  }

  // N cycles the desktop Day/Night enum. The effective hour samples the same
  // fixed values as utils::xmb_effective_day_night_hour(): auto follows the
  // console clock, day 13.0, morning 6.375, dusk 18.5, evening 19.5, night
  // 22.0. The gradient is rebuilt immediately and persisted.
  void cycle_day_night() {
    switch (config_.day_night) {
      case day_night_choice::automatic:
        config_.day_night = day_night_choice::day;
        break;
      case day_night_choice::day:
        config_.day_night = day_night_choice::morning;
        break;
      case day_night_choice::morning:
        config_.day_night = day_night_choice::dusk;
        break;
      case day_night_choice::dusk:
        config_.day_night = day_night_choice::evening;
        break;
      case day_night_choice::evening:
        config_.day_night = day_night_choice::night;
        break;
      case day_night_choice::night:
        config_.day_night = day_night_choice::automatic;
        break;
    }
    save_app_config(config_);
    theme_ = sample_theme_gradient(config_.month, config_.day_night);
    background_fade_start_seconds_ = current_elapsed_seconds();
    log_line("[OpenXMB] day/night -> %s (N cycles auto/day/morning/dusk/"
             "evening/night; night blend=%.2f)",
             day_night_choice_name(config_.day_night),
             theme_.night_day_blend);
  }

  [[nodiscard]] double boot_elapsed_seconds() const {
    return boot_time_offset_ + current_elapsed_seconds();
  }

  [[nodiscard]] bool boot_active() const {
    return config_.startup && !boot_complete_;
  }

  // Desktop shell.cpp multiplies the whole menu colour by startup ui_reveal
  // (0 during identity/warning, 1 after the one-second reveal). The Switch
  // renderer has no global colour stack, so the UI is simply not drawn until
  // the reveal finishes; the backdrop fade-out still runs.
  [[nodiscard]] bool boot_ui_hidden() const {
    return boot_active() &&
           sample_boot(boot_elapsed_seconds()).ui_reveal < 1.0;
  }

  // Desktop startup_overlay::on_event(): while the warning is visible, A or
  // Start dismisses it and the normal one-second UI reveal follows. Pressing
  // earlier skips the whole intro. The backdrop never becomes clickable.
  void dismiss_boot() {
    if (!boot_active()) {
      return;
    }
    const double elapsed = boot_elapsed_seconds();
    if (elapsed < boot_milestones::warning_in_seconds) {
      boot_complete_ = true;
      log_line("[OpenXMB] boot: intro skipped at %.2f s", elapsed);
    } else if (elapsed < boot_milestones::warning_out_seconds) {
      // Desktop BootTimeline::dismiss_warning() adds
      // ui_in_seconds - current.elapsed_seconds, i.e. it jumps straight to the
      // 15.9 s UI reveal, not to the 12.53 s warning cut.
      boot_time_offset_ += boot_milestones::ui_in_seconds - elapsed;
      log_line("[OpenXMB] boot: warning dismissed at %.2f s, UI reveal "
               "starts", elapsed);
    } else {
      boot_complete_ = true;
      log_line("[OpenXMB] boot: reveal skipped at %.2f s", elapsed);
    }
  }

  // Step 6: the legacy Settings/Theme rail options panel is deferred to the
  // MaXMB settings subsystem. '+' short (and hold ZR / hold '-') show the
  // bottom button hints; there is no ambient options column yet.

  void toggle_hints() {
    const bool enabled = status_bar_.toggle_hints();
    log_line("[OpenXMB] hints -> %s (H key / hold ZR)", enabled ? "on" : "off");
  }

  void toggle_status_bar() {
    status_bar_enabled_ = !status_bar_enabled_;
    status_bar_.set_enabled(status_bar_enabled_);
    // The status bar's glass frame refracts the offscreen background FBO;
    // create or release it now, outside the render loop.
    sync_render_target();
    log_line("[OpenXMB] status bar -> %s (ZR tap / - tap, offscreen=%s)",
             status_bar_enabled_ ? "on" : "off",
             want_offscreen() ? "yes" : "no");
  }

  // Per-pass cost of the last second. The frame total is the sum of the four
  // passes, because GL_TIME_ELAPSED_EXT queries cannot nest.
  void log_pass_gpu(const GpuTimer::Report& report) const {
    if (!report.have_samples) {
      log_line("[OpenXMB] gpu pass ms: n/a");
      return;
    }
    char text[320];
    int used = std::snprintf(text, sizeof(text),
                             "[OpenXMB] gpu pass ms:");
    for (int index = 0; index < kGpuStageCount; ++index) {
      if (used <= 0 || static_cast<std::size_t>(used) >= sizeof(text)) {
        break;
      }
      const auto stage = static_cast<gpu_stage>(index);
      const int remaining = static_cast<int>(sizeof(text)) - used;
      if (remaining <= 1) {
        break;
      }
      if (report.stage_samples[index] > 0) {
        used += std::snprintf(
            text + used, static_cast<std::size_t>(remaining), " %s=%.3f",
            GpuTimer::stage_name(stage), report.stage_ms[index]);
      } else {
        used += std::snprintf(text + used,
                              static_cast<std::size_t>(remaining), " %s=n/a",
                              GpuTimer::stage_name(stage));
      }
    }
    if (used > 0 && static_cast<std::size_t>(used) < sizeof(text)) {
      std::snprintf(text + used, sizeof(text) - static_cast<std::size_t>(used),
                    " (total=%.3f, n=%u)", report.total_ms, report.samples);
    }
    log_line("%s", text);
  }

  void update_drawable_size() {
    int width = 0;
    int height = 0;
    SDL_GL_GetDrawableSize(window_, &width, &height);
    if (width <= 0 || height <= 0) {
      return;
    }
    if (width == drawable_width_ && height == drawable_height_) {
      return;
    }

    const int old_width = drawable_width_;
    const int old_height = drawable_height_;
    drawable_width_ = width;
    drawable_height_ = height;
    sync_render_target();
    app_screen_.resize(width, height);
    status_bar_.resize(width, height);
    log_line("[OpenXMB] drawable size changed: %dx%d -> %dx%d (scale=%s, "
             "target=%dx%d, offscreen=%s, xmb view resized)",
             old_width, old_height, drawable_width_, drawable_height_,
             kRenderScales[scale_index_].label,
             scaled_dimension(drawable_width_, current_scale()),
             scaled_dimension(drawable_height_, current_scale()),
             render_target_.valid() ? "yes" : "no (direct)");
  }

  bool ensure_render_target() {
    const int desired_width =
        scaled_dimension(drawable_width_, current_scale());
    const int desired_height =
        scaled_dimension(drawable_height_, current_scale());
    if (render_target_.valid() && render_target_.width() == desired_width &&
        render_target_.height() == desired_height) {
      return true;
    }

    if (!renderer_.create_render_target(desired_width, desired_height,
                                        render_target_)) {
      log_line("[OpenXMB] offscreen FBO unavailable; rendering directly at "
               "drawable size (render scale disabled)");
      return false;
    }
    return true;
  }

  bool blur_enabled() const { return config_.blur != blur_quality::off; }

  // Offscreen rendering is only needed when the background has to be resampled
  // or post-processed: render scale below 1.0, the status bar's glass frame
  // (which refracts the background FBO), or the blur passes. At scale 1.0 with
  // blur off and the status bar disabled the background goes straight into
  // the drawable and the full-screen blit disappears.
  bool want_offscreen() const {
    return current_scale() != 1.0f ||
           (status_bar_enabled_ && status_bar_.initialized()) || blur_enabled();
  }

  // Creates or releases the offscreen target outside the render loop, so a mode
  // switch never allocates mid-frame and the first frame in the new mode
  // already has what it needs.
  void sync_render_target() {
    if (!want_offscreen()) {
      if (render_target_.valid()) {
        renderer_.destroy_render_target(render_target_);
        log_line("[OpenXMB] offscreen FBO released (scale 1.0, glass off, "
                 "blur off): background renders straight into the drawable");
      }
      sync_msaa_targets();
      sync_blur_targets();
      return;
    }

    const int old_width = render_target_.valid() ? render_target_.width() : 0;
    const int old_height = render_target_.valid() ? render_target_.height() : 0;
    if (!ensure_render_target()) {
      sync_msaa_targets();
      sync_blur_targets();
      return;
    }
    if (render_target_.valid() &&
        (render_target_.width() != old_width ||
         render_target_.height() != old_height)) {
      log_line("[OpenXMB] offscreen FBO %dx%d ready (scale=%s, status bar "
               "glass=%s, blur=%s)",
               render_target_.width(), render_target_.height(),
               kRenderScales[scale_index_].label,
               (status_bar_enabled_ && status_bar_.initialized()) ? "on" : "off",
               blur_quality_name(config_.blur));
    }
    sync_msaa_targets();
    sync_blur_targets();
  }

  // Allocates the multisample targets used by the AA path (stage C1). The
  // overlay target is drawable-sized because the UI must stay at native
  // resolution; the background target follows the render scale so the
  // reduction-only auto quality still lowers the fill rate. `ui_resolve_` is
  // the single-sample target the multisampled overlay is resolved into before
  // the existing linear blit to the drawable.
  void sync_msaa_targets() {
    if (aa_samples_ <= 1) {
      renderer_.destroy_render_target(msaa_bg_);
      renderer_.destroy_render_target(msaa_ui_);
      renderer_.destroy_render_target(ui_resolve_);
      return;
    }

    const bool ui_matches =
        msaa_ui_.valid() && ui_resolve_.valid() &&
        msaa_ui_.width() == drawable_width_ &&
        msaa_ui_.height() == drawable_height_ &&
        msaa_ui_.samples() == aa_samples_ && ui_resolve_.width() == drawable_width_ &&
        ui_resolve_.height() == drawable_height_;
    if (!ui_matches) {
      renderer_.destroy_render_target(msaa_ui_);
      renderer_.destroy_render_target(ui_resolve_);
      if (!renderer_.create_multisample_target(drawable_width_, drawable_height_,
                                               aa_samples_, msaa_ui_) ||
          !renderer_.create_render_target(drawable_width_, drawable_height_,
                                          ui_resolve_)) {
        log_line("[OpenXMB] aa: overlay target creation failed; disabling MSAA");
        renderer_.destroy_render_target(msaa_ui_);
        renderer_.destroy_render_target(ui_resolve_);
        aa_samples_ = 1;
        renderer_.destroy_render_target(msaa_bg_);
        return;
      }
      log_line("[OpenXMB] aa: overlay target %dx%d %dx + resolve %dx%d",
               drawable_width_, drawable_height_, aa_samples_,
               drawable_width_, drawable_height_);
    }

    if (!render_target_.valid()) {
      renderer_.destroy_render_target(msaa_bg_);
      return;
    }
    const bool bg_matches =
        msaa_bg_.valid() && msaa_bg_.width() == render_target_.width() &&
        msaa_bg_.height() == render_target_.height() &&
        msaa_bg_.samples() == aa_samples_;
    if (bg_matches) {
      return;
    }
    renderer_.destroy_render_target(msaa_bg_);
    if (!renderer_.create_multisample_target(
            render_target_.width(), render_target_.height(), aa_samples_,
            msaa_bg_)) {
      log_line("[OpenXMB] aa: background target creation failed; disabling MSAA");
      renderer_.destroy_render_target(msaa_ui_);
      renderer_.destroy_render_target(ui_resolve_);
      aa_samples_ = 1;
    }
  }

  // Full quality blurs the scene target into one full-size scratch and back;
  // simplified blurs into two half-size targets and upscales during the final
  // blit. Allocation happens only here (startup, resize, quality toggle).
  void sync_blur_targets() {
    if (config_.blur == blur_quality::off || !render_target_.valid()) {
      const bool had_targets = blur_a_.valid() || blur_b_.valid();
      renderer_.destroy_render_target(blur_a_);
      renderer_.destroy_render_target(blur_b_);
      if (had_targets) {
        log_line("[OpenXMB] blur: scratch targets released");
      }
      return;
    }

    const bool full = config_.blur == blur_quality::full;
    const int desired_width =
        full ? render_target_.width() : (render_target_.width() + 1) / 2;
    const int desired_height =
        full ? render_target_.height() : (render_target_.height() + 1) / 2;
    const bool needs_b = !full;

    const bool a_matches = blur_a_.valid() &&
                           blur_a_.width() == desired_width &&
                           blur_a_.height() == desired_height;
    const bool b_matches = !needs_b || (blur_b_.valid() &&
                                        blur_b_.width() == desired_width &&
                                        blur_b_.height() == desired_height);
    if (a_matches && b_matches) {
      return;
    }

    renderer_.destroy_render_target(blur_a_);
    renderer_.destroy_render_target(blur_b_);
    if (!renderer_.create_render_target(desired_width, desired_height,
                                        blur_a_)) {
      log_line("[OpenXMB] blur: scratch target creation failed");
      return;
    }
    if (needs_b &&
        !renderer_.create_render_target(desired_width, desired_height,
                                        blur_b_)) {
      log_line("[OpenXMB] blur: second scratch target creation failed");
      renderer_.destroy_render_target(blur_a_);
      return;
    }
    log_line("[OpenXMB] blur: %s pipeline ready, %dx%d %s",
             blur_quality_name(config_.blur), desired_width, desired_height,
             needs_b ? "x2 (upscale on blit)" : "(full resolution)");
  }

  // Opens the Nintendo Switch web applet at `url` (Internet Browser / YouTube
  // rows). Runs on the input path, never in the render loop.
  void open_browser(const char* url) {
    WebCommonConfig web;
    WebCommonReply reply;
    Result result = webPageCreate(&web, url);
    if (R_SUCCEEDED(result)) {
      result = webConfigSetWhitelist(&web, "^http*");
    }
    if (R_SUCCEEDED(result)) {
      result = webConfigShow(&web, &reply);
    }
    WebExitReason reason = WebExitReason_UnknownE;
    if (R_SUCCEEDED(result)) {
      const Result reply_result = webReplyGetExitReason(&reply, &reason);
      log_line("[OpenXMB] browser: %s exit reason 0x%x (read 0x%08x)", url,
               static_cast<unsigned>(reason), reply_result);
    } else {
      log_line("[OpenXMB] browser: %s web applet -> 0x%08x", url, result);
    }
  }

  // Platform actions for the MaXMB base column rows (build_base_columns
  // fixed action ids). Rows whose subsystem has not landed yet (Settings tree,
  // media libraries, PSN) stay placeholders in the model and are logged as
  // deferred. Game rows launch through installed_titles.cpp instead.
  void dispatch_action(const std::string& action) {
    if (action == "turnoff") {
      // Homebrew has no public power-off API; Turn Off System is the legacy
      // Power menu exit, leaving the launcher to the home menu.
      log_line("[OpenXMB] xmb: Turn Off System -> exit (home menu)");
      exit_reason_ = "Turn Off System";
      exit_requested_ = true;
    } else if (action == "photo_gallery") {
      const Result result = albumLaShowAllAlbumFiles();
      log_line("[OpenXMB] xmb: photo_gallery -> ShowAllAlbumFiles 0x%08x",
               result);
    } else if (action == "inet_browser") {
      open_browser("https://www.nintendo.com/");
    } else if (action == "youtube") {
      // No YouTube application is bundled with the console; the row uses the
      // web applet like the desktop browser action.
      open_browser("https://www.youtube.com/");
    } else if (action == "inet_search") {
      open_browser("https://www.google.com/");
    } else {
      log_line("[OpenXMB] xmb: action \"%s\" deferred (no platform handler)",
               action.c_str());
    }
  }

  void select_user() {
    AccountUid selected{};
    PselUserSelectionSettings settings{};
    const Result result = pselShowUserSelector(&selected, &settings);
    log_line("[OpenXMB] users: selector -> 0x%08x uid=%016llx%016llx", result,
             static_cast<unsigned long long>(selected.uid[0]),
             static_cast<unsigned long long>(selected.uid[1]));
  }

  void create_user() {
    const Result result = pselShowUserCreator();
    log_line("[OpenXMB] users: creator -> 0x%08x", result);
  }

  static ui_sound sound_for_action(const std::string& action) {
    if (action == "turnoff") {
      return ui_sound::cancel;
    }
    if (action == "photo_gallery" || action == "inet_browser" ||
        action == "youtube" || action == "inet_search") {
      return ui_sound::launch;
    }
    return ui_sound::ok;
  }

  const char* xmb_category_id() const {
    const maxmb::xmb_column* column = app_screen_.current_column();
    return column != nullptr ? column->id.c_str() : "?";
  }

  void log_selection(const char* reason) const {
    const maxmb::xmb_item* item = app_screen_.selected_item();
    const std::string_view title =
        item != nullptr ? std::string_view(item->title) : std::string_view{};
    log_line("[OpenXMB] xmb: %s category=%d id=%s level=%zu row=%d/%d "
             "\"%.*s\"",
             reason, app_screen_.selected_category() + 1, xmb_category_id(),
             app_screen_.level_count(), app_screen_.selected_row() + 1,
             app_screen_.row_count(), static_cast<int>(title.size()),
             title.empty() ? "" : title.data());
  }

  // Prepares the MaXMB display list when navigation or the viewport changed.
  // Called at the frame boundary, before any render pass, so icon decode and
  // text shaping never run inside a frame.
  void prepare_screen() {
    if (app_screen_.prepare(renderer_)) {
      prepare_failure_logged_ = false;
      return;
    }
    if (!prepare_failure_logged_) {
      prepare_failure_logged_ = true;
      log_line("[OpenXMB] xmb app: scene prepare failed; the view stays empty "
               "until the renderer/view is ready");
    }
  }

  void nav_vertical(int direction, int repeat_count) {
    const auto result = app_screen_.navigate(
        direction < 0 ? maxmb::app_nav::vertical_previous
                      : maxmb::app_nav::vertical_next,
        repeat_count);
    if (!result.changed) {
      return;
    }
    ui_sounds_play(direction < 0 ? ui_sound::up : ui_sound::down);
    log_selection("item");
  }

  void nav_category(int direction) {
    if (direction == 0) {
      return;
    }
    const auto result = app_screen_.navigate(direction < 0
                                                 ? maxmb::app_nav::category_previous
                                                 : maxmb::app_nav::category_next);
    if (!result.changed) {
      return;
    }
    ui_sounds_play(direction < 0 ? ui_sound::up : ui_sound::down);
    wave_pulse_start_seconds_ = current_elapsed_seconds();
    log_selection("category");
  }

  void nav_back() {
    ui_sounds_play(ui_sound::cancel);
    const auto result = app_screen_.navigate(maxmb::app_nav::back);
    if (result.changed) {
      log_selection("back");
    } else {
      log_line("[OpenXMB] xmb: B back at root (category=%d id=%s row=%d/%d)",
               app_screen_.selected_category() + 1, xmb_category_id(),
               app_screen_.selected_row() + 1, app_screen_.row_count());
    }
  }

  // A: drill into a folder, run an action row, or hand a profile row to the
  // libnx profile applets. State changes only; prepare_screen() rebuilds the
  // scene at the frame boundary.
  void activate_selected() {
    const maxmb::xmb_item* before = app_screen_.selected_item();
    const std::string title = before != nullptr ? before->title : "";
    const maxmb::app_nav_result result =
        app_screen_.navigate(maxmb::app_nav::activate);
    if (result.drilled) {
      ui_sounds_play(ui_sound::launch);
      log_selection("drill");
      return;
    }
    if (result.launch_title) {
      ui_sounds_play(ui_sound::launch);
      log_line("[OpenXMB] xmb: A launch \"%s\" id=%016llx category=%d row=%d",
               title.c_str(), static_cast<unsigned long long>(result.title_id),
               app_screen_.selected_category() + 1,
               app_screen_.selected_row() + 1);
      if (!launch_installed_title(result.title_id)) {
        log_line("[OpenXMB] xmb: launch request rejected for id=%016llx "
                 "(applet mode or launch error; see titles log line)",
                 static_cast<unsigned long long>(result.title_id));
      }
      return;
    }
    if (result.has_action) {
      ui_sounds_play(sound_for_action(result.action));
      log_line("[OpenXMB] xmb: A \"%s\" category=%d row=%d action=%s",
               title.c_str(), app_screen_.selected_category() + 1,
               app_screen_.selected_row() + 1, result.action.c_str());
      dispatch_action(result.action);
      return;
    }
    if (result.user_row) {
      ui_sounds_play(ui_sound::launch);
      log_line("[OpenXMB] xmb: A user row \"%s\" -> profile selector",
               title.c_str());
      select_user();
      return;
    }
    if (result.new_user_row) {
      ui_sounds_play(ui_sound::launch);
      log_line("[OpenXMB] xmb: A \"%s\" -> profile creator", title.c_str());
      create_user();
      return;
    }
    ui_sounds_play(ui_sound::ok);
    log_line("[OpenXMB] xmb: A \"%s\" has no action yet (placeholder row)",
             title.c_str());
  }

  // Left stick: dominant axis only so a diagonal push cannot skip two levels.
  // Up is negative in SDL; down moves to the next row. Held vertical repeats
  // feed the navigator's smooth-list counter (1/2/4/10 rows at 45/90/150
  // repeats), matching MaXMB _smoothN with the desktop repeat timing.
  void update_stick(double now_seconds) {
    constexpr int kStickDeadzone = 16000;
    int horizontal = 0;
    int vertical = 0;
    if (std::abs(static_cast<int>(stick_x_)) >= kStickDeadzone) {
      horizontal = stick_x_ > 0 ? 1 : -1;
    }
    if (std::abs(static_cast<int>(stick_y_)) >= kStickDeadzone) {
      vertical = stick_y_ > 0 ? 1 : -1;
    }
    if (horizontal != 0 && vertical != 0) {
      if (std::abs(static_cast<int>(stick_x_)) >=
          std::abs(static_cast<int>(stick_y_))) {
        vertical = 0;
      } else {
        horizontal = 0;
      }
    }

    if (horizontal == stick_direction_x_ && vertical == stick_direction_y_) {
      if ((horizontal != 0 || vertical != 0) &&
          now_seconds >= stick_next_repeat_seconds_) {
        if (horizontal != 0) {
          nav_category(horizontal);
        } else {
          ++vertical_repeat_count_;
          nav_vertical(vertical < 0 ? -1 : 1, vertical_repeat_count_);
        }
        stick_next_repeat_seconds_ =
            now_seconds + kNavigationRepeatIntervalSeconds;
      }
      return;
    }

    stick_direction_x_ = horizontal;
    stick_direction_y_ = vertical;
    vertical_repeat_count_ = 0;
    if (horizontal != 0) {
      nav_category(horizontal);
    } else if (vertical != 0) {
      nav_vertical(vertical < 0 ? -1 : 1, 0);
    }
    stick_next_repeat_seconds_ =
        now_seconds + kNavigationRepeatInitialDelaySeconds;
  }

  // Overlay pass at drawable resolution: status-bar glass frame, the MaXMB
  // XMB view (category row, rows/grid, anchors, content panel) and the button
  // hints / clock; the boot overlay stays topmost while the intro runs.
  void draw_overlay(double time_seconds) {
    const bool ui_hidden = boot_ui_hidden();
    const maxmb::xmb_item* selected = app_screen_.selected_item();
    const bool context_hint =
        selected != nullptr &&
        selected->kind == maxmb::xmb_item_kind::action &&
        !selected->action.empty();
    status_bar_.set_context_hint(context_hint);
    gpu_timer_.begin_stage(gpu_stage::rounded);
    if (!ui_hidden) {
      status_bar_.render_frame(renderer_);
    }
    gpu_timer_.end_stage(gpu_stage::rounded);

    gpu_timer_.begin_stage(gpu_stage::ui);
    if (!ui_hidden) {
      app_screen_.render(renderer_, time_seconds);
      status_bar_.render_content(renderer_);
    }
    if (boot_active()) {
      // Topmost layer: the desktop startup_overlay draws after the root scene.
      boot_overlay_.render(renderer_, boot_elapsed_seconds());
    }
    gpu_timer_.end_stage(gpu_stage::ui);
  }

  void shutdown() {
    if (controller_ != nullptr) {
      SDL_GameControllerClose(controller_);
      controller_ = nullptr;
    }

    if (context_ != nullptr) {
      gpu_timer_.shutdown();
      status_bar_.shutdown(renderer_);
      boot_overlay_.shutdown(renderer_);
      app_screen_.shutdown(renderer_);
      renderer_.destroy_render_target(blur_a_);
      renderer_.destroy_render_target(blur_b_);
      renderer_.destroy_render_target(msaa_bg_);
      renderer_.destroy_render_target(msaa_ui_);
      renderer_.destroy_render_target(ui_resolve_);
      renderer_.destroy_render_target(render_target_);
      renderer_.shutdown();
    }

    if (image_initialized_) {
      IMG_Quit();
      image_initialized_ = false;
    }
    ui_sounds_shutdown();
    if (romfs_initialized_) {
      romfsExit();
      romfs_initialized_ = false;
    }

    if (context_ != nullptr) {
      SDL_GL_DeleteContext(context_);
      context_ = nullptr;
    }
    if (window_ != nullptr) {
      SDL_DestroyWindow(window_);
      window_ = nullptr;
    }
    if (sdl_initialized_) {
      SDL_Quit();
      sdl_initialized_ = false;
    }
    if (nxlink_fd_ >= 0) {
      close(nxlink_fd_);
      nxlink_fd_ = -1;
    }
    close_log();
  }

  SDL_Window* window_ = nullptr;
  SDL_GLContext context_ = nullptr;
  SDL_GameController* controller_ = nullptr;
  renderer renderer_{};
  status_bar status_bar_{};
  maxmb::xmb_app_screen app_screen_{};
  GpuTimer gpu_timer_{};
  const char* exit_reason_ = "unknown";
  bool exit_requested_ = false;
  MemoryStats memory_{};
  bool memory_failure_logged_ = false;
  Sint16 stick_x_ = 0;
  Sint16 stick_y_ = 0;
  int stick_direction_x_ = 0;
  int stick_direction_y_ = 0;
  bool right_trigger_held_ = false;
  uint64_t right_trigger_pressed_ticks_ = 0;
  bool left_trigger_held_ = false;
  bool back_pressed_ = false;
  uint64_t back_pressed_ticks_ = 0;
  bool start_pressed_ = false;
  uint64_t start_pressed_ticks_ = 0;
  double stick_next_repeat_seconds_ = 0.0;
  int vertical_repeat_count_ = 0;
  render_target render_target_{};
  render_target blur_a_{};
  render_target blur_b_{};
  // Stage C1 anti-aliasing targets. `msaa_bg_` follows the render scale and is
  // resolved into render_target_; `msaa_ui_` is drawable-sized and is resolved
  // into ui_resolve_ before the linear blit to the drawable.
  render_target msaa_bg_{};
  render_target msaa_ui_{};
  render_target ui_resolve_{};
  int aa_samples_ = 1;
  app_config config_{};
  background_choice background_mode_ = background_choice::original;
  bool status_bar_enabled_ = true;
  bool prepare_failure_logged_ = false;
  // Stage B3: elapsed time (seconds) when the current background/mode fade
  // started. The first frame starts at 0, so the app fades in like desktop.
  double background_fade_start_seconds_ = 0.0;
  // V10.2: Waves clock and slowly eased palette/night/speed state.
  double wave_clock_ = 0.0;
  double wave_last_update_seconds_ = -1.0;
  double wave_pulse_start_seconds_ = -100.0;
  float wave_speed_scale_ = 1.0f;
  // V10.7: independent phase/speed for the Original ribbon controls.
  double original_wave_clock_ = 0.0;
  float original_speed_scale_ = 1.0f;
  bool wave_theme_ready_ = false;
  std::array<float, 3> wave_top_{};
  std::array<float, 3> wave_bottom_{};
  float wave_night_ = 0.0f;
  // Boot timeline: offset lets a dismissal jump to warning_out/complete without
  // restarting the frame clock. boot_complete_ stays false while startup=on and
  // the milestone has not been reached.
  boot_overlay boot_overlay_{};
  double boot_time_offset_ = 0.0;
  bool boot_complete_ = false;
  theme_gradient theme_{};
  int scale_index_ = 0;
  // Stage C0: consecutive one-second windows above the slow-frame threshold.
  int slow_windows_ = 0;
  bool auto_quality_floor_logged_ = false;
  int drawable_width_ = 0;
  int drawable_height_ = 0;
  uint64_t start_ticks_ = 0;
  uint64_t perf_frequency_ = 1;
  int nxlink_fd_ = -1;
  bool sdl_initialized_ = false;
  bool romfs_initialized_ = false;
  bool image_initialized_ = false;
};

}  // namespace

int main(int, char**) {
  install_fatal_signal_handlers();
  App app;
  if (!app.init()) {
    log_line("[OpenXMB] init failed, exiting before the render loop");
    log_flush();
    return 1;
  }
  app.run();
  return 0;
}
