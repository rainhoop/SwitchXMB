// SwitchXMB: application shell.
//
// Owns the window, the GL context, the pads and the frame loop. Everything the
// user sees is drawn by xmb::Launcher; everything the console does goes
// through platform_switch.cpp.

#include "crash.hpp"
#include "gpu_timer.hpp"
#include "lasting.hpp"
#include "launcher/settings.hpp"
#include "log.hpp"
#include "start_switch.hpp"
#include "memory_stats.hpp"
#include "platform_switch.hpp"
#include "text_renderer.hpp"

#include <GLES3/gl3.h>
#include <SDL2/SDL.h>
#include <SDL2/SDL_image.h>
#include <switch.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <utility>
#include <new>
#include <optional>
#include <string>

extern "C" u32 __nx_applet_exit_mode;

import xmb.render;
import xmb.launcher;

namespace {

struct Size {
  int width;
  int height;
};

// How long opening took, stage by stage. Counts from the start of the process
// when the loader of the HOME menu says when that was.
u64 g_started = 0;

// The same in one line for the log of the service.
char g_times[400] = "opening, ms:";

// A game waits behind the menu. On some consoles everything froze at this point and the
// log ended too early to tell where (issue 3), so every step is kept on the card at once.
bool g_over_game = false;

void stage(const char* what) {
  const auto ms = static_cast<unsigned long long>(armTicksToNs(armGetSystemTick() - g_started) / 1'000'000);
  log_line("[start] %4llu ms: %s, %zu MB free", ms, what, heap_free() >> 20);
  const std::size_t used = std::strlen(g_times);
  std::snprintf(g_times + used, sizeof(g_times) - used, " %s %llu,", what, ms);
  if (g_over_game) log_keep();
}

// A few megabytes nobody uses. When an allocation fails anywhere they are given
// up, it is tried once more, and the frame loop makes room for new ones.
constexpr std::size_t kReserve = 4u << 20;
std::atomic<void*> g_reserve{nullptr};

void out_of_memory() {
  void* const reserve = g_reserve.exchange(nullptr);
  if (reserve == nullptr) throw std::bad_alloc();
  std::free(reserve);
}

// True when the reserve has been used since the last call.
bool keep_reserve() {
  if (g_reserve.load() != nullptr) return false;
  g_reserve = std::malloc(kReserve);
  return true;
}

// MHz of the graphics chip and of the memory, 0 = the system does not say.
struct Clocks {
  unsigned graphics = 0;
  unsigned memory = 0;
};
Clocks clocks() {
  Clocks out;
  if (R_FAILED(clkrstInitialize())) return out;
  const auto read = [](PcvModuleId id) {
    ClkrstSession session{};
    u32 hz = 0;
    if (R_FAILED(clkrstOpenSession(&session, id, 3))) return 0u;
    if (R_FAILED(clkrstGetClockRate(&session, &hz))) hz = 0;
    clkrstCloseSession(&session);
    return static_cast<unsigned>(hz / 1'000'000);
  };
  out.graphics = read(PcvModuleId_GPU);
  out.memory = read(PcvModuleId_EMC);
  clkrstExit();
  return out;
}

// A television gets 1920x1080. In place of the HOME menu that left 7 MB free and
// the menu closed (1.15.6), so there it is 1600x900, which the system enlarges.
Size output_size() {
  if (appletGetOperationMode() != AppletOperationMode_Console) return {1280, 720};
  return xmb::small_memory() ? Size{1600, 900} : Size{1920, 1080};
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
    launcher.hold_r((now & HidNpadButton_R) != 0);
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
    if (ignore_ != 0) log_line("[xmb] buttons held down, waiting for them: %llx", static_cast<unsigned long long>(ignore_));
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
  int quiet_until = 0;

  int drawn = 0;
  bool driver_short = false;  // the graphics driver lives on the reserve
  bool asleep = false;
  bool resting = false;
  bool unseen = false;  // opened right before the sleep: black until the console wakes up
  double busy = 0.0;  // CPU time of the frames
  // Ticks: whole frame, update, drawing, waiting for the screen, buttons, the
  // system before it, the service of the HOME menu.
  std::array<u64, 7> longest{};
  u64 ended = 0;  // the last frame

  while (appletMainLoop() && !launcher.exit_requested() && !home.leaving()) {
    const u64 began = armGetSystemTick();
    home.poll();
    const u64 polled = armGetSystemTick();
    if (drawn == 0) unseen = home.sleeping();
    if (drawn >= 20 && std::exchange(unseen, false)) log_line("[xmb] lock screen ready before the sleep");
    if (!unseen && home.sleeping()) {
      if (!asleep) {
        asleep = true;
        launcher.lock();
        launcher.render();  // black: what is behind it shows after waking up
        SDL_GL_SwapWindow(window);
        log_line("[xmb] going to sleep");
      }
      svcSleepThread(30'000'000);
      ended = 0;
      continue;
    }
    if (asleep) log_line("[xmb] awake");
    asleep = false;
    if (launcher.dark()) {  // music with the screen off: ten looks a second, no picture
      if (!resting) {
        resting = true;
        launcher.render();  // black
        SDL_GL_SwapWindow(window);
      }
      svcSleepThread(100'000'000);
      const u64 here = armGetSystemTick();
      const double passed = static_cast<double>(here - last) * ticks_to_seconds;
      last = here;
      SDL_PumpEvents();
      SDL_FlushEvents(SDL_FIRSTEVENT, SDL_LASTEVENT);
      pad.poll(launcher, std::min(passed, 0.15));
      launcher.update(passed);
      ended = 0;
      continue;
    }
    resting = false;
    const u64 now = armGetSystemTick();
    const double elapsed = static_cast<double>(now - last) * ticks_to_seconds;
    last = now;
    SDL_PumpEvents();
    SDL_FlushEvents(SDL_FIRSTEVENT, SDL_LASTEVENT);

    if (const AppletOperationMode next = appletGetOperationMode(); next != mode) {
      mode = next;
      // With little memory the new buffers of the screen left it in pieces too small
      // for a picture (1.15.7): the size stays, the system fits it to the screen.
      if (xmb::small_memory()) {
        log_line("[xmb] %s, the output stays %dx%d", next == AppletOperationMode_Console ? "docked" : "in the hands",
                 size.width, size.height);
      } else {
        resize_window(window, context, size);
        launcher.resize(size.width, size.height);
      }
    }

    // A long gap means a system window was open: nothing to catch up on.
    if (elapsed > 0.5) pad.forget();
    pad.poll(launcher, std::min(elapsed, 0.1));
    const u64 pressed = armGetSystemTick();
    launcher.update(std::min(elapsed, 0.1));
    const u64 updated = armGetSystemTick();

    gpu.begin_frame();
    gpu.begin_stage(gpu_stage::ui);
    if (unseen) launcher.lock();
    launcher.render();
    gpu.end_stage(gpu_stage::ui);
    gpu.end_frame();
    const u64 rendered = armGetSystemTick();
    busy += static_cast<double>(rendered - now) * ticks_to_seconds;
    SDL_GL_SwapWindow(window);
    // Where the time of the longest frame went.
    const u64 system = ended != 0 ? began - ended : 0;
    ended = armGetSystemTick();
    if (const u64 whole = ended - began + system; whole > longest[0]) {
      longest = {whole, updated - pressed, rendered - updated, ended - rendered, pressed - now, system, polled - began};
    }
    if (++drawn == 1) stage("first picture of the menu");
    if (drawn == 20) {
      stage("20 pictures");
      log_large_blocks();
      home.ready(g_times);
    }

    if (elapsed > 0.5) continue;
    second += elapsed;
    worst = std::max(worst, elapsed);
    ++frames;
    if (elapsed > 0.019) ++late;
    if (second < 1.0) continue;
    const HeapState heap = heap_state();
    const bool driver = heap.reserve_touched && !std::exchange(driver_short, heap.reserve_touched);
    driver_short = heap.reserve_touched;
    if (keep_reserve() || driver) {
      log_line("[xmb] the reserve of memory was used%s, %zu MB free, the largest piece %zu MB",
               driver ? " by the graphics driver" : "", heap.free >> 20, heap.largest >> 20);
      launcher.low_memory();
    }
    bool film_slow = false;
    const std::string film = launcher.film_speed(film_slow);
    launcher.watch_memory(heap.free, heap.largest);
    if (const unsigned tries = g_refusal.tries.exchange(0); tries != 0) {
      log_line("[mem] the driver was refused %u KB: %d, tries %u, in vain %u, %zu MB free, the largest piece %zu MB",
               g_refusal.size.load() >> 10, g_refusal.code.load(), tries, g_refusal.lost.load(), heap.free >> 20, heap.largest >> 20);
    }
    g_free_heap = heap.free;
    const double average = second * 1000.0 / frames;
    const GpuTimer::Report report = gpu.take_report();
    launcher.report_frame_time(average, static_cast<double>(late) / frames, report.have_samples ? report.total_ms : -1.0);
    // A line every minute, every ten seconds while frames are late.
    const std::string step = launcher.slowest_step(false), part = launcher.slowest_step(true);
    ++seconds;
    if (seconds == 2 || seconds % 60 == 0 || ((average > 18.0 || film_slow) && seconds >= quiet_until)) {
      quiet_until = seconds + 10;
      const Clocks now_at = clocks();
      const auto ms = [&](std::size_t i) { return static_cast<double>(longest[i]) * ticks_to_seconds * 1000.0; };
      log_line("[xmb] %.1f fps, worst frame %.1f ms (system %.0f, service %.0f, buttons %.0f, update %.0f%s, draw %.0f%s, screen %.0f), cpu %.2f ms, gpu %.2f ms, draw calls %d, "
               "background %d%%, free memory %llu MB (one piece %zu), pictures %llu MB, graphics at %u MHz, memory at %u MHz%s, at %s",
               frames / second, worst * 1000.0, ms(5), ms(6), ms(4), ms(1), step.c_str(), ms(2), part.c_str(), ms(3), busy * 1000.0 / frames, report.total_ms, renderer.draw_calls(),
               launcher.background_percent(), static_cast<unsigned long long>(g_free_heap.load() >> 20), heap.largest >> 20,
               static_cast<unsigned long long>(launcher.picture_bytes() >> 20), now_at.graphics, now_at.memory, film.c_str(), launcher.describe().c_str());
    }
    second = worst = busy = 0.0;
    longest = {};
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

// The console side of the launcher (a dozen services, the sound) gets ready on
// another core while this one makes the graphics.
class PlatformMaker {
 public:
  PlatformMaker(const char* self, bool home) : self_(self), home_(home), main_core_(svcGetCurrentProcessorNumber()) {
    u64 allowed = 0;
    if (R_FAILED(svcGetInfo(&allowed, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0))) return;
    const u32 others = static_cast<u32>(allowed) & ~(1U << main_core_);
    if (others == 0) return;
    const auto entry = [](void* self_pointer) { static_cast<PlatformMaker*>(self_pointer)->make(); };
    if (R_FAILED(threadCreate(&thread_, entry, this, nullptr, 0x40000, 0x2C, __builtin_ctz(others)))) return;
    running_ = R_SUCCEEDED(threadStart(&thread_));
    if (!running_) threadClose(&thread_);
  }
  ~PlatformMaker() { join(); }
  PlatformMaker(const PlatformMaker&) = delete;
  PlatformMaker& operator=(const PlatformMaker&) = delete;

  std::unique_ptr<xmb::Platform> take() {
    join();
    if (made_ == nullptr) make();
    return std::move(made_);
  }
  void discard() {  // after a failure: the sound closes before SDL does
    join();
    made_.reset();
  }

 private:
  void make() {
    try {
      made_ = xmb::make_switch_platform(self_, home_, main_core_);
    } catch (const std::bad_alloc&) {
      log_line("[xmb] no memory for the console side");
    }
  }
  void join() {
    if (!running_) return;
    threadWaitForExit(&thread_);
    threadClose(&thread_);
    running_ = false;
  }

  const char* self_;
  bool home_;
  u32 main_core_;
  Thread thread_{};
  bool running_ = false;
  std::unique_ptr<xmb::Platform> made_;
};

// Full processor speed while the menu opens, as games do when they load. The
// graphics run slower meanwhile, so it ends with the first frame.
class FastStart {
 public:
  // Not over a game: changing the speed of the processor there is the one unusual thing the
  // menu did right when those consoles froze.
  explicit FastStart(bool wanted) : on_(wanted && R_SUCCEEDED(appletSetCpuBoostMode(ApmCpuBoostMode_FastLoad))) {
    log_line("[start] processor boost: %s", on_ ? "on" : wanted ? "refused" : "left out, a game waits");
  }
  ~FastStart() { end(); }
  FastStart(const FastStart&) = delete;
  FastStart& operator=(const FastStart&) = delete;
  void end() {
    if (on_) log_line("[start] processor boost off: 0x%08x", appletSetCpuBoostMode(ApmCpuBoostMode_Normal));
    on_ = false;
  }

 private:
  bool on_;
};

int start(const char* self, bool home) {
  std::optional<LastingMemory> lasting(std::in_place);  // the graphics driver and the buffers of the window
  FastStart boost(!g_over_game);
  if (R_FAILED(romfsInit())) {
    log_line("[xmb] romfs unavailable");
    return 1;
  }
  xmb::migrate_legacy_data();
  xmb::Settings settings;
  xmb::load_settings(settings);
  TextRenderer::first_font(settings.system_font);

  if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO) != 0) {
    log_line("[xmb] SDL: %s", SDL_GetError());
    return 1;
  }
  IMG_Init(IMG_INIT_PNG | IMG_INIT_JPG);
  stage("SDL");
  PlatformMaker maker(self, home);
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
    stage("OpenGL");

    xmb::render::renderer renderer;
    const bool drawable = renderer.initialize();
    stage("renderer");
    const std::unique_ptr<xmb::Platform> platform = drawable ? maker.take() : nullptr;
    stage("services and sound");
    if (platform != nullptr) {
      xmb::Launcher launcher(*platform);
      if (launcher.initialize(renderer, size.width, size.height)) {
        stage("launcher");
        lasting.reset();
        boost.end();
        run(window, context, size, renderer, launcher, xmb::home_shell(*platform));
        result = 0;
      }
      if (home && !xmb::home_shell(*platform).handing_over()) leave_soon();
      launcher.shutdown();
    }
    renderer.shutdown();
    SDL_GL_DeleteContext(context);
  }
  maker.discard();
  if (window != nullptr) SDL_DestroyWindow(window);
  IMG_Quit();
  SDL_Quit();
  romfsExit();
  xmb::finish_update();
  return result;
}

}  // namespace

// Opened by the service of switch/home, not by a person with an odd argument.
bool opened_as_home_menu(int argc, char** argv) {
  if (argc < 2 || std::strcmp(argv[1], "--home") != 0) return false;
  AppletIdentityInfo caller{};
  return appletGetAppletType() == AppletType_LibraryApplet &&
         R_SUCCEEDED(appletGetCallerAppletIdentityInfo(&caller)) &&
         caller.appletId == AppletId_SystemAppletMenu;
}

int main(int argc, char** argv) {
  install_crash_handler();
  open_log();
  log_line("[xmb] SwitchXMB " XMB_VERSION);
  g_started = armGetSystemTick();
  if (argc > 4 && std::strcmp(argv[2], "--at") == 0) {
    const u64 started = std::strtoull(argv[3], nullptr, 16);
    const u64 loaded = std::strtoull(argv[4], nullptr, 16);
    if (started <= loaded && loaded <= g_started) {
      log_line("[start] program read in %llu ms",
               static_cast<unsigned long long>(armTicksToNs(loaded - started) / 1'000'000));
      g_started = started;
    }
  }
  stage("program running");
  if (clock_trouble() != 0) log_line("[start] no room in the time service: 0x%08x, the date is wrong for now", clock_trouble());
  const bool home = opened_as_home_menu(argc, argv);
  if (home) {
    log_line("[xmb] running as the HOME menu");
    g_over_game = xmb::game_behind();
    if (g_over_game) log_keep();
    __nx_applet_exit_mode = 1;  // closing ends the window, not just this .nro
  } else if (argc > 1 && std::strcmp(argv[1], "--home") == 0) {
    log_line("[xmb] opened in the menu slot by something else");
    close_log();
    remove_crash_handler();
    __nx_applet_exit_mode = 1;
    return 0;
  }
  (void)keep_reserve();
  std::set_new_handler(out_of_memory);
  const int result = start(argc > 0 ? argv[0] : nullptr, home);
  log_line("[xmb] closed with %d", result);
  close_log();
  remove_crash_handler();
  return result;
}
