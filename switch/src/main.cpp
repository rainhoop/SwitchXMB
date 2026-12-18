// SwitchXMB: application shell.
//
// Owns the window, the GL context, the pads and the frame loop. Everything the
// user sees is drawn by xmb::Launcher; everything the console does goes
// through platform_switch.cpp.

#include "gpu_timer.hpp"
#include "launcher/settings.hpp"
#include "log.hpp"
#include "memory_stats.hpp"
#include "platform_switch.hpp"
#include "text_renderer.hpp"

#include <GLES3/gl3.h>
#include <SDL2/SDL.h>
#include <SDL2/SDL_image.h>
#include <switch.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <memory>

extern "C" u32 __nx_applet_exit_mode;

import xmb.render;
import xmb.launcher;

namespace {

struct Size {
  int width;
  int height;
};

Size output_size() {
  return appletGetOperationMode() == AppletOperationMode_Console ? Size{1920, 1080}
                                                                 : Size{1280, 720};
}

// Turns pad state into presses with key repeat. Directions come from both
// sticks and the D-pad; sideways Joy-Cons report through the same bits.
class Pad {
 public:
  Pad() {
    padConfigureInput(8, HidNpadStyleSet_NpadStandard);
    padInitializeAny(&pad_);
    hidInitializeTouchScreen();
    padUpdate(&pad_);  // a button held since hbmenu is not a press
    last_ = padGetButtons(&pad_);
    ignore_ = last_;
  }

  void poll(xmb::Launcher& launcher, double dt) {
    padUpdate(&pad_);
    u64 now = padGetButtons(&pad_);
    ignore_ &= now;
    now &= ~ignore_;
    for (std::size_t i = 0; i < kMap.size(); ++i) {
      const auto& [mask, button, repeats] = kMap[i];
      const bool held = (now & mask) != 0;
      Hold& hold = holds_[i];
      if (!held) {
        hold = {};
        continue;
      }
      if (!hold.down) {
        hold = {true, 0.34, 0};
        launcher.press(button, 0);
        continue;
      }
      if (!repeats) continue;
      hold.wait -= dt;
      if (hold.wait > 0.0) continue;
      ++hold.count;
      hold.wait = hold.count > 6 ? 0.065 : 0.1;
      launcher.press(button, hold.count);
    }
    last_ = now;
    poll_touch(launcher);
  }

  // System windows swallow the release of the button that opened them.
  void forget() {
    padUpdate(&pad_);
    ignore_ = padGetButtons(&pad_);
    holds_ = {};
  }

 private:
  struct Map {
    u64 mask;
    xmb::Button button;
    bool repeats;
  };
  struct Hold {
    bool down = false;
    double wait = 0.0;
    int count = 0;
  };
  static constexpr std::array<Map, 14> kMap{{
      {HidNpadButton_AnyUp, xmb::Button::up, true},
      {HidNpadButton_AnyDown, xmb::Button::down, true},
      {HidNpadButton_AnyLeft, xmb::Button::left, true},
      {HidNpadButton_AnyRight, xmb::Button::right, true},
      {HidNpadButton_A, xmb::Button::a, false},
      {HidNpadButton_B, xmb::Button::b, false},
      {HidNpadButton_X, xmb::Button::x, false},
      {HidNpadButton_Y, xmb::Button::y, false},
      {HidNpadButton_L, xmb::Button::l, true},
      {HidNpadButton_R, xmb::Button::r, true},
      {HidNpadButton_ZL, xmb::Button::zl, true},
      {HidNpadButton_ZR, xmb::Button::zr, true},
      {HidNpadButton_Plus, xmb::Button::plus, false},
      {HidNpadButton_Minus, xmb::Button::minus, false},
  }};

  void poll_touch(xmb::Launcher& launcher) {
    HidTouchScreenState state{};
    if (hidGetTouchScreenStates(&state, 1) == 0) return;
    if (state.count > 0) {
      x_ = static_cast<float>(state.touches[0].x) / 1280.0f;
      y_ = static_cast<float>(state.touches[0].y) / 720.0f;
      launcher.touch(touching_ ? xmb::Touch::move : xmb::Touch::down, x_, y_);
      touching_ = true;
    } else if (touching_) {
      touching_ = false;
      launcher.touch(xmb::Touch::up, x_, y_);
    }
  }

  PadState pad_{};
  u64 last_ = 0;
  u64 ignore_ = 0;
  std::array<Hold, kMap.size()> holds_{};
  bool touching_ = false;
  float x_ = 0.0f;
  float y_ = 0.0f;
};

SDL_GLContext create_context(SDL_Window* window) {
  for (const int minor : {2, 1, 0}) {
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, minor);
    if (SDL_GLContext context = SDL_GL_CreateContext(window)) return context;
    log_line("[xmb] OpenGL ES 3.%d: %s", minor, SDL_GetError());
  }
  return nullptr;
}

void resize_window(SDL_Window* window, SDL_GLContext context, Size& size) {
  size = output_size();
  SDL_SetWindowSize(window, size.width, size.height);
  SDL_GL_MakeCurrent(window, context);
  SDL_GL_SetSwapInterval(1);
  SDL_GL_GetDrawableSize(window, &size.width, &size.height);
  log_line("[xmb] output %dx%d", size.width, size.height);
}

// The frame loop. Returns when the user leaves or the system closes the app.
void run(SDL_Window* window, SDL_GLContext context, Size size,
         xmb::render::renderer& renderer, xmb::Launcher& launcher, xmb::HomeShell& home) {
  Pad pad;
  GpuTimer gpu;
  gpu.init();
  MemoryStats memory;
  memory_stats_init(memory);

  AppletOperationMode mode = appletGetOperationMode();
  const double ticks_to_seconds = 1.0 / static_cast<double>(armGetSystemTickFreq());
  u64 last = armGetSystemTick();
  double second = 0.0;
  double worst = 0.0;
  int frames = 0;
  int late = 0;
  int seconds = 0;

  int drawn = 0;
  bool asleep = false;
  double busy = 0.0;  // CPU time of the frames
  const u64 opened = armGetSystemTick();

  while (appletMainLoop() && !launcher.exit_requested() && !home.leaving()) {
    home.poll();
    if (home.sleeping()) {
      if (!asleep) {  // the first picture after waking up is the lock screen
        asleep = true;
        launcher.lock();
        launcher.render();
        SDL_GL_SwapWindow(window);
        log_line("[xmb] going to sleep");
      }
      svcSleepThread(30'000'000);
      continue;
    }
    if (asleep) log_line("[xmb] awake");
    asleep = false;
    const u64 now = armGetSystemTick();
    const double elapsed = static_cast<double>(now - last) * ticks_to_seconds;
    last = now;
    SDL_PumpEvents();
    SDL_FlushEvents(SDL_FIRSTEVENT, SDL_LASTEVENT);

    if (const AppletOperationMode next = appletGetOperationMode(); next != mode) {
      mode = next;
      resize_window(window, context, size);
      launcher.resize(size.width, size.height);
    }

    // A long gap means a system window was open: nothing to catch up on.
    if (elapsed > 0.5) pad.forget();
    pad.poll(launcher, std::min(elapsed, 0.1));
    launcher.update(std::min(elapsed, 0.1));

    gpu.begin_frame();
    gpu.begin_stage(gpu_stage::ui);
    launcher.render();
    gpu.end_stage(gpu_stage::ui);
    gpu.end_frame();
    busy += static_cast<double>(armGetSystemTick() - now) * ticks_to_seconds;
    SDL_GL_SwapWindow(window);
    if (++drawn == 20) {
      home.ready();
      log_line("[xmb] on the screen after %.1f s", static_cast<double>(armGetSystemTick() - opened) * ticks_to_seconds);
    }

    if (elapsed > 0.5) continue;
    second += elapsed;
    worst = std::max(worst, elapsed);
    ++frames;
    if (elapsed > 0.019) ++late;
    if (second < 1.0) continue;
    const double average = second * 1000.0 / frames;
    launcher.report_frame_time(average, static_cast<double>(late) / frames);
    // A line every ten seconds, and whenever frames were late.
    if (seconds++ % 10 == 0 || average > 18.0) {
      const GpuTimer::Report report = gpu.take_report();
      memory_stats_sample(memory);
      log_line("[xmb] %.1f fps, worst frame %.1f ms, cpu %.2f ms, gpu %.2f ms, draw calls %d, "
               "background %d%%, memory %llu/%llu MB, at %s",
               frames / second, worst * 1000.0, busy * 1000.0 / frames, report.total_ms, renderer.draw_calls(),
               launcher.background_percent(), static_cast<unsigned long long>(memory.used >> 20),
               static_cast<unsigned long long>(memory.total >> 20), launcher.describe().c_str());
    }
    second = worst = busy = 0.0;
    frames = 0;
    late = 0;
  }
  gpu.shutdown();
}

// What the user chose starts when this process is gone. Cleaning up may wait
// for a network call; the system takes everything back anyway.
void leave_soon() {
  static Thread thread;
  const auto wait = [](void*) {
    svcSleepThread(1'200'000'000);
    log_line("[xmb] leaving without the rest of the clean-up");
    log_flush();
    svcExitProcess();
  };
  if (R_SUCCEEDED(threadCreate(&thread, wait, nullptr, nullptr, 0x4000, 0x2B, -2))) threadStart(&thread);
}

int start(const char* self, bool home) {
  if (R_FAILED(romfsInit())) {
    log_line("[xmb] romfs unavailable");
    return 1;
  }
  xmb::migrate_legacy_data();
  xmb::Settings settings;
  xmb::load_settings(settings);
  TextRenderer::prefer_system_font(settings.system_font != 0);

  if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO) != 0) {
    log_line("[xmb] SDL: %s", SDL_GetError());
    return 1;
  }
  IMG_Init(IMG_INIT_PNG | IMG_INIT_JPG);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_EGL, 1);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
  SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
  SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
  SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 0);

  Size size = output_size();
  SDL_Window* window = SDL_CreateWindow("SwitchXMB", 0, 0, size.width, size.height,
                                        SDL_WINDOW_OPENGL | SDL_WINDOW_SHOWN);
  SDL_GLContext context = window != nullptr ? create_context(window) : nullptr;
  int result = 1;
  if (context == nullptr) {
    log_line("[xmb] no window or OpenGL ES context: %s", SDL_GetError());
  } else {
    SDL_GL_SetSwapInterval(1);
    SDL_GL_GetDrawableSize(window, &size.width, &size.height);
    log_line("[xmb] output %dx%d, %s, %s", size.width, size.height,
             reinterpret_cast<const char*>(glGetString(GL_RENDERER)),
             reinterpret_cast<const char*>(glGetString(GL_VERSION)));
    // First picture at once: black beats the last frame of hbmenu.
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    SDL_GL_SwapWindow(window);

    xmb::render::renderer renderer;
    if (renderer.initialize()) {
      const std::unique_ptr<xmb::Platform> platform = xmb::make_switch_platform(self, home);
      xmb::Launcher launcher(*platform);
      if (launcher.initialize(renderer, size.width, size.height)) {
        run(window, context, size, renderer, launcher, xmb::home_shell(*platform));
        result = 0;
      }
      if (home && !xmb::home_shell(*platform).handing_over()) leave_soon();
      launcher.shutdown();
    }
    renderer.shutdown();
    SDL_GL_DeleteContext(context);
  }
  if (window != nullptr) SDL_DestroyWindow(window);
  IMG_Quit();
  SDL_Quit();
  romfsExit();
  return result;
}

}  // namespace

bool g_home = false;

// libnx and Mesa stop the program here when something is used wrongly, and
// Mesa takes the whole console down with it. Note the place (aarch64-none-elf-
// addr2line -e SwitchXMB.elf <offset>); as the HOME menu just leave, the
// service opens the menu again.
void stopped(const char* who, Result result, void* from) {
  extern __attribute__((visibility("hidden"))) char __start__;  // start of this .nro
  const auto place = reinterpret_cast<std::uintptr_t>(from) - reinterpret_cast<std::uintptr_t>(&__start__);
  log_line("[xmb] %s stopped the program: 0x%x at +0x%lx", who, result, static_cast<unsigned long>(place));
  log_flush();
  if (g_home) svcExitProcess();
}
extern "C" {
void diagAbortWithResult(Result result) {
  stopped("libnx", result, __builtin_return_address(0));
  svcBreak(BreakReason_Panic, reinterpret_cast<std::uintptr_t>(&result), sizeof(result));
  __builtin_unreachable();
}
[[noreturn]] void __real_fatalThrow(Result result);
[[noreturn]] void __wrap_fatalThrow(Result result) {
  stopped("the graphics driver", result, __builtin_return_address(0));
  __real_fatalThrow(result);
}
}

// Opened by the service of switch/home, not by a person with an odd argument.
bool opened_as_home_menu(int argc, char** argv) {
  if (argc < 2 || std::strcmp(argv[1], "--home") != 0) return false;
  AppletIdentityInfo caller{};
  return appletGetAppletType() == AppletType_LibraryApplet &&
         R_SUCCEEDED(appletGetCallerAppletIdentityInfo(&caller)) &&
         caller.appletId == AppletId_SystemAppletMenu;
}

int main(int argc, char** argv) {
  open_log();
  log_line("[xmb] SwitchXMB " XMB_VERSION);
  const bool home = opened_as_home_menu(argc, argv);
  if (home) {
    g_home = true;
    log_line("[xmb] running as the HOME menu");
    __nx_applet_exit_mode = 1;  // closing ends the window, not just this .nro
  } else if (argc > 1 && std::strcmp(argv[1], "--home") == 0) {
    log_line("[xmb] opened in the menu slot by something else");
    close_log();
    __nx_applet_exit_mode = 1;
    return 0;
  }
  const int result = start(argc > 0 ? argv[0] : nullptr, home);
  log_line("[xmb] closed with %d", result);
  close_log();
  return result;
}
