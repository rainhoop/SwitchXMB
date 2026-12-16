// OpenXMB Nintendo Switch port - step 5c-1.
// SDL2 + OpenGL ES 3.x context. The app shell owns window/context setup,
// input, the GPU frame timer, memory sampling and logging. The XMB crossbar,
// item rail and transitions live in openxmb.switch_xmb_screen and draw only
// through the backend-neutral openxmb.switch_render interface.
//
// Step 5c-1 keeps the desktop 1920x1080 logical canvas, normalises it to the
// current drawable (720p handheld / 1080p dock) and uses flat quads, text,
// clipping and scaling only. Glass, blur, rounded rectangles, the captured
// wave and the monthly background were stubs in 5c-1 and are implemented in
// stages A/B; the remaining root-screen stubs are tracked in PORTING_NOTES.md.

#include <SDL2/SDL.h>
#include <SDL2/SDL_image.h>
#include <GLES3/gl3.h>
#include <switch.h>

#include "app_config.hpp"
#include "gpu_timer.hpp"
#include "log.hpp"
#include "memory_stats.hpp"
#include "music_library.hpp"
#include "music_player.hpp"
#include "ui_sound.hpp"
#include "steamgriddb.hpp"
#include "theme_order.hpp"
#include "title_media.hpp"
#include "title_provider.hpp"
#include "xmb_layout.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <string_view>
#include <unistd.h>
#include <utility>

import openxmb.switch_boot;
import openxmb.switch_render;
import openxmb.switch_scene;
import openxmb.switch_status_bar;
import openxmb.switch_theme;
import openxmb.switch_xmb_screen;

namespace {

using openxmb::render::background_mode;
using openxmb::render::background_params;
using openxmb::render::color;
using openxmb::render::render_target;
using openxmb::render::renderer;
using openxmb::switch_port::boot_milestones;
using openxmb::switch_port::boot_overlay;
using openxmb::switch_port::item_action;
using openxmb::switch_port::kGamesCategoryIndex;
using openxmb::switch_port::kMusicCategoryIndex;
using openxmb::switch_port::kSettingsCategoryIndex;
using openxmb::switch_port::kThemeCategoryIndex;
using openxmb::switch_port::action_option_count;
using openxmb::switch_port::item_action_has_value;
using openxmb::switch_port::kItemActionCount;
using openxmb::switch_port::load_music_tracks;
using openxmb::switch_port::music_initialize;
using openxmb::switch_port::music_play;
using openxmb::switch_port::music_shutdown;
using openxmb::switch_port::music_stop;
using openxmb::switch_port::ui_sound;
using openxmb::switch_port::ui_sounds_initialize;
using openxmb::switch_port::ui_sounds_play;
using openxmb::switch_port::ui_sounds_shutdown;
using openxmb::switch_port::resolve_steamgriddb_art;
using openxmb::switch_port::resolve_title_background;
using openxmb::switch_port::resolve_title_music;
using openxmb::switch_port::set_ui_language;
using openxmb::switch_port::steamgriddb_initialize;
using openxmb::switch_port::steamgriddb_request;
using openxmb::switch_port::steamgriddb_shutdown;
using openxmb::switch_port::steamgriddb_take_ready;
using openxmb::switch_port::ui_language;
using openxmb::switch_port::sample_boot;
using openxmb::switch_port::status_bar;
using openxmb::switch_port::theme_gradient;
using openxmb::switch_port::theme_order_self_test;
using openxmb::switch_port::xmb_background;
using openxmb::switch_port::xmb_effect;
using openxmb::switch_port::xmb_render_stage;
using openxmb::switch_port::xmb_layout_self_test;
using openxmb::switch_port::xmb_nav;
using openxmb::switch_port::xmb_screen;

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

// Background layer order cycled by physical Y. Captured wave and monthly
// background are real passes since stage B3 (procedural, no captured geometry).
// the monthly asset mode are reported by the debug overlay now so the hotkey
// layout does not change when those passes land.
const char* background_mode_name(xmb_background mode) {
  switch (mode) {
    case xmb_background::wave:
      return "waves (PSP-style layered bands over the month gradient)";
    case xmb_background::original:
      return "original (month gradient + ribbons)";
    case xmb_background::captured_wave:
      return "captured wave (silk ribbon)";
    case xmb_background::monthly:
      return "monthly background (clean gradient)";
  }
  return "(unknown)";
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

// The config stores the background as an enum with a different declaration
// order than xmb_background (config lists original first for the default), so
// the mapping is explicit.
xmb_background to_xmb_background(background_choice choice) {
  switch (choice) {
    case background_choice::original:
      return xmb_background::original;
    case background_choice::wave:
      return xmb_background::wave;
    // The old modes are no longer offered; migrate saved configs to Original.
    case background_choice::captured_wave:
    case background_choice::monthly:
      return xmb_background::original;
  }
  return xmb_background::original;
}

background_choice to_background_choice(xmb_background mode) {
  switch (mode) {
    case xmb_background::original:
      return background_choice::original;
    case xmb_background::wave:
      return background_choice::wave;
    case xmb_background::captured_wave:
    case xmb_background::monthly:
      return background_choice::original;
  }
  return background_choice::original;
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

// Stage V7: which source currently owns the Game background texture. User
// files are authoritative; a finished SteamGridDB download may replace the
// procedural background, but never a user image.
enum class title_art_source {
  none = 0,
  user,
  steamgriddb,
};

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
    log_line("[OpenXMB] step 5c-2c-0: SDL2 + GLES/EGL, minimal XMB with "
             "per-effect switches and per-pass GPU timing, 1920x1080 layout");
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

    // PNG for the port's own assets; JPG for the NACP icons cached from the
    // console in title_provider.cpp.
    const int image_flags = IMG_Init(IMG_INIT_PNG | IMG_INIT_JPG);
    image_initialized_ = (image_flags & (IMG_INIT_PNG | IMG_INIT_JPG)) != 0;
    log_line("[OpenXMB] IMG_Init(png|jpg): flags=0x%x, ok=%s", image_flags,
             image_initialized_ ? "yes" : "no");

    // Stage V5: per-game music is optional; failure leaves the launcher silent.
    music_initialize();
    // V10: short UI sounds share the mixer opened above.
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
    (void)xmb_layout_self_test();

    // Stage B1/B3: the persisted config is read once, before the palette and
    // the first frame. It selects the blur quality, the background mode and an
    // optional fixed month (month=auto follows the console clock).
    load_app_config(config_);
    background_mode_ = to_xmb_background(config_.background);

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
    // the window clear, the status bar tint and the glass icon tint.
    theme_ = sample_theme_gradient(config_.month, config_.day_night);
    xmb_screen_.set_icon_tint(
        openxmb::switch_port::icon_colour(theme_.top));
    log_line("[OpenXMB] theme: month=%s anchor=rgb(%.3f, %.3f, %.3f), "
             "gradient top=rgb(%.3f, %.3f, %.3f) bottom=rgb(%.3f, %.3f, %.3f), "
             "night=%.2f",
             openxmb::switch_port::month_name(theme_.month).data(),
             theme_.top[0], theme_.top[1], theme_.top[2], theme_.top[0],
             theme_.top[1], theme_.top[2], theme_.bottom[0], theme_.bottom[1],
             theme_.bottom[2], theme_.night_day_blend);
    log_icon_tint();

    // Stage V4: the Game rail is the real installed-application board. The
    // catalogue must be filled before xmb_screen::initialize() shapes every
    // label and loads the cached NACP icons.
    const std::size_t installed_titles =
        openxmb::switch_port::load_installed_titles();
    log_line("[OpenXMB] titles: real installed catalogue, %zu entries",
             installed_titles);

    // Stage V6: the Music rail is the user's SD-card folder. Scan it before
    // xmb_screen::initialize() shapes the labels and loads the icons.
    const std::size_t music_tracks = load_music_tracks();
    log_line("[OpenXMB] music: SD-card catalogue, %zu entries", music_tracks);

    ensure_account();

    log_line("[OpenXMB] applet type: %d (0=application, 1=system, "
             "2=library, 3=overlay, 4=system application)",
             static_cast<int>(appletGetAppletType()));

    // Stage V7: optional SteamGridDB artwork. The key is user-supplied; an
    // empty key keeps the provider off. The API and image downloads run on a
    // background worker, never on the render thread.
    steamgriddb_initialize(config_.steamgriddb_key);

    xmb_screen_.set_effect(xmb_effect::blur,
                           config_.blur != blur_quality::off);
    log_line("[OpenXMB] background mode: %s (physical Y cycles, persisted)",
             background_mode_name(background_mode_));

    // The offscreen target is created on demand by sync_render_target(): glass
    // is on by default, so the background FBO is the normal path; at scale 1.0
    // with glass and blur explicitly off the background renders straight into
    // the drawable and no FBO exists.
    if (!xmb_screen_.initialize(renderer_, drawable_width_, drawable_height_)) {
      log_line("[OpenXMB] xmb: overlay initialization failed; background "
               "will still render");
    }
    sync_render_target();
    log_line("[OpenXMB] blur: %s (ZL cycles off/simplified/full; radius 20 px "
             "at 1080p, scaled by target height)",
             blur_quality_name(config_.blur));
    if (xmb_screen_.effect_enabled(xmb_effect::glass)) {
      xmb_screen_.prepare_glass(renderer_);
    }

    status_bar_.set_enabled(
        xmb_screen_.effect_enabled(xmb_effect::status_bar));
    status_bar_.set_style(static_cast<int>(config_.status_style));
    if (!status_bar_.initialize(renderer_, drawable_width_,
                                drawable_height_)) {
      log_line("[OpenXMB] status bar initialization failed; frame, clock and "
               "button glyphs are disabled");
    }
    xmb_screen_.set_background_mode(background_mode_);
    sync_context_menu();
    log_line("[OpenXMB] fx debug overlay: %s (- hold / Tab)",
             xmb_screen_.debug_overlay() ? "on" : "off");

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
    log_line("[OpenXMB] fx state: %.*s (L3 = rounded, R3 = additive, "
             "- tap = glass, - hold = fx debug, ZL = blur quality, ZR = status "
             "bar)",
             static_cast<int>(xmb_screen_.fx_state_name().size()),
             xmb_screen_.fx_state_name().data());
    log_line("[OpenXMB] controls: d-pad/left stick = navigate, A = select, "
             "B = back, L/R = category, physical X = render scale, physical "
             "Y = background mode, L3 = rounded, R3 = additive, - tap = glass, "
             "- hold = fx debug overlay, ZL = blur quality, ZR = status bar, "
             "+ tap = context panel, + hold = exit, N/M = day-night/month "
             "(keyboard)");
    log_line("[OpenXMB] theme: anchor=rgb(%.3f, %.3f, %.3f), brightness=%.2f",
             theme_.top[0], theme_.top[1], theme_.top[2], kDefaultBrightness);

    const GLenum setup_error = glGetError();
    if (setup_error != GL_NO_ERROR) {
      log_line("[OpenXMB] glGetError after step 5c-2b setup: 0x%04x",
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
      xmb_screen_.set_time(static_cast<double>(elapsed_seconds));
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
            } else if (key == SDLK_TAB) {
              // Keyboard twin of holding '-' on the pad; used by the Linux
              // preview build, harmless on the console.
              const bool visible = xmb_screen_.toggle_debug_overlay();
              log_line("[OpenXMB] fx debug overlay -> %s",
                       visible ? "on" : "off");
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
                  toggle_effect(xmb_effect::status_bar);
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
                       SDL_CONTROLLER_BUTTON_LEFTSTICK) {
              toggle_effect(xmb_effect::rounded);
            } else if (event.cbutton.button ==
                       SDL_CONTROLLER_BUTTON_RIGHTSTICK) {
              toggle_effect(xmb_effect::additive);
            } else if (event.cbutton.button ==
                       SDL_CONTROLLER_BUTTON_BACK) {
              // '-' is overloaded: a short tap toggles glass, a hold
              // (kDebugHoldMs) shows the FX debug overlay. The decision is
              // made on release, so a hold never toggles glass first.
              back_pressed_ = true;
              back_pressed_ticks_ = SDL_GetTicks64();
            } else if (event.cbutton.button ==
                       SDL_CONTROLLER_BUTTON_DPAD_LEFT) {
              handle_horizontal(-1);
            } else if (event.cbutton.button ==
                       SDL_CONTROLLER_BUTTON_DPAD_RIGHT) {
              handle_horizontal(1);
            } else if (event.cbutton.button ==
                       SDL_CONTROLLER_BUTTON_DPAD_UP) {
              handle_nav(xmb_nav::item_previous);
            } else if (event.cbutton.button ==
                       SDL_CONTROLLER_BUTTON_DPAD_DOWN) {
              handle_nav(xmb_nav::item_next);
            } else if (event.cbutton.button ==
                       SDL_CONTROLLER_BUTTON_LEFTSHOULDER) {
              handle_nav(xmb_nav::category_previous);
            } else if (event.cbutton.button ==
                       SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) {
              handle_nav(xmb_nav::category_next);
            } else if (event.cbutton.button == kPhysicalA) {
              handle_nav(xmb_nav::activate);
            } else if (event.cbutton.button == kPhysicalB) {
              handle_nav(xmb_nav::back);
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
                toggle_context_menu();
              }
            } else if (event.cbutton.button == SDL_CONTROLLER_BUTTON_BACK &&
                back_pressed_) {
              const uint64_t held_ms =
                  SDL_GetTicks64() - back_pressed_ticks_;
              back_pressed_ = false;
              if (held_ms >= kDebugHoldMs) {
                const bool visible = xmb_screen_.toggle_debug_overlay();
                log_line("[OpenXMB] fx debug overlay -> %s (held - for %llu "
                         "ms)",
                         visible ? "on" : "off",
                         static_cast<unsigned long long>(held_ms));
              } else {
                toggle_effect(xmb_effect::glass);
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
      update_title_media();

      const bool offscreen = render_target_.valid();
      const int render_width = offscreen ? render_target_.width() : drawable_width_;
      const int render_height =
          offscreen ? render_target_.height() : drawable_height_;

      const uint64_t render_start = SDL_GetPerformanceCounter();

      gpu_timer_.begin_frame();

      background_params background;
      switch (background_mode_) {
        case xmb_background::wave:
          background.mode = background_mode::wave;
          break;
        case xmb_background::original:
          background.mode = background_mode::original;
          break;
        case xmb_background::captured_wave:
          background.mode = background_mode::captured_wave;
          break;
        case xmb_background::monthly:
          background.mode = background_mode::monthly;
          break;
      }
      // Stage V5: a highlighted Game with a user image replaces the procedural
      // background. `background` is rebuilt each frame, so leaving the rail
      // restores the configured mode automatically.
      if (title_background_active_ && title_background_.valid()) {
        background.mode = background_mode::image;
        background.image = &title_background_;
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

        // The halos belong to the scene the glass refracts. Drawing them into
        // the offscreen target keeps the glass tile continuous with its
        // surroundings; on the default framebuffer the opaque tile cut a dark
        // seam through the halo.
        draw_effects_into(render_width, render_height);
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
          draw_overlay();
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
          draw_overlay();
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
          draw_effects_into(drawable_width_, drawable_height_);
          renderer_.push_clip({0.0f, 0.0f,
                               static_cast<float>(drawable_width_),
                               static_cast<float>(drawable_height_)});
          draw_overlay();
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
          draw_effects_into(drawable_width_, drawable_height_);
          renderer_.push_clip({0.0f, 0.0f,
                               static_cast<float>(drawable_width_),
                               static_cast<float>(drawable_height_)});
          draw_overlay();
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
        record_effect_gpu(gpu);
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
            "mode=%s, fx=%.*s, scale=%s, target=%dx%d, drawable=%dx%d, "
            "time=%.2fs)",
            fps, static_cast<unsigned long long>(frames),
            frame_ms_sum * inverse_frames, frame_ms_min, frame_ms_max,
            render_ms_sum * inverse_frames, render_ms_min, render_ms_max,
            gpu_text, background_mode_name(background_mode_),
            static_cast<int>(xmb_screen_.fx_state_name().size()),
            xmb_screen_.fx_state_name().data(),
            kRenderScales[scale_index_].label, render_width, render_height,
            drawable_width_, drawable_height_, elapsed_seconds);
        log_pass_gpu(gpu);
        log_effect_gpu();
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

    // V10.10: a staged preview commits on exit, so the state the user was
    // looking at is what the next launch restores.
    if (settings_dirty_ && settings_snapshot_valid_) {
      save_app_config(config_);
      settings_dirty_ = false;
      log_line("[OpenXMB] options: pending settings saved on exit");
    }

    log_line("[OpenXMB] exit after %llu frames, gl errors: %llu "
             "(reason: %s, log lines flushed per line)",
             static_cast<unsigned long long>(total_frames),
             static_cast<unsigned long long>(gl_error_count), exit_reason_);
    log_pass_gpu(gpu_timer_.take_report());
    log_effect_gpu();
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
    xmb_screen_.set_icon_tint(openxmb::switch_port::icon_colour(theme_.top));
    log_line("[OpenXMB] theme: month=%s anchor=rgb(%.3f, %.3f, %.3f), "
             "night=%.2f",
             openxmb::switch_port::month_name(theme_.month).data(),
             theme_.top[0], theme_.top[1], theme_.top[2],
             theme_.night_day_blend);
    log_icon_tint();
  }

  void log_icon_tint() const {
    const auto &tint = xmb_screen_.icon_tint();
    log_line("[OpenXMB] theme: icon tint=rgb(%.3f, %.3f, %.3f) "
             "(utils::xmb_icon_colour parity)",
             tint[0], tint[1], tint[2]);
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
    xmb_screen_.set_effect(xmb_effect::blur,
                           config_.blur != blur_quality::off);
    sync_render_target();
    const int radius =
        std::clamp(static_cast<int>(std::lround(
                       20.0 * static_cast<double>(drawable_height_) / 1080.0)),
                   0, 64);
    log_line("[OpenXMB] blur -> %s (ZL cycles off/simplified/full; %d px at "
             "%dp; fx state %.*s)",
             blur_quality_name(config_.blur), radius, drawable_height_,
             static_cast<int>(xmb_screen_.fx_state_name().size()),
             xmb_screen_.fx_state_name().data());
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
      case xmb_background::original:
        background_mode_ = xmb_background::wave;
        break;
      case xmb_background::wave:
        background_mode_ = xmb_background::original;
        break;
      case xmb_background::captured_wave:
      case xmb_background::monthly:
        background_mode_ = xmb_background::original;
        break;
    }
    background_fade_start_seconds_ = current_elapsed_seconds();
    config_.background = to_background_choice(background_mode_);
    save_app_config(config_);
    xmb_screen_.set_background_mode(background_mode_);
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
    xmb_screen_.set_icon_tint(
        openxmb::switch_port::icon_colour(theme_.top));
    background_fade_start_seconds_ = current_elapsed_seconds();
    log_line("[OpenXMB] theme month -> %s (M cycles 12 fixed months; "
             "config month=%d)",
             openxmb::switch_port::month_name(theme_.month).data(),
             config_.month + 1);
    log_icon_tint();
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
    xmb_screen_.set_icon_tint(
        openxmb::switch_port::icon_colour(theme_.top));
    background_fade_start_seconds_ = current_elapsed_seconds();
    log_line("[OpenXMB] day/night -> %s (N cycles auto/day/morning/dusk/"
             "evening/night; night blend=%.2f)",
             day_night_choice_name(config_.day_night),
             theme_.night_day_blend);
    log_icon_tint();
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

  // Stage V8: right-side Options menu. It is never ambient: '+' opens it
  // anywhere, and in Settings A opens the values for the selected row. Value
  // rows preview in memory while the list moves; A writes config.txt and
  // closes, B restores the snapshot taken when the list opened.
  bool settings_category_active() const {
    const std::size_t category = xmb_screen_.active_category_index();
    // Settings and the V10.7 Theme Settings rail both use the options panel:
    // Up/Down moves rows and A opens that row's values.
    return category == kSettingsCategoryIndex || category == kThemeCategoryIndex;
  }

  static bool is_value_action(item_action action) {
    return item_action_has_value(action);
  }

  // Index of the currently stored value inside the option list of `action`.
  std::size_t current_option_index(item_action action) const {
    switch (action) {
      case item_action::cycle_background:
        return background_mode_ == xmb_background::wave ? std::size_t{1}
                                                        : std::size_t{0};
      case item_action::cycle_blur:
        return static_cast<std::size_t>(config_.blur);
      case item_action::cycle_day_night:
        return static_cast<std::size_t>(config_.day_night);
      case item_action::cycle_render_scale:
        return static_cast<std::size_t>(scale_index_);
      case item_action::cycle_month:
        return config_.month < 0 ? 0
                                 : static_cast<std::size_t>(config_.month + 1);
      case item_action::toggle_status_bar:
        return xmb_screen_.effect_enabled(xmb_effect::status_bar) ? 0 : 1;
      case item_action::toggle_hints:
        return status_bar_.hints_enabled() ? 0 : 1;
      case item_action::toggle_glass:
        return xmb_screen_.effect_enabled(xmb_effect::glass) ? 0 : 1;
      case item_action::toggle_motion:
        return config_.reduced_motion ? 1 : 0;
      case item_action::cycle_wave_speed:
        if (config_.wave_speed <= 0.60f) {
          return 0;
        }
        if (config_.wave_speed <= 0.85f) {
          return 1;
        }
        if (config_.wave_speed <= 1.10f) {
          return 2;
        }
        return config_.wave_speed <= 1.35f ? 3 : 4;
      case item_action::cycle_wave_amplitude:
        if (config_.wave_amplitude <= 0.70f) {
          return 0;
        }
        if (config_.wave_amplitude <= 0.90f) {
          return 1;
        }
        if (config_.wave_amplitude <= 1.10f) {
          return 2;
        }
        return config_.wave_amplitude <= 1.30f ? 3 : 4;
      case item_action::cycle_wave_layers:
        return static_cast<std::size_t>(
            std::clamp(config_.wave_layers, 2, 4) - 2);
      case item_action::toggle_steamgriddb:
        return config_.steamgriddb_artwork ? 0 : 1;
      case item_action::toggle_original_ribbon:
        return config_.original_ribbon ? 0 : 1;
      case item_action::toggle_original_sparkles:
        return config_.original_sparkles ? 0 : 1;
      case item_action::cycle_original_glow:
        if (config_.original_glow <= 0.50f) {
          return 0;
        }
        if (config_.original_glow <= 0.70f) {
          return 1;
        }
        if (config_.original_glow <= 0.90f) {
          return 2;
        }
        return config_.original_glow <= 1.10f ? 3 : 4;
      case item_action::cycle_original_speed:
        if (config_.original_speed <= 0.60f) {
          return 0;
        }
        if (config_.original_speed <= 0.85f) {
          return 1;
        }
        if (config_.original_speed <= 1.10f) {
          return 2;
        }
        return config_.original_speed <= 1.35f ? 3 : 4;
      case item_action::cycle_status_style:
        return static_cast<std::size_t>(config_.status_style);
      default:
        return 0;
    }
  }

  void apply_menu_value(item_action action, std::size_t index) {
    switch (action) {
      case item_action::cycle_background: {
        const xmb_background mode =
            index == 0 ? xmb_background::original : xmb_background::wave;
        if (mode == background_mode_) {
          return;
        }
        background_mode_ = mode;
        background_fade_start_seconds_ = current_elapsed_seconds();
        config_.background = to_background_choice(mode);
        xmb_screen_.set_background_mode(mode);
        log_line("[OpenXMB] background mode -> %s (options menu)",
                 background_mode_name(mode));
        break;
      }
      case item_action::cycle_blur: {
        const auto quality = static_cast<blur_quality>(index % 3);
        if (quality == config_.blur) {
          return;
        }
        config_.blur = quality;
        xmb_screen_.set_effect(xmb_effect::blur,
                               config_.blur != blur_quality::off);
        sync_render_target();
        log_line("[OpenXMB] blur -> %s (options menu)",
                 blur_quality_name(config_.blur));
        break;
      }
      case item_action::cycle_day_night: {
        const auto choice = static_cast<day_night_choice>(index % 6);
        if (choice == config_.day_night) {
          return;
        }
        config_.day_night = choice;
        theme_ = sample_theme_gradient(config_.month, config_.day_night);
        xmb_screen_.set_icon_tint(
            openxmb::switch_port::icon_colour(theme_.top));
        background_fade_start_seconds_ = current_elapsed_seconds();
        log_line("[OpenXMB] day/night -> %s (options menu)",
                 day_night_choice_name(config_.day_night));
        break;
      }
      case item_action::cycle_render_scale: {
        const auto next = static_cast<int>(
            index % static_cast<std::size_t>(kRenderScaleCount));
        if (next == scale_index_) {
          return;
        }
        if (config_.auto_quality) {
          config_.auto_quality = false;
          log_line("[OpenXMB] auto quality disabled (options render scale)");
        }
        scale_index_ = next;
        sync_render_target();
        log_line("[OpenXMB] render scale -> %s (options menu)",
                 kRenderScales[scale_index_].label);
        break;
      }
      case item_action::cycle_month: {
        const int month = index == 0 ? -1 : static_cast<int>(index) - 1;
        if (month == config_.month) {
          return;
        }
        config_.month = month;
        theme_ = sample_theme_gradient(config_.month, config_.day_night);
        xmb_screen_.set_icon_tint(
            openxmb::switch_port::icon_colour(theme_.top));
        background_fade_start_seconds_ = current_elapsed_seconds();
        log_line("[OpenXMB] theme month -> %s (options menu, config month=%d)",
                 openxmb::switch_port::month_name(theme_.month).data(),
                 config_.month + 1);
        break;
      }
      case item_action::toggle_status_bar: {
        const bool want = index == 0;
        if (xmb_screen_.effect_enabled(xmb_effect::status_bar) != want) {
          toggle_effect(xmb_effect::status_bar);
        }
        break;
      }
      case item_action::toggle_hints: {
        const bool want = index == 0;
        if (status_bar_.hints_enabled() != want) {
          toggle_hints();
        }
        break;
      }
      case item_action::toggle_glass: {
        const bool want = index == 0;
        if (xmb_screen_.effect_enabled(xmb_effect::glass) != want) {
          toggle_effect(xmb_effect::glass);
        }
        break;
      }
      case item_action::toggle_motion: {
        const bool want = index != 0;
        if (config_.reduced_motion == want) {
          return;
        }
        config_.reduced_motion = want;
        log_line("[OpenXMB] motion -> %s (options menu)",
                 want ? "reduced" : "normal");
        break;
      }
      case item_action::cycle_wave_speed: {
        static constexpr std::array<float, 5> kValues{
            0.5f, 0.75f, 1.0f, 1.25f, 1.5f};
        config_.wave_speed = kValues[index % kValues.size()];
        log_line("[OpenXMB] wave speed -> %.2f (options menu)",
                 static_cast<double>(config_.wave_speed));
        break;
      }
      case item_action::cycle_wave_amplitude: {
        static constexpr std::array<float, 5> kValues{
            0.6f, 0.8f, 1.0f, 1.2f, 1.4f};
        config_.wave_amplitude = kValues[index % kValues.size()];
        log_line("[OpenXMB] wave amplitude -> %.2f (options menu)",
                 static_cast<double>(config_.wave_amplitude));
        break;
      }
      case item_action::cycle_wave_layers: {
        config_.wave_layers = 2 + static_cast<int>(index % 3);
        log_line("[OpenXMB] wave layers -> %d (options menu)",
                 config_.wave_layers);
        break;
      }
      case item_action::toggle_steamgriddb: {
        const bool want = index == 0;
        if (config_.steamgriddb_artwork == want) {
          return;
        }
        config_.steamgriddb_artwork = want;
        log_line("[OpenXMB] steamgriddb artwork -> %s (options menu)",
                 want ? "on" : "off");
        break;
      }
      case item_action::toggle_original_ribbon: {
        const bool want = index == 0;
        if (config_.original_ribbon == want) {
          return;
        }
        config_.original_ribbon = want;
        log_line("[OpenXMB] original ribbon -> %s (options menu)",
                 want ? "on" : "off");
        break;
      }
      case item_action::toggle_original_sparkles: {
        const bool want = index == 0;
        if (config_.original_sparkles == want) {
          return;
        }
        config_.original_sparkles = want;
        log_line("[OpenXMB] original sparkles -> %s (options menu)",
                 want ? "on" : "off");
        break;
      }
      case item_action::cycle_original_glow: {
        static constexpr std::array<float, 5> kValues{
            0.4f, 0.6f, 0.8f, 1.0f, 1.2f};
        config_.original_glow = kValues[index % kValues.size()];
        log_line("[OpenXMB] original glow -> %.2f (options menu)",
                 static_cast<double>(config_.original_glow));
        break;
      }
      case item_action::cycle_original_speed: {
        static constexpr std::array<float, 5> kValues{
            0.5f, 0.75f, 1.0f, 1.25f, 1.5f};
        config_.original_speed = kValues[index % kValues.size()];
        log_line("[OpenXMB] original speed -> %.2f (options menu)",
                 static_cast<double>(config_.original_speed));
        break;
      }
      case item_action::cycle_status_style: {
        const auto style = static_cast<status_bar_style>(index % 5);
        if (style == config_.status_style) {
          return;
        }
        config_.status_style = style;
        status_bar_.set_style(static_cast<int>(style));
        log_line("[OpenXMB] status style -> %s (options menu)",
                 status_bar_style_name(style));
        break;
      }
      default:
        break;
    }
  }

  void refresh_menu_selection() {
    menu_selected_ = static_cast<int>(
        current_option_index(xmb_screen_.selected_item_action()));
  }

  // V10.8: push the applied value of every setting into the screen so each row
  // can print it right-aligned like the PS3 XMB. Cheap enough to run once per
  // frame: pure switch lookups, no allocation.
  void refresh_action_values() {
    for (std::size_t action = 0; action < kItemActionCount; ++action) {
      const auto typed = static_cast<item_action>(action);
      if (item_action_has_value(typed)) {
        xmb_screen_.set_action_option_index(typed,
                                            current_option_index(typed));
      }
    }
  }

  // Pushes the derived open/selected state into the screen. The panel is only
  // visible while the user has opened it; it never appears on its own.
  void sync_context_menu() {
    const std::size_t count =
        action_option_count(xmb_screen_.selected_item_action());
    const bool open = count > 0 && menu_open_;
    int selected = menu_selected_;
    if (count == 0) {
      selected = 0;
    } else if (selected < 0 ||
               static_cast<std::size_t>(selected) >= count) {
      selected = static_cast<int>(count) - 1;
    }
    menu_selected_ = selected;
    xmb_screen_.set_context_menu(open, selected);
    // V10.10: value rows preview in memory, so the footer shows the pending
    // state while the list is open.
    xmb_screen_.set_context_menu_pending(
        open && settings_dirty_ &&
        is_value_action(xmb_screen_.selected_item_action()));
  }

  // V10.10: everything a settings preview can change. `config_` covers the
  // persisted values; the mirror fields cover the session-only toggles that
  // live outside app_config.
  struct settings_snapshot {
    app_config config{};
    int scale_index = 0;
    bool status_bar = true;
    bool hints = false;
    bool glass = true;
  };

  void capture_settings_snapshot() {
    settings_snapshot_.config = config_;
    settings_snapshot_.scale_index = scale_index_;
    settings_snapshot_.status_bar =
        xmb_screen_.effect_enabled(xmb_effect::status_bar);
    settings_snapshot_.hints = status_bar_.hints_enabled();
    settings_snapshot_.glass = xmb_screen_.effect_enabled(xmb_effect::glass);
    settings_snapshot_valid_ = true;
    settings_dirty_ = false;
  }

  // B / closing the column drops the live preview and returns every mirrored
  // piece of state to the snapshot taken when the list was opened.
  void restore_settings_snapshot() {
    if (!settings_snapshot_valid_) {
      settings_dirty_ = false;
      return;
    }
    config_ = settings_snapshot_.config;
    background_mode_ = to_xmb_background(config_.background);
    xmb_screen_.set_background_mode(background_mode_);
    background_fade_start_seconds_ = current_elapsed_seconds();
    theme_ = sample_theme_gradient(config_.month, config_.day_night);
    xmb_screen_.set_icon_tint(
        openxmb::switch_port::icon_colour(theme_.top));
    xmb_screen_.set_effect(xmb_effect::blur,
                           config_.blur != blur_quality::off);
    xmb_screen_.set_effect(xmb_effect::status_bar,
                           settings_snapshot_.status_bar);
    status_bar_.set_enabled(settings_snapshot_.status_bar);
    status_bar_.set_hints_enabled(settings_snapshot_.hints);
    const bool glass_now = xmb_screen_.effect_enabled(xmb_effect::glass);
    xmb_screen_.set_effect(xmb_effect::glass, settings_snapshot_.glass);
    if (!glass_now && settings_snapshot_.glass) {
      xmb_screen_.prepare_glass(renderer_);
    }
    status_bar_.set_style(static_cast<int>(config_.status_style));
    scale_index_ = settings_snapshot_.scale_index;
    sync_render_target();
    settings_dirty_ = false;
    log_line("[OpenXMB] options menu -> preview discarded");
  }

  void open_context_menu() {
    const item_action action = xmb_screen_.selected_item_action();
    if (action_option_count(action) == 0) {
      return;
    }
    if (is_value_action(action)) {
      capture_settings_snapshot();
    }
    ui_sounds_play(ui_sound::notice);
    menu_open_ = true;
    refresh_menu_selection();
    sync_context_menu();
    log_line("[OpenXMB] options menu -> open, category=%zu item=%zu",
             xmb_screen_.active_category_index() + 1,
             xmb_screen_.selected_item_index() + 1);
  }

  void close_context_menu() {
    // B discards a staged preview; a menu with no edits just closes.
    if (settings_dirty_) {
      restore_settings_snapshot();
    }
    settings_snapshot_valid_ = false;
    ui_sounds_play(ui_sound::notice_back);
    menu_open_ = false;
    sync_context_menu();
    log_line("[OpenXMB] options menu -> closed");
  }

  void toggle_context_menu() {
    if (menu_open_) {
      close_context_menu();
      return;
    }
    // In Settings the options list belongs to the focused row, so it is only
    // invoked with A there. '+' opens it in the other categories.
    if (settings_category_active()) {
      log_line("[OpenXMB] options menu -> use A in Settings");
      return;
    }
    open_context_menu();
  }

  // Moves the highlighted option. Value rows preview the change in memory; the
  // write happens when A is pressed, so browsing the list is cheap and B can
  // roll the preview back.
  void menu_step(int delta) {
    const item_action action = xmb_screen_.selected_item_action();
    const std::size_t count = action_option_count(action);
    if (count == 0) {
      return;
    }
    ui_sounds_play(delta < 0 ? ui_sound::up : ui_sound::down);
    int next = menu_selected_ + delta;
    if (next < 0) {
      next = static_cast<int>(count) - 1;
    } else if (next >= static_cast<int>(count)) {
      next = 0;
    }
    menu_selected_ = next;
    if (is_value_action(action)) {
      apply_menu_value(action, static_cast<std::size_t>(next));
      settings_dirty_ = true;
    }
    sync_context_menu();
    log_line("[OpenXMB] options: option %d/%zu category=%zu item=%zu",
             next + 1, count, xmb_screen_.active_category_index() + 1,
             xmb_screen_.selected_item_index() + 1);
  }

  // A on the focused option: committed value rows write config.txt now and
  // close; one-shot verbs dispatch after closing.
  void menu_activate() {
    const item_action action = xmb_screen_.selected_item_action();
    const std::size_t count = action_option_count(action);
    if (count == 0) {
      return;
    }
    ui_sounds_play(sound_for_action(action));
    const std::size_t index = static_cast<std::size_t>(
        std::clamp(menu_selected_, 0, static_cast<int>(count) - 1));
    if (is_value_action(action)) {
      if (settings_dirty_ && settings_snapshot_valid_) {
        save_app_config(config_);
        log_line("[OpenXMB] options: A applied %zu/%zu (pending settings saved)",
                 index + 1, count);
      } else {
        log_line("[OpenXMB] options: A closed %zu/%zu", index + 1, count);
      }
      settings_dirty_ = false;
      settings_snapshot_valid_ = false;
      menu_open_ = false;
      sync_context_menu();
      return;
    }
    menu_open_ = false;
    sync_context_menu();
    log_line("[OpenXMB] options: A activate action=%d",
             static_cast<int>(action));
    dispatch_item_action(action);
  }

  void toggle_hints() {
    const bool enabled = status_bar_.toggle_hints();
    log_line("[OpenXMB] hints -> %s (H key / hold ZR)", enabled ? "on" : "off");
  }

  void toggle_effect(xmb_effect effect) {
    const bool enabled = xmb_screen_.toggle_effect(effect);
    if (effect == xmb_effect::glass) {
      // Turning glass on needs the offscreen target (it is the refraction
      // source) and its material textures; both are created here, never in
      // the render loop.
      sync_render_target();
      if (enabled) {
        xmb_screen_.prepare_glass(renderer_);
      }
    } else if (effect == xmb_effect::status_bar) {
      status_bar_.set_enabled(enabled);
    }
    log_line("[OpenXMB] fx %s -> %s (state %.*s, - tap = glass, - hold = "
             "debug overlay, ZL = blur, ZR tap = status bar, ZR hold = hints, "
             "L3 = rounded, R3 = additive)",
             effect_name(effect), enabled ? "on" : "off",
             static_cast<int>(xmb_screen_.fx_state_name().size()),
             xmb_screen_.fx_state_name().data());
  }

  static const char* effect_name(xmb_effect effect) {
    switch (effect) {
      case xmb_effect::rounded:
        return "rounded";
      case xmb_effect::additive:
        return "additive";
      case xmb_effect::glass:
        return "glass";
      case xmb_effect::status_bar:
        return "status_bar";
      case xmb_effect::blur:
        return "blur";
    }
    return "unknown";
  }

  void record_effect_gpu(const GpuTimer::Report& report) {
    if (!report.have_samples) {
      return;
    }
    auto& accumulator =
        effect_gpu_[static_cast<std::size_t>(xmb_screen_.fx_state_index())];
    accumulator.sum_ms += report.total_ms * static_cast<double>(report.samples);
    accumulator.samples += report.samples;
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

  void log_effect_gpu() const {
    char text[1024];
    int used = std::snprintf(text, sizeof(text),
                             "[OpenXMB] fx gpu avg ms:");
    bool any = false;
    for (std::size_t index = 0; index < effect_gpu_.size(); ++index) {
      const auto& accumulator = effect_gpu_[index];
      if (accumulator.samples == 0) {
        continue;
      }
      if (used <= 0 || static_cast<std::size_t>(used) >= sizeof(text)) {
        break;
      }
      const std::string_view name = openxmb::switch_port::fx_state_name_for(static_cast<int>(index));
      const int remaining = static_cast<int>(sizeof(text)) - used;
      if (remaining <= 1) {
        break;
      }
      used += std::snprintf(
          text + used, static_cast<std::size_t>(remaining), " %.*s=%.2fms(n=%llu)",
          static_cast<int>(name.size()), name.data(),
          accumulator.sum_ms / static_cast<double>(accumulator.samples),
          static_cast<unsigned long long>(accumulator.samples));
      any = true;
    }
    if (!any) {
      std::snprintf(text + (used > 0 ? used : 0),
                    sizeof(text) - static_cast<std::size_t>(used > 0 ? used : 0),
                    " n/a");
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
    xmb_screen_.resize(width, height);
    status_bar_.resize(width, height);
    log_line("[OpenXMB] drawable size changed: %dx%d -> %dx%d (scale=%s, "
             "target=%dx%d, offscreen=%s, xmb layout updated)",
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

  bool glass_enabled() const {
    return xmb_screen_.effect_enabled(xmb_effect::glass);
  }

  bool blur_enabled() const { return config_.blur != blur_quality::off; }

  // Offscreen rendering is only needed when the background has to be resampled
  // or post-processed: render scale below 1.0, the glass shader that refracts
  // the background FBO, or the blur passes. At scale 1.0 with both effects off
  // the background goes straight into the drawable and the full-screen blit
  // disappears.
  bool want_offscreen() const {
    return current_scale() != 1.0f || glass_enabled() || blur_enabled();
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
    // The FBO is the glass refraction source from the moment it exists. Bind
    // it before prepare_glass() can run in the same toggle; otherwise
    // glass_ready() is false and the icon materials are never prepared.
    renderer_.set_glass_background(render_target_);
    if (render_target_.width() != old_width ||
        render_target_.height() != old_height) {
      log_line("[OpenXMB] offscreen FBO %dx%d ready (scale=%s, glass=%s, "
               "blur=%s)",
               render_target_.width(), render_target_.height(),
               kRenderScales[scale_index_].label,
               glass_enabled() ? "on" : "off",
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

  // Stage V6: account service is only needed for the profile applets. It stays
  // initialised for the session; a failure is logged once and the Users items
  // simply report the same error instead of silently doing nothing.
  bool ensure_account() {
    if (account_ready_) {
      return true;
    }
    const Result result = accountInitialize(AccountServiceType_Application);
    account_ready_ =
        R_SUCCEEDED(result) ||
        result == MAKERESULT(Module_Libnx, LibnxError_AlreadyInitialized);
    log_line("[OpenXMB] accountInitialize: 0x%08x (%s)", result,
             account_ready_ ? "ready" : "failed");
    return account_ready_;
  }

  // The profile applets need a concrete AccountUid. The preselected user is the
  // one the launcher flow started with; the last-opened user is the fallback.
  bool current_account_user(AccountUid *out) {
    if (out == nullptr || !ensure_account()) {
      return false;
    }
    *out = {};
    if (R_SUCCEEDED(accountGetPreselectedUser(out)) &&
        accountUidIsValid(out)) {
      return true;
    }
    *out = {};
    if (R_SUCCEEDED(accountGetLastOpenedUser(out)) && accountUidIsValid(out)) {
      return true;
    }
    log_line("[OpenXMB] account: no selectable user");
    return false;
  }

  // Stage V5/V6: background and music follow the highlighted Game or Music row.
  // Called once per input pass, so the expensive work (texture upload, music
  // decode) happens only when the selection or rail actually changes. Game
  // changes deliberately do not restart the background fade: the screen must
  // never darken while the user browses titles.
  void update_title_media() {
    const std::size_t category = xmb_screen_.active_category_index();
    const bool on_game = category == kGamesCategoryIndex;
    const bool on_music = category == kMusicCategoryIndex;
    const std::uint64_t application_id =
        on_game ? xmb_screen_.selected_application_id() : 0;
    const std::string_view track =
        on_music ? xmb_screen_.selected_track_path() : std::string_view{};

    // Stage V7: a background download may finish after the selection changed.
    // Apply it only while the same Game row is still highlighted, and never
    // over a user-supplied background.
    std::uint64_t ready_id = 0;
    char ready_path[512] = {};
    if (steamgriddb_take_ready(ready_id, ready_path, sizeof(ready_path))) {
      if (on_game && application_id != 0 && ready_id == application_id &&
          config_.steamgriddb_artwork &&
          title_art_source_ != title_art_source::user) {
        openxmb::render::texture ready_texture{};
        if (renderer_.load_texture(ready_path, ready_texture)) {
          renderer_.destroy_texture(title_background_);
          title_background_ = std::move(ready_texture);
          title_background_active_ = true;
          title_art_source_ = title_art_source::steamgriddb;
          log_line("[OpenXMB] media: SteamGridDB art %016llx -> %s",
                   static_cast<unsigned long long>(application_id),
                   ready_path);
        } else {
          log_line("[OpenXMB] media: SteamGridDB art failed to load: %s",
                   ready_path);
        }
      }
    }

    if (on_game == title_media_on_game_ &&
        on_music == title_media_on_music_ &&
        application_id == title_media_id_ && track == title_media_track_) {
      return;
    }
    title_media_on_game_ = on_game;
    title_media_on_music_ = on_music;
    title_media_id_ = application_id;
    title_media_track_ = track;

    if ((!on_game || application_id == 0) && title_background_active_) {
      title_background_active_ = false;
      title_art_source_ = title_art_source::none;
      renderer_.destroy_texture(title_background_);
      log_line("[OpenXMB] media: left Game, configured background restored");
    }

    if (on_game && application_id != 0) {
      char path[512] = {};
      renderer_.destroy_texture(title_background_);
      title_background_active_ = false;
      title_art_source_ = title_art_source::none;

      // A user image is authoritative; otherwise cached SteamGridDB hero
      // artwork. The square NACP icon / fake cover is no longer scaled up to
      // fill the frame, so the wave background stays clean when no wide art is
      // available.
      bool user_art = false;
      if (resolve_title_background(application_id, path, sizeof(path))) {
        user_art = true;
        if (renderer_.load_texture(path, title_background_)) {
          title_background_active_ = true;
          title_art_source_ = title_art_source::user;
          log_line("[OpenXMB] media: background %016llx -> %s",
                   static_cast<unsigned long long>(application_id), path);
        } else {
          log_line("[OpenXMB] media: background failed to load: %s", path);
        }
      }
      if (!title_background_active_ && config_.steamgriddb_artwork &&
          resolve_steamgriddb_art(application_id, path, sizeof(path))) {
        if (renderer_.load_texture(path, title_background_)) {
          title_background_active_ = true;
          title_art_source_ = title_art_source::steamgriddb;
          log_line("[OpenXMB] media: SteamGridDB cache %016llx -> %s",
                   static_cast<unsigned long long>(application_id), path);
        } else {
          log_line("[OpenXMB] media: SteamGridDB cache failed: %s", path);
        }
      }
      if (!user_art && config_.steamgriddb_artwork) {
        const std::string_view title = xmb_screen_.selected_item_label();
        char title_name[256] = {};
        std::snprintf(title_name, sizeof(title_name), "%.*s",
                      static_cast<int>(title.size()), title.data());
        steamgriddb_request(application_id, title_name);
      }

      if (resolve_title_music(application_id, path, sizeof(path))) {
        music_play(path);
      } else {
        music_stop();
      }
      return;
    }

    if (on_music) {
      if (!track.empty()) {
        char path[512] = {};
        std::snprintf(path, sizeof(path), "%.*s",
                      static_cast<int>(track.size()), track.data());
        music_play(path);
      } else {
        music_stop();
      }
      return;
    }

    music_stop();
  }

  // One short UI cue per confirmed action. Launch-like verbs use the longer
  // "launch" cue; leaving the app uses the cancel cue, everything else "ok".
  static ui_sound sound_for_action(item_action action) {
    switch (action) {
      case item_action::launch_title:
      case item_action::open_album:
      case item_action::open_controller_settings:
      case item_action::launch_home:
      case item_action::select_user:
      case item_action::create_user:
      case item_action::edit_user_icon:
      case item_action::edit_user_nickname:
      case item_action::play_track:
      case item_action::open_browser:
        return ui_sound::launch;
      case item_action::exit_app:
        return ui_sound::cancel;
      default:
        return ui_sound::ok;
    }
  }

  // Stage V2: menu items now carry a real action. The cycles reuse the same
  // helpers as the controller hotkeys, so a menu press and a shortcut press
  // behave identically and both persist the option.
  void dispatch_item_action(item_action action) {
    switch (action) {
      case item_action::none:
        break;
      case item_action::cycle_background:
        cycle_background_mode();
        break;
      case item_action::cycle_blur:
        cycle_blur_quality();
        break;
      case item_action::cycle_day_night:
        cycle_day_night();
        break;
      case item_action::cycle_render_scale:
        cycle_render_scale();
        break;
      case item_action::cycle_month:
        cycle_month();
        break;
      // V10.6: these are value actions; the options panel applies them through
      // apply_menu_value(). They never reach the one-shot dispatch path.
      case item_action::cycle_wave_speed:
      case item_action::cycle_wave_amplitude:
      case item_action::cycle_wave_layers:
      case item_action::toggle_steamgriddb:
      case item_action::cycle_original_glow:
      case item_action::cycle_original_speed:
      case item_action::toggle_original_ribbon:
      case item_action::toggle_original_sparkles:
      case item_action::cycle_status_style:
        break;
      case item_action::open_theme_settings: {
        if (xmb_screen_.select_category(kThemeCategoryIndex)) {
          refresh_menu_selection();
          sync_context_menu();
          ui_sounds_play(ui_sound::notice);
          log_line("[OpenXMB] XMB settings -> Theme Settings rail");
        }
        break;
      }
      case item_action::toggle_status_bar:
        toggle_effect(xmb_effect::status_bar);
        break;
      case item_action::toggle_hints:
        toggle_hints();
        break;
      case item_action::toggle_glass:
        toggle_effect(xmb_effect::glass);
        break;
      case item_action::toggle_motion:
        config_.reduced_motion = !config_.reduced_motion;
        save_app_config(config_);
        log_line("[OpenXMB] motion -> %s",
                 config_.reduced_motion ? "reduced" : "normal");
        break;
      case item_action::launch_title: {
        const std::uint64_t application_id =
            xmb_screen_.selected_application_id();
        if (application_id == 0) {
          log_line("[OpenXMB] launch: selected row has no application id");
          break;
        }
        // Stage V4: only available with AppletType_*Application, or
        // AppletType_LibraryApplet on 5.0.0+ (hbmenu runs as a library applet).
        const Result launch =
            appletRequestLaunchApplication(application_id, nullptr);
        log_line("[OpenXMB] launch: %016llx -> 0x%08x",
                 static_cast<unsigned long long>(application_id), launch);
        if (R_SUCCEEDED(launch)) {
          exit_reason_ = "launch title";
          exit_requested_ = true;
        }
        break;
      }
      case item_action::open_album: {
        const Result result = albumLaShowAllAlbumFiles();
        log_line("[OpenXMB] album: ShowAllAlbumFiles -> 0x%08x", result);
        break;
      }
      case item_action::open_controller_settings: {
        HidLaControllerSupportArg arg;
        hidLaCreateControllerSupportArg(&arg);
        const Result result = hidLaShowControllerSupport(nullptr, &arg);
        log_line("[OpenXMB] controller: ShowControllerSupport -> 0x%08x",
                 result);
        break;
      }
      case item_action::launch_home: {
        // There is no public "open System Settings" applet on retail: the
        // settings UI lives inside qlaunch (HOME). appletRequestLaunchApplication
        // cannot start qlaunch because qlaunch is a system applet, not an
        // application. The correct route depends on how hbmenu started us:
        //   * Album/hbmenu applet mode -> library applet: qlaunch accepts the
        //     RequestHomeMenu command through the general channel.
        //   * title-takeover application mode -> ask AM to press HOME.
        const AppletType applet_type = appletGetAppletType();
        Result result = 0;
        const char* route = "";
        if (applet_type == AppletType_LibraryApplet) {
          route = "libappletRequestHomeMenu";
          result = libappletRequestHomeMenu();
        } else {
          route = "appletPerformSystemButtonPressingIfInFocus(HOME)";
          result = appletPerformSystemButtonPressingIfInFocus(
              AppletSystemButtonType_HomeButtonShortPressing);
        }
        log_line("[OpenXMB] home: %s -> 0x%08x (applet type %d)", route,
                 result, static_cast<int>(applet_type));
        // Do not exit here: HOME is an overlay/suspend transition. Exiting the
        // process while qlaunch opens would race the transition and can drop
        // the user back into hbmenu instead of HOME.
        break;
      }
      case item_action::select_user: {
        AccountUid selected{};
        PselUserSelectionSettings settings{};
        const Result result = pselShowUserSelector(&selected, &settings);
        log_line("[OpenXMB] users: selector -> 0x%08x uid=%016llx%016llx",
                 result, static_cast<unsigned long long>(selected.uid[0]),
                 static_cast<unsigned long long>(selected.uid[1]));
        if (R_SUCCEEDED(result) && accountUidIsValid(&selected)) {
          active_user_ = selected;
        }
        break;
      }
      case item_action::create_user: {
        const Result result = pselShowUserCreator();
        log_line("[OpenXMB] users: creator -> 0x%08x", result);
        break;
      }
      case item_action::edit_user_icon: {
        AccountUid user{};
        if (current_account_user(&user)) {
          const Result result = pselShowUserIconEditor(user);
          log_line("[OpenXMB] users: icon editor -> 0x%08x", result);
        }
        break;
      }
      case item_action::edit_user_nickname: {
        AccountUid user{};
        if (current_account_user(&user)) {
          const Result result = pselShowUserNicknameEditor(user);
          log_line("[OpenXMB] users: nickname editor -> 0x%08x", result);
        }
        break;
      }
      case item_action::play_track: {
        const std::string_view track = xmb_screen_.selected_track_path();
        if (track.empty()) {
          log_line("[OpenXMB] music: selected row has no track");
          break;
        }
        char path[512] = {};
        std::snprintf(path, sizeof(path), "%.*s", static_cast<int>(track.size()),
                      track.data());
        music_play(path);
        log_line("[OpenXMB] music: play %s", path);
        break;
      }
      case item_action::open_browser: {
        WebCommonConfig config;
        WebCommonReply reply;
        Result result = webPageCreate(&config, "https://www.nintendo.com/");
        if (R_SUCCEEDED(result)) {
          result = webConfigSetWhitelist(&config, "^http*");
        }
        if (R_SUCCEEDED(result)) {
          result = webConfigShow(&config, &reply);
        }
        WebExitReason reason = WebExitReason_UnknownE;
        if (R_SUCCEEDED(result)) {
          const Result reply_result = webReplyGetExitReason(&reply, &reason);
          log_line("[OpenXMB] browser: exit reason 0x%x (read 0x%08x)",
                   static_cast<unsigned>(reason), reply_result);
        } else {
          log_line("[OpenXMB] browser: web applet -> 0x%08x", result);
        }
        break;
      }
      case item_action::set_steamgriddb_key: {
        // The API needs a personal key; typing it on the console is the only
        // practical way to enable the provider without removing the SD card.
        // The software keyboard is a system applet, so this runs on the input
        // path, never in the render loop.
        char entered[sizeof(config_.steamgriddb_key)] = {};
        SwkbdConfig keyboard;
        Result result = swkbdCreate(&keyboard, 0);
        if (R_SUCCEEDED(result)) {
          swkbdConfigMakePresetDefault(&keyboard);
          swkbdConfigSetHeaderText(&keyboard, "SteamGridDB API key");
          swkbdConfigSetGuideText(
              &keyboard,
              "steamgriddb.com > Profile > Preferences > API key");
          swkbdConfigSetInitialText(&keyboard, config_.steamgriddb_key);
          swkbdConfigSetStringLenMax(
              &keyboard,
              static_cast<u32>(sizeof(config_.steamgriddb_key) - 1));
          result = swkbdShow(&keyboard, entered, sizeof(entered));
          swkbdClose(&keyboard);
        }
        log_line("[OpenXMB] steamgriddb: key entry -> 0x%08x", result);
        if (R_SUCCEEDED(result)) {
          std::snprintf(config_.steamgriddb_key,
                        sizeof(config_.steamgriddb_key), "%s", entered);
          save_app_config(config_);
          steamgriddb_shutdown();
          steamgriddb_initialize(config_.steamgriddb_key);
        }
        break;
      }
      case item_action::exit_app:
        exit_reason_ = "menu exit";
        exit_requested_ = true;
        log_line("[OpenXMB] exit requested from the Power menu");
        break;
    }
  }

  void handle_nav(xmb_nav action) {
    // While the options panel is open it owns the D-pad and A/B: Up/Down move
    // between values, Left/Right also step values, A confirms, B closes.
    if (menu_open_ && xmb_screen_.context_menu_open()) {
      switch (action) {
        case xmb_nav::item_previous:
        case xmb_nav::category_previous:
          menu_step(-1);
          return;
        case xmb_nav::item_next:
        case xmb_nav::category_next:
          menu_step(1);
          return;
        case xmb_nav::activate:
          menu_activate();
          return;
        case xmb_nav::back:
          close_context_menu();
          return;
      }
    }

    // Settings: Up/Down move between rows, A opens the values for the focused
    // row, Left/Right (or the bumpers) change category. Nothing is ambient.
    if (settings_category_active()) {
      switch (action) {
        case xmb_nav::item_previous:
        case xmb_nav::item_next: {
          const bool changed = xmb_screen_.navigate(action);
          if (changed) {
            ui_sounds_play(action == xmb_nav::item_previous ? ui_sound::up
                                                            : ui_sound::down);
            refresh_menu_selection();
            const auto label = xmb_screen_.selected_item_label();
            log_line("[OpenXMB] xmb: item %zu/%zu \"%.*s\"",
                     xmb_screen_.selected_item_index() + 1,
                     xmb_screen_.item_count(), static_cast<int>(label.size()),
                     label.data());
          }
          return;
        }
        case xmb_nav::activate: {
          const item_action selected = xmb_screen_.selected_item_action();
          // One-shot rows (XMB Settings, Controller Settings) act on the first
          // A; value rows open their options column.
          if (!is_value_action(selected) &&
              action_option_count(selected) == 1) {
            ui_sounds_play(sound_for_action(selected));
            dispatch_item_action(selected);
            return;
          }
          open_context_menu();
          return;
        }
        case xmb_nav::back:
          ui_sounds_play(ui_sound::cancel);
          log_line("[OpenXMB] xmb: B back at root (category=%zu item=%zu)",
                   xmb_screen_.active_category_index() + 1,
                   xmb_screen_.selected_item_index() + 1);
          return;
        case xmb_nav::category_previous:
        case xmb_nav::category_next:
          break;
      }
    }

    const bool changed = xmb_screen_.navigate(action);
    if (changed) {
      refresh_menu_selection();
    }
    sync_context_menu();
    switch (action) {
      case xmb_nav::category_previous:
      case xmb_nav::category_next:
        if (changed) {
          ui_sounds_play(action == xmb_nav::category_previous ? ui_sound::up
                                                              : ui_sound::down);
          wave_pulse_start_seconds_ = current_elapsed_seconds();
          const auto label = xmb_screen_.active_category_label();
          log_line("[OpenXMB] xmb: category %zu/%zu \"%.*s\"",
                   xmb_screen_.active_category_index() + 1,
                   xmb_screen_.category_count(), static_cast<int>(label.size()),
                   label.data());
        }
        break;
      case xmb_nav::item_previous:
      case xmb_nav::item_next:
        if (changed) {
          ui_sounds_play(action == xmb_nav::item_previous ? ui_sound::up
                                                          : ui_sound::down);
          const auto label = xmb_screen_.selected_item_label();
          log_line("[OpenXMB] xmb: item %zu/%zu \"%.*s\"",
                   xmb_screen_.selected_item_index() + 1,
                   xmb_screen_.item_count(), static_cast<int>(label.size()),
                   label.data());
        }
        break;
      case xmb_nav::activate: {
        const auto action = xmb_screen_.selected_item_action();
        const auto label = xmb_screen_.selected_item_label();
        ui_sounds_play(sound_for_action(action));
        log_line("[OpenXMB] xmb: A select category=%zu item=%zu \"%.*s\" "
                 "action=%d",
                 xmb_screen_.active_category_index() + 1,
                 xmb_screen_.selected_item_index() + 1,
                 static_cast<int>(label.size()), label.data(),
                 static_cast<int>(action));
        dispatch_item_action(action);
        break;
      }
      case xmb_nav::back:
        ui_sounds_play(ui_sound::cancel);
        log_line("[OpenXMB] xmb: B back at root (category=%zu item=%zu)",
                 xmb_screen_.active_category_index() + 1,
                 xmb_screen_.selected_item_index() + 1);
        break;
    }
  }

  // D-pad left/right (and the stick) changes the value while the options panel
  // is open and moves between categories everywhere else.
  void handle_horizontal(int direction) {
    if (direction == 0) {
      return;
    }
    if (menu_open_ && xmb_screen_.context_menu_open()) {
      menu_step(direction < 0 ? -1 : 1);
    } else if (direction < 0) {
      handle_nav(xmb_nav::category_previous);
    } else {
      handle_nav(xmb_nav::category_next);
    }
  }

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

    // Use only the dominant axis so a diagonal push cannot skip two levels at
    // once. Up is negative in SDL; down moves to the next item.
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
          handle_horizontal(horizontal);
        } else if (vertical < 0) {
          handle_nav(xmb_nav::item_previous);
        } else {
          handle_nav(xmb_nav::item_next);
        }
        stick_next_repeat_seconds_ =
            now_seconds + kNavigationRepeatIntervalSeconds;
      }
      return;
    }

    stick_direction_x_ = horizontal;
    stick_direction_y_ = vertical;
    if (horizontal != 0) {
      handle_horizontal(horizontal);
    } else if (vertical < 0) {
      handle_nav(xmb_nav::item_previous);
    } else if (vertical > 0) {
      handle_nav(xmb_nav::item_next);
    }
    stick_next_repeat_seconds_ =
        now_seconds + kNavigationRepeatInitialDelaySeconds;
  }

  // Additive halos into the current target (offscreen FBO when the render
  // scale path is active, so the glass shader refracts them as well). The XMB
  // layout follows the target size for the duration of the pass.
  void draw_effects_into(int target_width, int target_height) {
    if (boot_ui_hidden()) {
      // The desktop menu is multiplied by startup ui_reveal (zero here), so
      // its halos are invisible too.
      return;
    }
    xmb_screen_.resize(target_width, target_height);
    gpu_timer_.begin_stage(gpu_stage::effects);
    xmb_screen_.render(xmb_render_stage::effects, renderer_);
    gpu_timer_.end_stage(gpu_stage::effects);
    xmb_screen_.resize(drawable_width_, drawable_height_);
  }

  void draw_overlay() {
    // Two passes on the default framebuffer, each timed by its own GPU query.
    // The status-bar glass frame is rounded-pass work; its clock, battery and
    // button glyphs are UI work. Startup identity/warning hide both, matching
    // the desktop menu alpha (ui_reveal == 0).
    const bool ui_hidden = boot_ui_hidden();
    // Inline row values mirror the saved config; refresh before any pass reads
    // the snapshot (the effects pass draws the focused-row glow only).
    refresh_action_values();
    // PS3 XMB hides the top-right clock while the Options column is open, so
    // the whole status-bar layer stays out of the way of the menu band.
    const bool menu_open = xmb_screen_.context_menu_open();
    // Bottom-right pill: the PS3 XMB prints the focused row's context action.
    // The full legend, when enabled, already carries it, so the pill is hidden
    // then (status_bar::render_content picks one or the other).
    status_bar_.set_context_hint(
        action_option_count(xmb_screen_.selected_item_action()) > 0);
    gpu_timer_.begin_stage(gpu_stage::rounded);
    if (!ui_hidden) {
      if (!menu_open) {
        status_bar_.render_frame(renderer_);
      }
      xmb_screen_.render(xmb_render_stage::rounded, renderer_);
    }
    gpu_timer_.end_stage(gpu_stage::rounded);

    gpu_timer_.begin_stage(gpu_stage::ui);
    if (!ui_hidden) {
      xmb_screen_.render(xmb_render_stage::ui, renderer_);
      if (!menu_open) {
        status_bar_.render_content(renderer_);
      }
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
      xmb_screen_.shutdown(renderer_);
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
    steamgriddb_shutdown();
    ui_sounds_shutdown();
    music_shutdown();
    if (account_ready_) {
      accountExit();
      account_ready_ = false;
    }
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
  xmb_screen xmb_screen_{};
  GpuTimer gpu_timer_{};
  std::array<EffectGpuAccumulator, 32> effect_gpu_{};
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
  xmb_background background_mode_ = xmb_background::original;
  // Stage V5: user image for the highlighted Game row (empty when the title has
  // no per-game/global background).
  openxmb::render::texture title_background_{};
  bool title_background_active_ = false;
  title_art_source title_art_source_ = title_art_source::none;
  std::uint64_t title_media_id_ = 0;
  bool title_media_on_game_ = false;
  // Stage V6: Music rail hover state and the account/applet session flags.
  bool title_media_on_music_ = false;
  std::string_view title_media_track_{};
  bool account_ready_ = false;
  AccountUid active_user_{};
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
  // Stage V8: right-side Options menu. `menu_open_` is the explicit '+' focus
  // outside Settings; Settings shows the panel by selection, so its open state
  // is derived in sync_context_menu().
  bool menu_open_ = false;
  int menu_selected_ = 0;
  // V10.10: pending-changes/Apply model for value rows. The snapshot is taken
  // when the options column opens; A commits the preview to config.txt and B
  // restores the snapshot.
  settings_snapshot settings_snapshot_{};
  bool settings_snapshot_valid_ = false;
  bool settings_dirty_ = false;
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
