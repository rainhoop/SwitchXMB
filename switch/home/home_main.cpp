// The service that takes the place of qlaunch (program 0100000000001000). It
// draws nothing but a black picture (backdrop.cpp): it opens SwitchXMB as a system window, starts and closes games, and answers the HOME and power buttons. The rules are in
// supervisor.cpp; this file only speaks to the system.
//
// How the system expects a HOME menu to behave (order of the calls, the
// preselected user, saves made before the first start) follows sLaunch,
// GPL-3.0, see THIRD_PARTY_NOTICES.md.

#include "backdrop.hpp"
#include "install.hpp"
#include "jukebox.hpp"
#include "log.hpp"
#include "clock_door.hpp"
#include "log_files.hpp"
#include "supervisor.hpp"

#include <switch.h>

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <exception>
#include <memory>
#include <mutex>
#include <sys/stat.h>

extern "C" {
u32 __nx_applet_type = AppletType_SystemApplet;
u32 __nx_fs_num_sessions = 3;
size_t __nx_heap_size = 32 * 1024 * 1024;  // half of it for a song with a large cover
u64 __real_appletGetAppletResourceUserId(void);
u64 __wrap_appletGetAppletResourceUserId(void);
void __appInit(void);
void __appExit(void);
}

namespace {

constexpr const char* kData = "sdmc:/switch/SwitchXMB/system";
constexpr const char* kLog = "sdmc:/switch/SwitchXMB/logs/home.log";
constexpr const char* kLogOnce = "sdmc:/switch/SwitchXMB/home.log";  // up to 1.15.3
constexpr const char* kCardCheck = "sdmc:/switch/SwitchXMB/system/card.txt";
constexpr const char* kStarts = "sdmc:/switch/SwitchXMB/system/starts.txt";
constexpr const char* kMusic = "sdmc:/switch/SwitchXMB/system/music.txt";
constexpr const char* kSelf = "sdmc:/atmosphere/contents/0100000000001000/exefs.nsp";

Result g_applet = 0, g_ns = 0, g_account = 0, g_pm = 0, g_card = 0, g_psm = 0;

std::atomic<bool> g_logs{true};

// Read again whenever a window closes: only the menu changes the setting.
void check_logs() {
  g_logs = xmb::logs_wanted();
  if (g_logs) mkdir(xmb::kLogDir, 0777);
}

[[gnu::format(printf, 1, 2)]] void write_log(const char* format, ...) {
  if (!g_logs) return;
  std::FILE* file = std::fopen(kLog, "a");
  if (file == nullptr) return;
  const u64 ms = armTicksToNs(armGetSystemTick()) / 1'000'000;
  std::fprintf(file, "%6llu.%03llu  ", static_cast<unsigned long long>(ms / 1000),
               static_cast<unsigned long long>(ms % 1000));
  va_list args;
  va_start(args, format);
  std::vfprintf(file, format, args);
  va_end(args);
  std::fputc('\n', file);
  std::fclose(file);
}

// ------------------------------------------------------------------- music
// Sound of a program that is not in front may be muted along with its window.
// Opened for "nobody", as background players do, it belongs to no window.
bool g_nobody = false;

class MusicOut {
 public:
  bool start() {
    const std::lock_guard lock(mutex_);
    xmb::home::Playlist list;
    const bool found = xmb::home::load_playlist(kMusic, list);
    std::remove(kMusic);
    if (!found || (!running_ && !open_output())) return false;
    write_log("music: song %d of %zu", list.at + 1, list.songs.size());
    box_.start(std::move(list), [] {
      (void)svcSetThreadPriority(CUR_THREAD_HANDLE, 46);  // below the rules of the menu
    });
    return true;
  }
  void hand_over() {
    const std::lock_guard lock(mutex_);
    if (!box_.playing()) return;
    if (!xmb::home::save_playlist(kMusic, box_.stop())) write_log("music: could not be handed over");
  }
  void pause(bool on) {
    const std::lock_guard lock(mutex_);
    box_.pause(on);
  }

 private:
  static constexpr std::size_t kFrames = 2048;  // 43 ms each
  static constexpr std::size_t kBytes = kFrames * 4;
  static constexpr std::size_t kPage = 0x1000;
  static_assert(kBytes % kPage == 0);

  bool open_output() {
    Result result = 0;
    for (const bool nobody : {true, false}) {
      g_nobody = nobody;
      result = audoutInitialize();  // opens the default device, 48 kHz stereo
      g_nobody = false;
      write_log("music: output%s -> 0x%x", nobody ? "" : " of this window", result);
      if (R_SUCCEEDED(result)) break;
    }
    if (R_FAILED(result)) return false;
    if (R_SUCCEEDED(result = audoutStartAudioOut()) &&
        R_SUCCEEDED(result = threadCreate(&thread_, &MusicOut::run, this, nullptr, 0x8000, 38, -2)) &&
        R_SUCCEEDED(result = threadStart(&thread_))) {
      running_ = true;
      return true;
    }
    write_log("music: no output, 0x%x", result);
    audoutExit();
    return false;
  }

  // Ends with the console: an output that plays silence costs next to nothing.
  static void run(void* self) { static_cast<MusicOut*>(self)->play(); }
  void play() {
    alignas(kPage) static std::int16_t sound[4][kFrames * 2];
    static AudioOutBuffer buffers[4];
    for (std::size_t i = 0; i < 4; ++i) {
      buffers[i] = {};
      buffers[i].buffer = sound[i];
      buffers[i].buffer_size = kBytes;
      buffers[i].data_size = kBytes;
      fill(buffers[i]);
    }
    while (true) {
      AudioOutBuffer* done = nullptr;
      u32 count = 0;
      if (R_FAILED(audoutWaitPlayFinish(&done, &count, 1'000'000'000ULL)) || count == 0) {
        svcSleepThread(50'000'000);
        continue;
      }
      while (count > 0 && done != nullptr) {
        fill(*done);
        done = nullptr;
        if (R_FAILED(audoutGetReleasedAudioOutBuffer(&done, &count))) break;
      }
    }
  }
  void fill(AudioOutBuffer& buffer) {
    auto* out = static_cast<std::int16_t*>(buffer.buffer);
    std::memset(out, 0, kBytes);
    {
      const std::lock_guard lock(mutex_);
      box_.update();
      if (box_.playing()) box_.mix(out, kFrames);
    }
    armDCacheFlush(out, kBytes);
    (void)audoutAppendAudioOutBuffer(&buffer);
  }

  std::mutex mutex_;
  xmb::home::Jukebox box_;
  Thread thread_{};
  bool running_ = false;
};

[[noreturn]] void wait_for_power() {
  while (true) svcSleepThread(100'000'000);
}

void change_power(bool reboot) {
  Result result = reboot ? appletStartRebootSequence() : appletStartShutdownSequence();
  write_log("%s -> 0x%x", reboot ? "reboot" : "shutdown", result);
  if (R_SUCCEEDED(result)) wait_for_power();
  if (R_SUCCEEDED(spsmInitialize())) {
    result = spsmShutdown(reboot);
    spsmExit();
    write_log("spsm -> 0x%x", result);
    if (R_SUCCEEDED(result)) wait_for_power();
  }
}

bool standard_menu_back() {
  const xmb::home::Places places;
  std::string why;
  try {
    why = xmb::home::uninstall(places);
  } catch (const std::exception& error) {
    why = error.what();
  }
  if (why.empty()) {
    write_log("standard HOME menu restored");
    return true;
  }
  write_log("removal: %s", why.c_str());
  // This very program is what has to go, whoever wrote the file.
  const std::string aside = std::string(kSelf) + ".off";
  std::remove(aside.c_str());
  return std::rename(kSelf, aside.c_str()) == 0;
}

// ------------------------------------------------------------------- saves
// Games open their saves without creating them; the HOME menu does that.
Result ensure_save(u64 title, u64 owner, AccountUid user, FsSaveDataType type,
                   FsSaveDataSpaceId space, u64 size, u64 journal) {
  if (size == 0) return 0;
  FsSaveDataAttribute attribute{};
  attribute.application_id = title;
  attribute.uid = user;
  attribute.save_data_type = type;
  attribute.save_data_rank = FsSaveDataRank_Primary;
  FsFileSystem existing;
  if (R_SUCCEEDED(fsOpenSaveDataFileSystem(&existing, space, &attribute))) {
    fsFsClose(&existing);
    return 0;
  }
  FsSaveDataCreationInfo creation{};
  creation.save_data_size = static_cast<s64>(size);
  creation.journal_size = static_cast<s64>(journal);
  creation.available_size = 0x4000;
  creation.owner_id = owner;
  creation.save_data_space_id = space;
  FsSaveDataMetaInfo meta{};
  if (type != FsSaveDataType_Bcat) {
    meta.size = 0x40060;
    meta.type = FsSaveDataMetaType_Thumbnail;
  }
  const Result result = fsCreateSaveDataFileSystem(&attribute, &creation, &meta);
  write_log("save type %d, %llu bytes -> 0x%x", static_cast<int>(type),
            static_cast<unsigned long long>(size), result);
  return result;
}

bool no_space(Result result) {
  return R_MODULE(result) == 2 && R_DESCRIPTION(result) >= 30 && R_DESCRIPTION(result) <= 45;
}

// Makes missing saves and tells whether the game wants to know who plays.
Result prepare_title(u64 title, AccountUid user, bool& wants_user) {
  wants_user = true;
  const auto control = std::make_unique<NsApplicationControlData>();
  u64 size = 0;
  const Result result = nsGetApplicationControlData(NsApplicationControlSource_Storage, title,
                                                    control.get(), sizeof(*control), &size);
  if (R_FAILED(result)) {
    write_log("game information -> 0x%x", result);
    return 0;
  }
  const NacpStruct& info = control->nacp;
  wants_user = info.startup_user_account != 0;
  const u64 owner = info.save_data_owner_id;
  Result first = 0;
  const auto keep = [&first](Result r) {
    if (first == 0 && R_FAILED(r)) first = r;
  };
  if (wants_user && accountUidIsValid(&user)) {
    keep(ensure_save(title, owner, user, FsSaveDataType_Account, FsSaveDataSpaceId_User,
                     info.user_account_save_data_size, info.user_account_save_data_journal_size));
  }
  const AccountUid nobody{};
  keep(ensure_save(title, owner, nobody, FsSaveDataType_Device, FsSaveDataSpaceId_User,
                   info.device_save_data_size, info.device_save_data_journal_size));
  keep(ensure_save(title, owner, nobody, FsSaveDataType_Temporary, FsSaveDataSpaceId_Temporary,
                   info.temporary_storage_size, 0));
  keep(ensure_save(title, owner, nobody, FsSaveDataType_Cache, FsSaveDataSpaceId_User,
                   info.cache_storage_size, info.cache_storage_journal_size));
  keep(ensure_save(title, 0x010000000000000CULL, nobody, FsSaveDataType_Bcat, FsSaveDataSpaceId_User,
                   info.bcat_delivery_cache_storage_size, 0x200000));
  return first;
}

Result push_user(AppletApplication& game, AccountUid user) {
  struct Parameter {
    u32 magic = 0xC79497CA;
    u8 selected = 1;
    u8 pad[3]{};
    AccountUid user{};
    u8 rest[0x70]{};
  } parameter;
  static_assert(sizeof(parameter) == 0x88);
  parameter.user = user;
  AppletStorage storage;
  Result result = libappletCreateWriteStorage(&storage, &parameter, sizeof(parameter));
  if (R_FAILED(result)) return result;
  result = appletApplicationPushLaunchParameter(&game, AppletLaunchParameterKind_PreselectedUser, &storage);
  appletStorageClose(&storage);
  return result;
}

// ------------------------------------------------------------------- host
class Console final : public xmb::home::Host {
 public:
  std::uint64_t now_ms() override { return armTicksToNs(armGetSystemTick()) / 1'000'000; }
  void pause(std::uint32_t ms) override { svcSleepThread(static_cast<s64>(ms) * 1'000'000); }
  void log(const char* text) override { write_log("%s", text); }

  bool next_event(xmb::home::Event& event) override {
    using xmb::home::Event;
    u32 message = 0;
    while (R_SUCCEEDED(appletGetMessage(&message))) {
      switch (message) {
        case 1: show_backdrop(); event = Event::foreground; return true;
        case 20: event = Event::home; return true;
        case 22: case 27: case 28: case 29: case 32:
          // 22 is the power button; the rest is the system: heat, empty battery, idle time, TV.
          if (message != 22) write_log("the system asks for sleep, message %u", message);
          event = message == 22 ? Event::power_button : Event::sleep;
          return true;
        case 26: event = Event::awake; return true;
        case 33:
          if (card_answers()) {
            write_log("the SD card was reported as removed, but it answers");
            break;
          }
          event = Event::card_removed;
          return true;
        case 23: case 24: case 25: write_log("system message %u", message); break;
        default: break;
      }
    }
    AppletStorage storage;
    while (R_SUCCEEDED(appletPopFromGeneralChannel(&storage))) {
      struct { u32 magic, version, message, pad; } header{};
      s64 size = 0;
      if (R_SUCCEEDED(appletStorageGetSize(&storage, &size)) && size >= static_cast<s64>(sizeof(header))) {
        (void)appletStorageRead(&storage, 0, &header, sizeof(header));
      }
      appletStorageClose(&storage);
      if (header.magic != 0x534D4153) continue;  // "SAMS"
      switch (header.message) {
        case 2: event = Event::home; return true;
        case 3: event = Event::sleep; return true;
        case 5: event = Event::shutdown; return true;
        case 6: event = Event::reboot; return true;
        default: break;
      }
    }
    return false;
  }

  // Right after the sleep the card may need a moment. Without this the console
  // would turn itself off for nothing.
  static bool card_answers() {
    for (int attempt = 0; attempt < 10; ++attempt) {
      if (attempt > 0) svcSleepThread(300'000'000);
      if (std::FILE* file = std::fopen(kCardCheck, "w"); file != nullptr) {
        const bool written = std::fputc('\n', file) != EOF && std::fflush(file) == 0;
        if (std::fclose(file) == 0 && written) return true;
      }
    }
    return false;
  }

  bool applet_start(const xmb::home::Request& what, const xmb::home::Status& status) override {
    if (what.command == xmb::home::Command::none && !xmb::home::present(xmb::home::Places{})) {
      // Taken out by SwitchXMB opened as an ordinary app. Without the loader the
      // slot holds the system's own window, which fails when opened like this.
      write_log("the files of the menu are gone, the console restarts");
      change_power(true);
    }
    Result result = 0;
    // The previous window may still be on its way out.
    for (int attempt = 0; attempt < 5; ++attempt) {
      if (attempt > 0) svcSleepThread(500'000'000);
      result = open_applet(what, status);
      if (R_SUCCEEDED(result)) break;
    }
    write_log("window %u -> 0x%x", static_cast<unsigned>(what.command), result);
    return R_SUCCEEDED(result);
  }

  bool applet_running() override { return open_ && !appletHolderCheckFinished(&applet_); }

  bool applet_read(xmb::home::Request& request) override {
    if (!open_) return false;
    AppletStorage storage;
    if (R_FAILED(appletHolderPopOutData(&applet_, &storage))) return false;
    request = {};
    request.magic = 0;
    s64 size = 0;
    if (R_SUCCEEDED(appletStorageGetSize(&storage, &size))) {
      (void)appletStorageRead(&storage, 0, &request, std::min<s64>(size, sizeof(request)));
    }
    appletStorageClose(&storage);
    request.text[sizeof(request.text) - 1] = '\0';
    return true;
  }

  void applet_tell(const xmb::home::Status& status) override {
    if (open_) (void)libappletPushInData(&applet_, &status, sizeof(status));
  }

  void applet_stop() override {
    if (!open_) return;
    if (!appletHolderCheckFinished(&applet_)) {
      const std::uint64_t since = now_ms();
      const Result result = appletHolderRequestExitOrTerminate(&applet_, 2'000'000'000ULL);
      write_log("window closed -> 0x%x in %llu ms", result,
                static_cast<unsigned long long>(now_ms() - since));
    } else {
      appletHolderJoin(&applet_);  // it is over: this only reads how it ended
      if (const LibAppletExitReason how = appletHolderGetExitReason(&applet_); how != LibAppletExitReason_Normal) {
        write_log("window ended by itself: %s", how == LibAppletExitReason_Canceled   ? "canceled"
                                                : how == LibAppletExitReason_Abnormal ? "stopped by an error"
                                                                                      : "unexpectedly");
      }
    }
    appletHolderClose(&applet_);
    applet_ = {};
    open_ = false;
    check_logs();
  }

  std::uint32_t title_start(const xmb::home::Request& request) override {
    const std::uint32_t result = start_title(request);
    if (result != 0) give_back();
    show_backdrop();  // ready before HOME is pressed
    return result;
  }

  std::uint32_t start_title(const xmb::home::Request& request) {
    const AccountUid user{{request.user[0], request.user[1]}};
    const bool homebrew = request.command == xmb::home::Command::homebrew_app;
    xmb::home::return_title(xmb::home::Places{});
    if (homebrew) {
      const std::string why = xmb::home::borrow_title(xmb::home::Places{}, request.title, request.text);
      std::string what = request.text;  // two lines when the app opens a file
      std::replace(what.begin(), what.end(), '\n', ' ');
      write_log("homebrew %s in place of %016llx: %s", what.c_str(),
                static_cast<unsigned long long>(request.title), why.empty() ? "ready" : why.c_str());
      if (!why.empty()) return MAKERESULT(Module_Libnx, LibnxError_IoError);
      borrowed_ = true;
    }
    (void)nsTouchApplication(request.title);
    bool wants_user = true;
    if (const Result saves = prepare_title(request.title, user, wants_user); no_space(saves)) return saves;
    Result result = appletCreateApplication(&game_, request.title);
    if (R_FAILED(result)) {
      write_log("create game -> 0x%x", result);
      return result;
    }
    if (wants_user && accountUidIsValid(&user)) result = push_user(game_, user);
    if (R_SUCCEEDED(result)) {
      (void)appletUnlockForeground();
      result = appletApplicationStart(&game_);
    }
    log_resources("before the first picture");
    write_log("start game %016llx -> 0x%x", static_cast<unsigned long long>(request.title), result);
    if (R_FAILED(result)) {
      appletApplicationClose(&game_);  // a holder left open blocks the next start
      game_ = {};
      return result;
    }
    result = appletApplicationRequestForApplicationToGetForeground(&game_);
    if (R_FAILED(result)) {
      write_log("the screen for the game -> 0x%x, asking again", result);
      (void)appletUnlockForeground();
      result = appletApplicationRequestForApplicationToGetForeground(&game_);
    }
    write_log("the screen for the game -> 0x%x", result);
    looked_ = false;
    killed_ = false;
    started_ = now_ms();
    watch_.start(started_);
    return 0;
  }

  // What the games together may use and what is taken, as Atmosphere counts it.
  static void log_resources(const char* when) {
    if (R_FAILED(pmdmntInitialize())) return;
    struct Usage { u64 used, limit; };
    Usage memory{}, threads{};
    const auto ask = [](LimitableResource what, Usage& out) {
      const struct { u32 group, resource; } in{1, static_cast<u32>(what)};
      return serviceDispatchInOut(pmdmntGetServiceSession(), 65001, in, out);
    };
    const Result first = ask(LimitableResource_Memory, memory);
    const Result second = ask(LimitableResource_Threads, threads);
    pmdmntExit();
    write_log("%s: memory of games %llu of %llu MB (0x%x), threads %llu of %llu (0x%x)", when,
              static_cast<unsigned long long>(memory.used >> 20), static_cast<unsigned long long>(memory.limit >> 20), first,
              static_cast<unsigned long long>(threads.used), static_cast<unsigned long long>(threads.limit), second);
  }

  // The state event of a game also fires when it is suspended, so the process
  // itself is what counts first. See TitleWatch for the rest.
  bool title_running() override {
    if (R_FAILED(g_pm)) return !appletApplicationCheckFinished(&game_);
    u64 process = 0;
    const bool there = R_SUCCEEDED(pmshellGetApplicationProcessIdForShell(&process));
    const auto now = watch_.look(now_ms(), there, !there && appletApplicationCheckFinished(&game_));
    if (now == xmb::home::TitleWatch::Now::left) write_log("the program of the game ended, the system waits for the next one");
    if (now == xmb::home::TitleWatch::Now::back) {
      write_log("the next program of the game is there");
      looked_ = false;
      started_ = now_ms();
    }
    if (there) {
      if (!looked_ && now_ms() - started_ > 5'000) {  // once for every start
        looked_ = true;
        log_resources("5 s after the start");
      }
      // Its code is in memory by now; from here on the game is itself again.
      if (borrowed_ && now_ms() - started_ > 5'000) give_back();
      return true;
    }
    return now != xmb::home::TitleWatch::Now::over;
  }

  bool title_front() override {
    const Result result = appletApplicationRequestForApplicationToGetForeground(&game_);
    if (R_FAILED(result)) write_log("back to the game -> 0x%x", result);
    return R_SUCCEEDED(result);
  }

  void title_ask_exit() override {
    asked_ = now_ms();
    watch_.asked_to_close();
    const Result applets = appletApplicationTerminateAllLibraryApplets(&game_);
    const Result result = appletApplicationRequestExit(&game_);
    write_log("asked the game to close -> 0x%x, its windows 0x%x", result, applets);
  }
  void title_kill() override {
    killed_ = true;
    write_log("game ended by force -> 0x%x", appletApplicationTerminate(&game_));
  }

  void title_stop() override {
    if (title_running()) {
      if (asked_ == 0) title_ask_exit();
      if (killed_) {
        write_log("the game is still there after the forced end");  // more waiting has never helped
      } else if (!wait_for_end(6'000)) {
        title_kill();
        (void)wait_for_end(3'000);
      }
    }
    if (appletApplicationActive(&game_)) {
      if (appletApplicationCheckFinished(&game_)) {
        appletApplicationJoin(&game_);  // it is over: this only reads how it ended
        const AppletApplicationExitReason how = appletApplicationGetExitReason(&game_);
        if (how != AppletApplicationExitReason_Normal) write_log("how the game ended: %d", static_cast<int>(how));
      } else {
        write_log("the system does not call the game finished");
      }
    }
    if (asked_ != 0) write_log("closing took %llu ms", static_cast<unsigned long long>(now_ms() - asked_));
    asked_ = 0;
    give_back();
    appletApplicationClose(&game_);
    game_ = {};
    (void)appletRequestToGetForeground();
  }

  // Firmware 23 did not hand the screen over in the reports so far. The black picture is one
  // thing other HOME menus do not have, so there it stays away.
  void show_backdrop() {
    if (hosversionBefore(23, 0, 0)) backdrop_.show();
  }

  void home_front() override {
    const std::uint64_t since = now_ms();
    const Result result = appletRequestToGetForeground();
    const std::uint64_t took = now_ms() - since;
    show_backdrop();
    if (R_FAILED(result) || took > 50) {
      write_log("asked for the screen -> 0x%x in %llu ms", result, static_cast<unsigned long long>(took));
    }
  }

  bool music_start() override { return music_.start(); }
  void music_hand_over() override { music_.hand_over(); }
  void music_pause(bool on) override { music_.pause(on); }

  void sleep() override {
    const Power now = power_now();
    const Result result = appletStartSleepSequence(true);
    write_log("sleep -> 0x%x, battery %d%%, %s", result, now.percent, clock_text(now.time).c_str());
    if (asleep_) return;  // the first one counts
    asleep_ = true;
    before_ = now;
    beats_ = 0;
  }
  // How long the console really was asleep: the service runs only while the
  // processor does, so its own steps add up to the time it was kept awake.
  void awake() override {
    const Power now = power_now();
    if (!asleep_) return write_log("awake");
    asleep_ = false;
    const u64 minutes = now.time > before_.time ? (now.time - before_.time) / 60 : 0;
    write_log("awake after %llu min, battery %d%% -> %d%%, %s, busy for %llu s of it",
              static_cast<unsigned long long>(minutes), before_.percent, now.percent,
              clock_text(now.time).c_str(), static_cast<unsigned long long>(beats_ * kStep / 1'000'000'000));
  }
  void light() override {
    Result result = lblInitialize();
    if (R_SUCCEEDED(result)) {
      result = lblSwitchBacklightOn(0);
      lblExit();
    }
    write_log("the menu left the screen off, on again -> 0x%x", result);
  }
  static void log_clock() { write_log("it is %s", clock_text(power_now().time).c_str()); }
  void beat() { ++beats_; }
  static constexpr u64 kStep = 16'666'666;  // ns between two steps of the rules
  void power(bool reboot) override { change_power(reboot); }

  int failed_starts() override {
    int count = 0;
    if (std::FILE* file = std::fopen(kStarts, "r")) {
      if (std::fscanf(file, "%d", &count) != 1) count = 0;
      std::fclose(file);
    }
    return count;
  }
  void set_failed_starts(int count) override {
    std::FILE* file = std::fopen(kStarts, "w");
    if (file == nullptr) return write_log("the number of starts could not be saved");
    std::fprintf(file, "%d\n", count);
    std::fclose(file);
  }
  bool restore() override { return standard_menu_back(); }

 private:
  struct Power {
    int percent = -1;
    u64 time = 0;  // s, by the clock of the console
  };
  // Tells how long the console was off when a sleep has no end in the log.
  static std::string clock_text(u64 time) {
    const u64 minutes = time / 60 % (24 * 60);
    char text[24];
    std::snprintf(text, sizeof(text), "%02u:%02u UTC", static_cast<unsigned>(minutes / 60), static_cast<unsigned>(minutes % 60));
    return text;
  }
  static Power power_now() {
    Power out;
    u32 percent = 0;
    if (R_SUCCEEDED(g_psm) && R_SUCCEEDED(psmGetBatteryChargePercentage(&percent))) out.percent = static_cast<int>(percent);
    const xmb::ClockDoor door(xmb::ClockDoor::kUser);
    if (R_FAILED(door.result()) || R_FAILED(timeGetCurrentTime(TimeType_UserSystemClock, &out.time))) out.time = 0;
    return out;
  }

  void give_back() {
    if (borrowed_) xmb::home::return_title(xmb::home::Places{});
    borrowed_ = false;
  }

  bool wait_for_end(std::uint32_t ms) {
    const std::uint64_t until = now_ms() + ms;
    while (title_running()) {
      if (now_ms() >= until) return false;
      svcSleepThread(50'000'000);
    }
    return true;
  }

  Result open_applet(const xmb::home::Request& what, const xmb::home::Status& status) {
    using xmb::home::Command;
    AppletId id = AppletId_LibraryAppletMyPage;  // the slot the loader sits in
    u32 version = 0;
    bool common = true;
    const void* data = &status;
    std::size_t size = sizeof(status);
    const u8 album = AlbumLaArg_ShowAllAlbumFilesForHomeMenu;
    const u32 network = 1;
    MiiLaAppletInput mii{};
    std::unique_ptr<WebCommonConfig> web;
    switch (what.command) {
      case Command::album:
        id = AppletId_LibraryAppletPhotoViewer;
        version = 0x10000;
        data = &album;
        size = sizeof(album);
        break;
      case Command::internet:
        id = AppletId_LibraryAppletNetConnect;
        version = 1;
        data = &network;
        size = sizeof(network);
        break;
      case Command::mii:
        id = AppletId_LibraryAppletMiiEdit;
        common = false;
        mii.version = hosversionAtLeast(10, 2, 0) ? 4 : 3;
        mii.mode = MiiLaAppletMode_ShowMiiEdit;
        mii.special_key_code = MiiSpecialKeyCode_Normal;
        data = &mii;
        size = sizeof(mii);
        break;
      case Command::browser: {
        web = std::make_unique<WebCommonConfig>();
        Result result = webPageCreate(web.get(), what.text);
        if (R_SUCCEEDED(result)) result = webConfigSetWhitelist(web.get(), "^http*");
        if (R_FAILED(result)) return result;
        id = web->appletid;
        version = web->version;
        data = &web->arg;
        size = sizeof(web->arg);
        break;
      }
      default: break;
    }
    Result result = appletCreateLibraryApplet(&applet_, id, LibAppletMode_AllForeground);
    if (R_FAILED(result)) return result;
    if (common) {
      LibAppletArgs arguments;
      libappletArgsCreate(&arguments, version);
      libappletArgsSetPlayStartupSound(&arguments, false);
      result = libappletArgsPush(&arguments, &applet_);
    }
    if (R_SUCCEEDED(result)) result = libappletPushInData(&applet_, data, size);
    if (R_SUCCEEDED(result)) result = appletHolderStart(&applet_);
    if (R_FAILED(result)) {
      appletHolderClose(&applet_);
      applet_ = {};
      return result;
    }
    open_ = true;
    return 0;
  }

  AppletHolder applet_{};
  bool open_ = false;
  AppletApplication game_{};
  xmb::home::TitleWatch watch_;
  bool killed_ = false;
  bool looked_ = false;
  bool borrowed_ = false;  // homebrew runs in place of a game
  bool asleep_ = false;
  Power before_;
  u64 beats_ = 0;
  std::uint64_t asked_ = 0;
  MusicOut music_;
  xmb::home::Backdrop backdrop_;
  std::uint64_t started_ = 0;
};

}  // namespace

u64 __wrap_appletGetAppletResourceUserId(void) {
  return g_nobody ? 0 : __real_appletGetAppletResourceUserId();
}

// The player says what it plays and what it cannot.
void log_line(const char* format, ...) {
  char text[512];
  va_list args;
  va_start(args, format);
  std::vsnprintf(text, sizeof(text), format, args);
  va_end(args);
  write_log("%s", text);
}

// The card comes first: without it there is no log and no way back.
void __appInit(void) {
  Result result = smInitialize();
  if (R_FAILED(result)) diagAbortWithResult(result);
  if (R_SUCCEEDED(setsysInitialize())) {
    SetSysFirmwareVersion firmware{};
    if (R_SUCCEEDED(setsysGetFirmwareVersion(&firmware))) {
      hosversionSet(MAKEHOSVERSION(firmware.major, firmware.minor, firmware.micro) | BIT(31));
    }
    setsysExit();
  }
  result = fsInitialize();
  if (R_FAILED(result)) diagAbortWithResult(result);
  for (int attempt = 0; attempt < 20; ++attempt) {
    g_card = fsdevMountSdmc();
    if (R_SUCCEEDED(g_card)) break;
    svcSleepThread(100'000'000);
  }
  g_applet = appletInitialize();
  g_ns = nsInitialize();
  g_account = accountInitialize(AccountServiceType_System);
  g_pm = pmshellInitialize();
  g_psm = psmInitialize();
}

void __appExit(void) {}

int main() {
  mkdir("sdmc:/switch", 0777);
  mkdir("sdmc:/switch/SwitchXMB", 0777);
  mkdir(kData, 0777);
  check_logs();
  if (g_logs) {
    std::rename(kLogOnce, kLog);  // stays where it is when there is a new one
    xmb::keep_newest(kLog, 256 * 1024);
  }
  const u32 version = hosversionGet();
  write_log("---- SwitchXMB " XMB_VERSION " as the HOME menu, firmware %u.%u.%u", HOSVER_MAJOR(version),
            HOSVER_MINOR(version), HOSVER_MICRO(version));
  write_log("card 0x%x, applet 0x%x, ns 0x%x, account 0x%x, pm 0x%x", g_card, g_applet, g_ns,
            g_account, g_pm);
  if (R_FAILED(g_applet) || R_FAILED(g_ns)) {
    (void)standard_menu_back();
    change_power(true);
    diagAbortWithResult(R_FAILED(g_applet) ? g_applet : g_ns);
  }
  xmb::home::return_title(xmb::home::Places{});  // left over from a power cut
  std::remove(kMusic);
  // Without this call the windows opened below stay invisible.
  SetSysSleepSettings plan{};
  Result plan_known = setsysInitialize();
  if (R_SUCCEEDED(plan_known)) {
    plan_known = setsysGetSleepSettings(&plan);
    setsysExit();
  }
  write_log("idle policy -> 0x%x, sleep plan %d handheld, %d docked (0x%x)", appletLoadAndApplyIdlePolicySettings(),
            plan.handheld_sleep_plan, plan.console_sleep_plan, plan_known);

  Console::log_clock();

  std::set_terminate([] {  // the thread stops, the service stays
    write_log("a thread failed and was stopped");
    wait_for_power();
  });
  static Console console;
  static xmb::home::Supervisor supervisor(console);
  supervisor.boot();
  while (true) {  // the HOME menu never ends: the system would stop with 2128-0100
    console.beat();
    try {
      supervisor.step();
    } catch (const std::exception& error) {
      write_log("error: %s", error.what());
      svcSleepThread(500'000'000);
    }
    svcSleepThread(Console::kStep);
  }
}
