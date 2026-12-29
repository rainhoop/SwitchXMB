// libnx implementation of xmb::Platform.
//
// Services are opened once and stay open; every call logs its result code, so
// a log from a console shows exactly which request was refused.

#include "platform_switch.hpp"

#include "artwork.hpp"
#include "updates.hpp"
#include "launcher/roms.hpp"
#include "launcher/settings.hpp"
#include "log.hpp"
#include "launcher/text.hpp"
#include "memory_stats.hpp"
#include "paths.hpp"
#include "protocol.hpp"

extern "C" {
#include "puff.h"
}

#include <SDL2/SDL_mixer.h>
#include <curl/curl.h>
#include <switch.h>

extern "C" u32 __nx_applet_exit_mode;
extern "C" TimeServiceType __nx_time_service_type;
extern "C" void __libnx_init_time(void);

#include <dirent.h>
#include <strings.h>
#include <sys/stat.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace xmb {
namespace {

// "2155-8007": the form Nintendo uses on its error screens.
std::string error_code(Result result) {
  char text[16];
  std::snprintf(text, sizeof(text), "%04d-%04d", 2000 + static_cast<int>(R_MODULE(result)),
                static_cast<int>(R_DESCRIPTION(result)));
  return text;
}

std::string report(const char* what, Result result) {
  log_line("[xmb] %s -> 0x%08x", what, result);
  return R_SUCCEEDED(result) ? std::string{} : error_code(result);
}

// System windows lie on a picture the system keeps of the program that opened them.
// Nobody renewed it, and the window before was still seen under the next one.
void menu_behind_window() {
  static Result before = ~0U;
  Result worst = 0;
  // Black first: whatever happens to the picture, no other window is left in it.
  for (const AppletCaptureSharedBuffer into : {AppletCaptureSharedBuffer_CallerApplet, AppletCaptureSharedBuffer_LastForeground}) {
    const Result cleared = appletClearCaptureBuffer(true, into, 0xFF000000);
    const Result taken = appletTakeScreenShotOfOwnLayerEx(true, true, into);
    if (R_FAILED(cleared)) worst = cleared;
    if (R_FAILED(taken)) worst = taken;
  }
  if (std::exchange(before, worst) != worst) log_line("[xmb] picture of the menu for system windows -> 0x%x", worst);
}

// A window of the account service. Left without a choice it answers 2124-0001,
// which is not an error.
std::string account_window(const char* what, Result result) {
  const bool left = result == MAKERESULT(124, 1);
  std::string why = report(what, result);
  return left ? std::string{} : why;
}

template <std::size_t N>
std::string fixed_string(const char (&text)[N]) {
  return std::string(text, std::find(text, text + N, '\0'));
}

// Names go into one-line files and one-line labels.
std::string one_line(std::string text) {
  for (char& c : text) {
    if (c == '\n' || c == '\r' || c == '\t') c = ' ';
  }
  while (!text.empty() && text.back() == ' ') text.pop_back();
  return text;
}

std::string g_update_from, g_update_to;  // see finish_update()

bool file_exists(const std::string& path) {
  struct stat info{};
  return stat(path.c_str(), &info) == 0 && info.st_size > 0;
}

bool write_file(const std::string& path, const void* data, std::size_t size) {
  std::FILE* file = std::fopen(path.c_str(), "wb");
  if (file == nullptr) return false;
  const bool ok = std::fwrite(data, 1, size, file) == size;
  return std::fclose(file) == 0 && ok;
}

std::string hex16(std::uint64_t value) {
  char text[20];
  std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(value));
  return text;
}

std::string uid_text(const AccountUid& uid) { return hex16(uid.uid[1]) + hex16(uid.uid[0]); }

AccountUid uid_value(const std::string& text) {
  AccountUid uid{};
  if (text.size() == 32) {
    uid.uid[1] = std::strtoull(text.substr(0, 16).c_str(), nullptr, 16);
    uid.uid[0] = std::strtoull(text.substr(16).c_str(), nullptr, 16);
  }
  return uid;
}

// Games built for firmware 21+ may store their names deflated. Older libnx
// headers do not describe the format, so the result is checked and a title
// that does not decode keeps its ID as the name.
bool inflate_names(const NacpStruct& nacp, std::vector<NacpLanguageEntry>& out) {
  const auto* raw = reinterpret_cast<const unsigned char*>(&nacp);
  if (raw[0x3215] != 1) return false;
  unsigned long packed = static_cast<unsigned long>(raw[0]) | static_cast<unsigned long>(raw[1]) << 8;
  if (packed == 0 || packed > 0x2FFE) return false;
  out.assign(32, NacpLanguageEntry{});
  unsigned long size = out.size() * sizeof(NacpLanguageEntry);
  return puff(reinterpret_cast<unsigned char*>(out.data()), &size, raw + 2, &packed) == 0 &&
         size >= sizeof(NacpLanguageEntry);
}

class SwitchPlatform final : public Platform, public HomeShell {
 public:
  SwitchPlatform(const char* self, bool home, u32 main_core)
      : self_(self != nullptr ? self : ""), main_core_(main_core) {
    if (self_.starts_with('/')) self_ = "sdmc:" + self_;
    home_.active = home;
    poll();
    // Until the console restarts, "My page" of the standard menu opens us too.
    if (home && !linked_) {
      log_line("[xmb] no word from the service: running as an ordinary app");
      home_.active = false;
    }
    service("ns", nsInitialize(), ns_);
    service("account", accountInitialize(AccountServiceType_System), account_);
    if (!account_) service("account (app)", accountInitialize(AccountServiceType_Application), account_);
    service("pdm:qry", pdmqryInitialize(), pdm_);
    service("psm", psmInitialize(), psm_);
    // Only the system variant may switch the radio off; reading works with both.
    service("nifm (system)", nifmInitialize(NifmServiceType_System), nifm_);
    if (!nifm_) service("nifm", nifmInitialize(NifmServiceType_User), nifm_);
    service("set:sys", setsysInitialize(), setsys_);
    service("lbl", lblInitialize(), lbl_);
    service("audctl", audctlInitialize(), audctl_);
    if (R_SUCCEEDED(setInitialize())) {
      u64 code = 0;
      if (R_SUCCEEDED(setGetSystemLanguage(&code)) &&
          R_SUCCEEDED(setMakeLanguage(code, &language_))) {
        log_line("[xmb] console language %d", static_cast<int>(language_));
      }
      setExit();
    }
    make_folders();
    open_audio();
    const AppletType type = appletGetAppletType();
    application_ = type == AppletType_Application || type == AppletType_SystemApplication;
    log_line("[xmb] applet type %d, next load %s", static_cast<int>(type),
             envHasNextLoad() ? "yes" : "no");
  }

  ~SwitchPlatform() override {
    updater_.stop();
    art_.stop();
    if (curl_) curl_global_cleanup();
    if (ssl_) sslExit();
    if (socket_) socketExit();
    music_stop();
    if (sound_thread_.joinable()) sound_thread_.join();
    for (Mix_Chunk* chunk : chunks_) {
      if (chunk != nullptr) Mix_FreeChunk(chunk);
    }
    if (audio_) Mix_CloseAudio();
    Mix_Quit();
    if (album_) fsdevUnmountDevice("album");
    if (album_card_) fsdevUnmountDevice("albumsd");
    if (audctl_) audctlExit();
    backlight(true);
    if (lbl_) lblExit();
    if (setsys_) setsysExit();
    if (nifm_) nifmExit();
    if (psm_) psmExit();
    if (pdm_) pdmqryExit();
    if (account_) accountExit();
    if (ns_) nsExit();
  }

  // New threads start on the core of the frame loop. Decoding pictures there
  // would cost frames, so workers move to another core the system allows.
  std::size_t free_memory() override { return heap_free(); }
  bool small_memory() override { return xmb::small_memory(); }
  void prepare_worker() override {
    u64 allowed = 0;
    if (R_FAILED(svcGetInfo(&allowed, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0))) return;
    const u32 others = static_cast<u32>(allowed) & ~(1U << main_core_);
    if (others == 0) return;
    svcSetThreadCoreMask(CUR_THREAD_HANDLE, __builtin_ctz(others), others);
  }

  // Asked from the system rather than read from sdmc:/Nintendo/Album: with the
  // system on the card (emuMMC) that folder has another name.
  std::vector<std::string> album_folders() override {
    const auto mount = [](const char* name, FsImageDirectoryId id, bool& mounted) {
      if (mounted) return;
      FsFileSystem files{};
      const Result opened = fsOpenImageDirectoryFileSystem(&files, id);
      if (R_SUCCEEDED(opened)) mounted = fsdevMountDevice(name, files) >= 0;  // closes `files` itself
      log_line("[xmb] %s: 0x%x%s", name, opened, mounted ? "" : ", not there");
    };
    mount("albumsd", FsImageDirectoryId_Sd, album_card_);
    mount("album", FsImageDirectoryId_Nand, album_);
    std::vector<std::string> out;
    out.push_back(album_card_ ? "albumsd:" : "sdmc:/Nintendo/Album");
    if (album_) out.push_back("album:");
    return out;
  }

  // ---------------------------------------------------------------- lists
  std::vector<TitleInfo> load_titles(const std::string& user) override {
    std::vector<TitleInfo> out;
    if (!ns_) return out;
    const u64 started = armGetSystemTick();
    std::map<std::uint64_t, Known> known = load_title_cache();
    const std::size_t before = known.size();
    bool changed = false;

    auto control = std::make_unique<NsApplicationControlData>();
    std::vector<NsApplicationRecord> records(64);
    std::vector<NsApplicationRecord> all;
    for (s32 offset = 0;;) {
      s32 count = 0;
      const Result result = nsListApplicationRecord(
          records.data(), static_cast<s32>(records.size()), offset, &count);
      if (R_FAILED(result)) {
        log_line("[xmb] nsListApplicationRecord(%d) -> 0x%08x", offset, result);
        break;
      }
      if (count <= 0) break;
      all.insert(all.end(), records.begin(), records.begin() + count);
      offset += count;
    }

    const AccountUid uid = uid_value(user);
    for (const NsApplicationRecord& record : all) {
      if (record.application_id == 0) continue;
      TitleInfo title;
      title.id = record.application_id;
      const auto found = known.find(title.id);
      const std::string icon = std::string(kIconCacheDir) + "/" + hex16(title.id) + ".jpg";
      if (found != known.end() && found->second.updated == record.last_updated) {
        title.name = found->second.name;
        title.author = found->second.author;
        title.version = found->second.version;
        if (file_exists(icon)) title.icon = icon;
      } else {
        read_control(title, icon, *control);
        if (!title.name.empty()) {
          known[title.id] = {record.last_updated, title.name, title.author, title.version};
          changed = true;
        }
      }
      if (title.name.empty()) title.name = "ID " + hex16(title.id);
      if (pdm_) {
        PdmPlayStatistics stats{};
        const Result result =
            accountUidIsValid(&uid)
                ? pdmqryQueryPlayStatisticsByApplicationIdAndUserAccountId(title.id, uid, false, &stats)
                : pdmqryQueryPlayStatisticsByApplicationId(title.id, false, &stats);
        if (R_SUCCEEDED(result)) {
          title.play_seconds = stats.playtime / 1000000000ULL;
          title.last_played = stats.last_timestamp_user;
          title.launches = stats.total_launches;
        }
      }
      out.push_back(std::move(title));
    }
    if (changed) save_title_cache(known);
    log_line("[xmb] %zu titles (%zu known before) in %llu ms", out.size(), before,
             static_cast<unsigned long long>(armTicksToNs(armGetSystemTick() - started) / 1000000));
    return out;
  }

  std::vector<UserInfo> load_users() override {
    std::vector<UserInfo> out;
    if (!account_) return out;
    std::array<AccountUid, ACC_USER_LIST_SIZE> list{};
    s32 count = 0;
    const Result result = accountListAllUsers(list.data(), ACC_USER_LIST_SIZE, &count);
    if (R_FAILED(result)) {
      log_line("[xmb] accountListAllUsers -> 0x%08x", result);
      return out;
    }
    for (s32 i = 0; i < count; ++i) {
      const AccountUid uid = list[static_cast<std::size_t>(i)];
      AccountProfile profile{};
      if (!accountUidIsValid(&uid) || R_FAILED(accountGetProfile(&profile, uid))) continue;
      AccountUserData data{};
      AccountProfileBase base{};
      UserInfo user;
      user.id = uid_text(uid);
      if (R_SUCCEEDED(accountProfileGet(&profile, &data, &base))) {
        user.name = one_line(fixed_string(base.nickname));
        // The edit time is part of the name: a new avatar gets a new file.
        const std::string path = std::string(kUserCacheDir) + "/" + user.id + "_" +
                                 std::to_string(base.lastEditTimestamp) + ".jpg";
        u32 size = 0;
        if (file_exists(path)) {
          user.avatar = path;
        } else if (R_SUCCEEDED(accountProfileGetImageSize(&profile, &size)) && size > 0) {
          std::vector<u8> image(size);
          if (R_SUCCEEDED(accountProfileLoadImage(&profile, image.data(), image.size(), &size)) &&
              write_file(path, image.data(), std::min<std::size_t>(size, image.size()))) {
            user.avatar = path;
          }
        }
        out.push_back(std::move(user));
      }
      accountProfileClose(&profile);
    }
    return out;
  }

  std::vector<HomebrewInfo> load_homebrew() override {
    std::vector<std::string> files;
    if (file_exists("sdmc:/hbmenu.nro")) files.push_back("sdmc:/hbmenu.nro");
    collect_nro("sdmc:/switch", 1, files);
    std::vector<std::string> top;  // a new SwitchXMB may have been dropped here
    collect_nro("sdmc:", 0, top);
    for (const std::string& path : top) {
      if (strncasecmp(path.c_str(), "sdmc:/SwitchXMB", 15) == 0) files.push_back(path);
    }
    std::vector<HomebrewInfo> out;
    for (const std::string& path : files) {
      if (same_file(path, self_)) continue;
      HomebrewInfo app;
      if (read_nro(path, app)) out.push_back(std::move(app));
      if (out.size() >= 300) break;
    }
    std::sort(out.begin(), out.end(), [](const HomebrewInfo& a, const HomebrewInfo& b) {
      return strcasecmp(a.name.c_str(), b.name.c_str()) < 0;
    });
    log_line("[xmb] %zu homebrew apps", out.size());
    return out;
  }

  // -------------------------------------------------------------- actions
  // ------------------------------------------------- SwitchXMB as HOME menu
  const HomeMenu& home() override { return home_; }

  void resume_title() override { (void)ask(home::Command::resume); }
  void close_title() override { (void)ask(home::Command::close_title); }

  void home_options(const HomeOptions& options) override {
    options_ = options;
    if (shown_) ready("");
  }
  void take_music_back() override { (void)ask(home::Command::music_back); }

  home::InstallState home_install_state() override {
    const u64 started = armGetSystemTick();
    const home::InstallState state = home::install_state(home::Places{});
    log_line("[xmb] files of the HOME menu: state %d, checked in %llu ms", static_cast<int>(state),
             static_cast<unsigned long long>(armTicksToNs(armGetSystemTick() - started) / 1000000));
    return state;
  }

  std::string install_home_menu() override {
    const std::string why = home::install(home::Places{}, self_);
    log_line("[xmb] HOME menu replacement: %s", why.empty() ? "installed" : why.c_str());
    log_flush();
    return why;
  }

  // The launcher leaves and opens again. "" or why it will not come back.
  std::string restart_menu() {
    if (home_.active) {
      // To the service this is homebrew that closes at once; then the menu opens.
      if (const std::string why = ask(home::Command::homebrew); !why.empty()) return why;
      handing_over_ = true;  // leave properly, an update changes the files at the end
    } else if (envHasNextLoad() && R_SUCCEEDED(envSetNextLoad(self_.c_str(), ("\"" + self_ + "\"").c_str()))) {
      __nx_applet_exit_mode = 0;
    } else {
      return xmb::tr("Этот загрузчик не умеет запускать другие .nro.", "This loader cannot start another .nro.");
    }
    return {};
  }

  std::string apply_update(const std::string& path) override {
    if (!complete_nro(path)) {
      log_line("[xmb] update: %s is incomplete", path.c_str());
      return xmb::tr("Файл скопирован не полностью: ", "The file is incomplete: ") + path;
    }
    // Without a loader that starts it again the update still happens.
    if (const std::string why = restart_menu(); !why.empty() && home_.active) return why;
    g_update_from = path;
    g_update_to = self_;
    return {};
  }
  void update_check() override {
    if (!open_network()) return;
    updater_.check([this] { prepare_worker(); });
  }
  void update_fetch(const std::string& path) override {
    if (!open_network()) return;
    updater_.fetch(path, [this] { prepare_worker(); });
  }
  void update_stop() override { updater_.cancel(); }
  UpdateStatus update_status() override { return updater_.status(); }
  bool just_updated() override { return home::update_finished(home::Places{}); }

  std::string remove_home_menu() override {
    if (home_.active) return ask(home::Command::restore);
    const std::string why = home::uninstall(home::Places{});
    log_line("[xmb] standard HOME menu: %s", why.empty() ? "restored" : why.c_str());
    log_flush();
    return why;
  }

  void poll() override {
    if (!home_.active) return;
    AppletStorage storage;
    while (R_SUCCEEDED(appletPopInData(&storage))) {
      home::Status status{};
      s64 size = 0;
      const bool good = R_SUCCEEDED(appletStorageGetSize(&storage, &size)) &&
                        size >= static_cast<s64>(home::kOldStatus) &&
                        R_SUCCEEDED(appletStorageRead(&storage, 0, &status,
                                                      std::min<s64>(size, sizeof(status)))) &&
                        status.magic == home::kMagic;
      appletStorageClose(&storage);
      if (!good) continue;  // the common arguments of every system window
      linked_ = true;
      home_.running = status.title;
      if (status.error != 0) home_.error = error_code(status.error);
      home_.first = status.first != 0;
      home_.locked = status.locked != 0;
      home_.music = status.music;
      home_.app = fixed_string(status.app);
      home_.power_keys = status.power_keys;
      home_.old_service = fixed_string(status.version) != XMB_VERSION;
      sleeping_since_ = status.sleeping != 0 ? armGetSystemTick() : 0;
    }
  }
  void ready(const char* times) override {
    if (!home_.active) return;
    shown_ = true;
    home::Request request;
    request.command = home::Command::ready;
    request.title = (options_.lock_in_games ? home::kLockInGames : 0) | (options_.power_to_menu ? home::kPowerToMenu : 0) |
                    (options_.dark ? home::kScreenOff : 0);
    std::snprintf(request.text, sizeof(request.text), "%s", times);
    (void)send(request);
  }
  bool leaving() const override { return leaving_; }
  bool handing_over() const override { return handing_over_; }
  // Should the service forget about us, the picture returns on its own.
  bool sleeping() const override {
    return sleeping_since_ != 0 && armTicksToNs(armGetSystemTick() - sleeping_since_) < 6'000'000'000ULL;
  }

  std::string launch_title(std::uint64_t id, const std::string& user) override {
    if (home_.active) {
      home::Request request;
      request.command = home::Command::launch;
      request.title = id;
      AccountUid uid = uid_value(user);
      if (wants_user(id) && !choose_user(uid)) return kCancelled;
      request.user[0] = uid.uid[0];
      request.user[1] = uid.uid[1];
      return send(request);
    }
    log_line("[xmb] launching %016llx", static_cast<unsigned long long>(id));
    return report("appletRequestLaunchApplication", appletRequestLaunchApplication(id, nullptr));
  }

  std::string launch_homebrew(const std::string& path, const std::string& file) override {
    if (!envHasNextLoad()) {
      log_line("[xmb] this loader cannot chain-load another .nro");
      return xmb::tr("Этот загрузчик не умеет запускать другие .nro.",
                     "This loader cannot start another .nro.");
    }
    const std::string why =
        report("envSetNextLoad", envSetNextLoad(path.c_str(), ("\"" + path + "\"" + (file.empty() ? "" : " \"" + file + "\"")).c_str()));
    if (why.empty()) {
      __nx_applet_exit_mode = 0;  // stay in this process: the loader goes on
      handing_over_ = true;
    }
    if (why.empty() && home_.active) {
      return ask(home::Command::homebrew);
    }
    return why;
  }

  std::string launch_homebrew_app(const std::string& path, const std::string& file, std::uint64_t host,
                                  const std::string& user) override {
    home::Request request;
    request.command = home::Command::homebrew_app;
    request.title = host;
    if (path.size() >= sizeof(home::Status::app)) return "ENAMETOOLONG";
    const std::string text = with_file(path, file);  // the loader reads both lines
    if (text.size() >= sizeof(request.text)) return "ENAMETOOLONG";
    text.copy(request.text, sizeof(request.text) - 1);
    // The borrowed game may insist on a user; which one does not matter.
    AccountUid uid = uid_value(user);
    std::array<AccountUid, ACC_USER_LIST_SIZE> list{};
    s32 count = 0;
    if (!accountUidIsValid(&uid) &&
        R_SUCCEEDED(accountListAllUsers(list.data(), ACC_USER_LIST_SIZE, &count)) && count > 0) {
      uid = list[0];
    }
    request.user[0] = uid.uid[0];
    request.user[1] = uid.uid[1];
    log_line("[xmb] %s%s%s in place of %016llx", path.c_str(), file.empty() ? "" : " with ", file.c_str(), static_cast<unsigned long long>(host));
    return send(request);
  }

  // The console's own window for this (playerSelect) stops with an error on
  // firmware 22 and takes the console down, so the name is written directly.
  static std::string rename_user(AccountUid uid, const std::string& name) {
    if (!accountUidIsValid(&uid) || name.empty() || name.size() >= sizeof(AccountProfileBase::nickname)) return "bad name";
    std::string why;
    // The first one is of firmware 13 and later, the other had this right before.
    for (const char* service : {"acc:e:u2", "acc:su"}) {
      if (hosversionBefore(13, 0, 0) && std::strcmp(service, "acc:e:u2") == 0) continue;
      Service account{};
      why = report(service, smGetService(&account, service));
      if (!why.empty()) continue;
      Service editor{};
      why = report("GetProfileEditor", serviceDispatchIn(&account, 205, uid, .out_num_objects = 1, .out_objects = &editor));
      if (why.empty()) {
        AccountUserData data{};
        AccountProfileBase base{};
        why = report("profile, read", serviceDispatchOut(&editor, 0, base,
            .buffer_attrs = {SfBufferAttr_FixedSize | SfBufferAttr_HipcPointer | SfBufferAttr_Out},
            .buffers = {{&data, sizeof(data)}}));
        if (why.empty()) {
          std::memset(base.nickname, 0, sizeof(base.nickname));
          std::memcpy(base.nickname, name.data(), name.size());
          why = report("profile, write", serviceDispatchIn(&editor, 100, base,
              .buffer_attrs = {SfBufferAttr_FixedSize | SfBufferAttr_HipcPointer | SfBufferAttr_In},
              .buffers = {{&data, sizeof(data)}}));
        }
        serviceClose(&editor);
      }
      serviceClose(&account);
      if (why.empty()) break;
    }
    return why;
  }

  std::string run(SystemAction action, const std::string& argument) override {
    log_line("[xmb] system action %d", static_cast<int>(action));
    log_flush();
    if (action == SystemAction::restart_menu) return restart_menu();
    if (home_.active) {
      switch (action) {
        case SystemAction::shutdown: return ask(home::Command::shutdown);
        case SystemAction::reboot: return ask(home::Command::reboot);
        case SystemAction::sleep: return ask(home::Command::sleep);
        case SystemAction::album: return ask(home::Command::album);
        case SystemAction::mii: return ask(home::Command::mii);
        case SystemAction::browser: return ask(home::Command::browser, argument);
        default: break;  // these windows open on top of the menu
      }
    }
    if (action != SystemAction::shutdown && action != SystemAction::reboot && action != SystemAction::sleep) menu_behind_window();
    switch (action) {
      case SystemAction::shutdown:
        return power("shutdown", application_ ? appletRequestToShutdown() : appletStartShutdownSequence(), false);
      case SystemAction::reboot:
        return power("reboot", application_ ? appletRequestToReboot() : appletStartRebootSequence(), true);
      case SystemAction::sleep:
        return report("sleep", appletStartSleepSequence(true));
      case SystemAction::album:
        return report("album", albumLaShowAllAlbumFiles());
      case SystemAction::controllers: {
        HidLaControllerSupportArg options;
        hidLaCreateControllerSupportArg(&options);
        // The ordinary call only opens a window when the console thinks one is
        // needed; this one always does, as the HOME menu's own button.
        return window("controllers", [&] { return hidLaShowControllerSupportForSystem(nullptr, &options, true); });
      }
      case SystemAction::create_user:
        return account_window("create user", pselShowUserCreator());
      case SystemAction::edit_user_icon:
        return account_window("edit icon", pselShowUserIconEditor(uid_value(argument)));
      case SystemAction::edit_user_name:
        return rename_user(uid_value(argument.substr(0, 32)), argument.size() > 32 ? argument.substr(32) : std::string{});
      case SystemAction::browser:
        return browse(argument);
      case SystemAction::internet: {
        // The console's own list of networks, the one its settings open.
        const std::string why = window("network settings", [] {
          const u32 as_settings = 1;
          LibAppletArgs arguments;
          libappletArgsCreate(&arguments, 1);
          return libappletLaunch(AppletId_LibraryAppletNetConnect, &arguments, &as_settings, sizeof(as_settings),
                                 nullptr, 0, nullptr);
        });
        if (why.empty()) return {};
        return home_.active ? ask(home::Command::internet) : internet();
      }
      case SystemAction::change_pin:
        return window("parental controls: PIN", [] { return pctlauthChangePasscode(); });
      case SystemAction::amiibo_owner:
      case SystemAction::amiibo_erase:
      case SystemAction::amiibo_restore: {
        const NfpLaAmiiboSettingsStartParam start{};
        NfcDeviceHandle reader{};
        return window("amiibo", [&] {
          if (action == SystemAction::amiibo_owner) {
            return nfpLaStartNicknameAndOwnerSettings(&start, nullptr, nullptr, nullptr, &reader, nullptr, nullptr);
          }
          return action == SystemAction::amiibo_erase ? nfpLaStartGameDataEraser(&start, nullptr, nullptr, &reader)
                                                      : nfpLaStartRestorer(&start, nullptr, nullptr, &reader);
        });
      }
      case SystemAction::restart_menu:
        break;  // above
      case SystemAction::mii:
        return report("mii", miiLaShowMiiEdit(MiiSpecialKeyCode_Normal));
      case SystemAction::remap_buttons: {
        HidLaControllerKeyRemappingArg options;
        hidLaCreateControllerKeyRemappingArg(&options);
        return window("button mapping", [&] {
          return hidLaShowControllerKeyRemappingForSystem(&options, HidLaControllerSupportCaller_System);
        });
      }
      case SystemAction::update_pads: {
        HidLaControllerFirmwareUpdateArg options;
        hidLaCreateControllerFirmwareUpdateArg(&options);
        return window("controller update", [&] {
          return hidLaShowControllerFirmwareUpdateForSystem(&options, HidLaControllerSupportCaller_System);
        });
      }
    }
    return {};
  }

  bool keyboard(const std::string& header, std::string& text, unsigned most) override {
    SwkbdConfig config;
    Result result = swkbdCreate(&config, 0);
    std::array<char, 512> entered{};
    if (R_SUCCEEDED(result)) {
      swkbdConfigMakePresetDefault(&config);
      swkbdConfigSetHeaderText(&config, header.c_str());
      swkbdConfigSetInitialText(&config, text.c_str());
      swkbdConfigSetStringLenMax(&config, most);
      menu_behind_window();
      result = swkbdShow(&config, entered.data(), entered.size());
      swkbdClose(&config);
    }
    log_line("[xmb] keyboard -> 0x%08x", result);
    if (R_FAILED(result)) return false;
    text = entered.data();
    return true;
  }

  // --------------------------------------------------------------- status
  DeviceStatus status() override {
    DeviceStatus out;
    u32 charge = 0;
    if (psm_ && R_SUCCEEDED(psmGetBatteryChargePercentage(&charge))) {
      out.battery = static_cast<int>(charge);
      PsmChargerType charger = PsmChargerType_Unconnected;
      out.charging = R_SUCCEEDED(psmGetChargerType(&charger)) && charger != PsmChargerType_Unconnected;
    }
    NifmInternetConnectionType type{};
    NifmInternetConnectionStatus state{};
    u32 strength = 0;
    if (nifm_ && R_SUCCEEDED(nifmGetInternetConnectionStatus(&type, &strength, &state)) &&
        state == NifmInternetConnectionStatus_Connected) {
      out.network = type == NifmInternetConnectionType_Ethernet ? 2 : 1;
      out.signal = static_cast<int>(std::min<u32>(strength, 3));
    }
    return out;
  }

  SystemInfo system_info() override {
    SystemInfo out;
    if (setsys_) {
      SetSysFirmwareVersion firmware{};
      if (R_SUCCEEDED(setsysGetFirmwareVersion(&firmware))) {
        out.firmware = fixed_string(firmware.display_version);
      }
      SetSysDeviceNickName nickname{};
      if (R_SUCCEEDED(setsysGetDeviceNickname(&nickname))) {
        out.nickname = one_line(fixed_string(nickname.nickname));
      }
      SetSysProductModel model{};
      if (R_SUCCEEDED(setsysGetProductModel(&model))) {
        out.model = model == SetSysProductModel_Aula   ? "Switch OLED"
                    : model == SetSysProductModel_Hoag ? "Switch Lite"
                    : model == SetSysProductModel_Iowa ? "Switch v2"
                    : model == SetSysProductModel_Nx   ? "Switch v1"
                                                       : "";
      }
      SetSysSerialNumber serial{};
      if (R_SUCCEEDED(setsysGetSerialNumber(&serial))) out.serial = one_line(fixed_string(serial.number));
    }
    u32 address = 0;
    if (nifm_ && R_SUCCEEDED(nifmGetCurrentIpAddress(&address)) && address != 0) {
      char text[20];
      std::snprintf(text, sizeof(text), "%u.%u.%u.%u", address & 0xFF, address >> 8 & 0xFF,
                    address >> 16 & 0xFF, address >> 24);
      out.ip = text;
      out.network = network_name();
      u32 now = 0, mask = 0, gateway = 0, first = 0, second = 0;
      if (R_SUCCEEDED(nifmGetCurrentIpConfigInfo(&now, &mask, &gateway, &first, &second))) {
        const auto dotted = [&](u32 value) {
          std::snprintf(text, sizeof(text), "%u.%u.%u.%u", value & 0xFF, value >> 8 & 0xFF, value >> 16 & 0xFF, value >> 24);
          return std::string(text);
        };
        if (gateway != 0) out.gateway = dotted(gateway);
        if (first != 0) out.dns = dotted(first);
        if (second != 0) out.dns += ", " + dotted(second);
      }
    }
    if (ns_) {
      const auto space = [](NcmStorageId storage, std::uint64_t& free, std::uint64_t& total) {
        s64 value = 0;
        if (R_SUCCEEDED(nsGetFreeSpaceSize(storage, &value))) free = static_cast<std::uint64_t>(value);
        if (R_SUCCEEDED(nsGetTotalSpaceSize(storage, &value))) total = static_cast<std::uint64_t>(value);
      };
      space(NcmStorageId_SdCard, out.sd_free, out.sd_total);
      space(NcmStorageId_BuiltInUser, out.nand_free, out.nand_total);
    }
    return out;
  }

  std::uint64_t title_size(std::uint64_t id) override {
    if (!ns_) return 0;
    // Four storage entries of {storage id, application, patch, add-on} sizes.
    NsApplicationOccupiedSize raw{};
    if (R_FAILED(nsCalculateApplicationOccupiedSize(id, &raw))) return 0;
    struct Entry {
      u8 storage;
      u8 pad[7];
      u64 application;
      u64 patch;
      u64 add_on;
    };
    static_assert(sizeof(Entry) * 4 == sizeof(raw));
    std::array<Entry, 4> entries{};
    std::memcpy(entries.data(), &raw, sizeof(raw));
    std::uint64_t total = 0;
    for (const Entry& entry : entries) {
      if (entry.storage != 0) total += entry.application + entry.patch + entry.add_on;
    }
    return total < (1ULL << 42) ? total : 0;  // anything above 4 TB is a misread
  }

  int brightness() override {
    float value = 0.0f;
    if (!lbl_ || R_FAILED(lblGetCurrentBrightnessSetting(&value))) return -1;
    return std::clamp(static_cast<int>(value * 100.0f + 0.5f), 0, 100);
  }

  void set_brightness(int percent) override {
    if (!lbl_) return;
    lblSetCurrentBrightnessSetting(static_cast<float>(std::clamp(percent, 5, 100)) / 100.0f);
    lblApplyCurrentBrightnessSettingToBacklight();
  }

  // ------------------------------------------------------ console settings
  int system_get(SystemOption option) override {
    bool flag = false;
    const auto yes_no = [&](Result result) { return R_SUCCEEDED(result) ? (flag ? 1 : 0) : -1; };
    switch (option) {
      case SystemOption::volume: {
        AudioTarget target{};
        s32 value = 0, low = 0, high = 0;
        if (!volume_range(target, low, high) || R_FAILED(audctlGetTargetVolume(&value, target))) {
          return -1;
        }
        return ((value - low) * 100 + (high - low) / 2) / (high - low);
      }
      case SystemOption::auto_brightness:
        return lbl_ ? yes_no(lblIsAutoBrightnessControlEnabled(&flag)) : -1;
      case SystemOption::wireless:
        return nifm_ ? yes_no(nifmIsWirelessCommunicationEnabled(&flag)) : -1;
      case SystemOption::tv_sound: return sound_mode(AudioTarget_Tv);
      case SystemOption::speaker_sound: return sound_mode(AudioTarget_Speaker);
      case SystemOption::headphone_sound: return sound_mode(AudioTarget_Headphone);
      case SystemOption::language: return language_;
      case SystemOption::region: {
        SetRegion region{};
        if (R_FAILED(setInitialize())) return -1;
        const Result result = setGetRegionCode(&region);
        setExit();
        return R_SUCCEEDED(result) ? static_cast<int>(region) : -1;
      }
      default:
        break;
    }
    if (!setsys_) return -1;
    switch (option) {
      case SystemOption::bluetooth: return yes_no(setsysGetBluetoothEnableFlag(&flag));
      case SystemOption::nfc: return yes_no(setsysGetNfcEnableFlag(&flag));
      case SystemOption::auto_clock:
        return yes_no(setsysIsUserSystemClockAutomaticCorrectionEnabled(&flag));
      case SystemOption::auto_download:
        return yes_no(setsysGetAutomaticApplicationDownloadFlag(&flag));
      case SystemOption::auto_firmware: return yes_no(setsysGetAutoUpdateEnableFlag(&flag));
      case SystemOption::error_reports:
        return yes_no(setsysGetConsoleInformationUploadFlag(&flag));
      case SystemOption::lock_screen: return yes_no(setsysGetLockScreenFlag(&flag));
      case SystemOption::usb3: return yes_no(setsysGetUsb30EnableFlag(&flag));
      case SystemOption::battery_percent: return yes_no(setsysGetBatteryPercentageFlag(&flag));
      case SystemOption::zoom: return yes_no(setsysGetZoomFlag(&flag));
      case SystemOption::keyboard_layout: {
        SetKeyboardLayout layout{};
        return R_SUCCEEDED(setsysGetKeyboardLayout(&layout)) ? static_cast<int>(layout) : -1;
      }
      case SystemOption::parental_pin: {
        if (R_FAILED(pctlInitialize())) return -1;
        const Result result = pctlIsRestrictionEnabled(&flag);
        pctlExit();
        return yes_no(result);
      }
      case SystemOption::sleep_handheld:
      case SystemOption::sleep_docked: {
        SetSysSleepSettings sleep{};
        if (R_FAILED(setsysGetSleepSettings(&sleep))) return -1;
        return option == SystemOption::sleep_handheld ? sleep.handheld_sleep_plan
                                                      : sleep.console_sleep_plan;
      }
      case SystemOption::sleep_saver: return home::sleep_saver(home::Places{});
      case SystemOption::system_theme: {
        ColorSetId color{};
        return R_SUCCEEDED(setsysGetColorSetId(&color)) ? static_cast<int>(color) : -1;
      }
      case SystemOption::album_storage: {
        SetSysPrimaryAlbumStorage storage{};
        return R_SUCCEEDED(setsysGetPrimaryAlbumStorage(&storage)) ? static_cast<int>(storage) : -1;
      }
      case SystemOption::vibration: {
        float volume = 0.0f;
        if (R_FAILED(setsysGetVibrationMasterVolume(&volume))) return -1;
        return std::clamp(static_cast<int>(volume * 100.0f + 0.5f), 0, 100);
      }
      case SystemOption::tv_resolution:
      case SystemOption::tv_range:
      case SystemOption::tv_cec:
      case SystemOption::tv_burn_in: {
        SetSysTvSettings tv{};
        if (R_FAILED(setsysGetTvSettings(&tv))) return -1;
        if (option == SystemOption::tv_resolution) return tv.tv_resolution;
        if (option == SystemOption::tv_range) return tv.rgb_range;
        return (tv.flags & (option == SystemOption::tv_cec ? kTvCec : kTvBurnIn)) != 0 ? 1 : 0;
      }
      case SystemOption::mute_unplugged: return yes_no(setsysGetSpeakerAutoMuteFlag(&flag));
      case SystemOption::wired_pads: return yes_no(setsysGetUsbFullKeyEnableFlag(&flag));
      case SystemOption::touch_mode: {
        SetSysTouchScreenMode mode{};
        return R_SUCCEEDED(setsysGetTouchScreenMode(&mode)) ? static_cast<int>(mode) : -1;
      }
      case SystemOption::notice_volume:
      case SystemOption::notice_downloads:
      case SystemOption::notice_news: {
        SetSysNotificationSettings notices{};
        if (R_FAILED(setsysGetNotificationSettings(&notices))) return -1;
        if (option == SystemOption::notice_volume) return notices.volume;
        return (notices.flags & (option == SystemOption::notice_news ? kNoticeNews : kNoticeDownloads)) != 0 ? 1 : 0;
      }
      default: return -1;
    }
  }

  int sleep_after() override {
    static constexpr std::array<int, 5> kHandheld{60, 180, 300, 600, 1800};
    static constexpr std::array<int, 5> kDocked{3600, 7200, 10800, 21600, 43200};
    const bool docked = appletGetOperationMode() == AppletOperationMode_Console;
    const int plan = system_get(docked ? SystemOption::sleep_docked : SystemOption::sleep_handheld);
    if (plan < 0 || plan > 4) return 0;
    return (docked ? kDocked : kHandheld)[static_cast<std::size_t>(plan)];
  }
  std::string system_set(SystemOption option, int value) override {
    const bool on = value != 0;
    log_line("[xmb] console setting %d = %d", static_cast<int>(option), value);
    switch (option) {
      case SystemOption::volume: {
        AudioTarget target{};
        s32 low = 0, high = 0;
        if (!volume_range(target, low, high)) return "audctl";
        const s32 level = low + ((high - low) * std::clamp(value, 0, 100) + 50) / 100;
        return report("volume", audctlSetTargetVolume(target, level));
      }
      case SystemOption::auto_brightness:
        return report("auto brightness",
                      on ? lblEnableAutoBrightnessControl() : lblDisableAutoBrightnessControl());
      case SystemOption::wireless:
        return report("wireless", nifmSetWirelessCommunicationEnabled(on));
      case SystemOption::bluetooth: return report("bluetooth", setsysSetBluetoothEnableFlag(on));
      case SystemOption::nfc: return report("nfc", setsysSetNfcEnableFlag(on));
      case SystemOption::auto_clock:
        // The setting is only read when the console starts; the running service is told too.
        (void)with_clock([on] { return correct_clock(on); }, "auto clock now");
        __libnx_init_time();  // the clock of this program follows
        return report("auto clock", setsysSetUserSystemClockAutomaticCorrectionEnabled(on));
      case SystemOption::auto_download:
        return report("auto download", setsysSetAutomaticApplicationDownloadFlag(on));
      case SystemOption::auto_firmware:
        return report("auto update", setsysSetAutoUpdateEnableFlag(on));
      case SystemOption::error_reports:
        return report("error reports", setsysSetConsoleInformationUploadFlag(on));
      case SystemOption::lock_screen: return report("lock screen", setsysSetLockScreenFlag(on));
      case SystemOption::usb3: return report("usb 3.0", setsysSetUsb30EnableFlag(on));
      case SystemOption::battery_percent: return report("battery percentage", setsysSetBatteryPercentageFlag(on));
      case SystemOption::zoom: return report("zoom", setsysSetZoomFlag(on));
      case SystemOption::keyboard_layout:
        return report("keyboard layout", setsysSetKeyboardLayout(static_cast<SetKeyboardLayout>(value)));
      case SystemOption::parental_pin: return "ENOTSUP";  // only its own window changes it
      case SystemOption::sleep_handheld:
      case SystemOption::sleep_docked: {
        SetSysSleepSettings sleep{};
        const Result result = setsysGetSleepSettings(&sleep);
        if (R_FAILED(result)) return report("sleep settings", result);
        (option == SystemOption::sleep_handheld ? sleep.handheld_sleep_plan
                                                : sleep.console_sleep_plan) = value;
        const std::string why = report("sleep settings", setsysSetSleepSettings(&sleep));
        // Without this the new time counts from the next start of the console.
        if (why.empty()) (void)report("idle policy", appletLoadAndApplyIdlePolicySettings());
        return why;
      }
      case SystemOption::sleep_saver: {
        const std::string why = home::set_sleep_saver(home::Places{}, on);
        log_line("[xmb] sleep saver %s: %s", on ? "on" : "off", why.empty() ? "written" : why.c_str());
        return why;
      }
      case SystemOption::system_theme:
        return report("colour set", setsysSetColorSetId(static_cast<ColorSetId>(value)));
      case SystemOption::album_storage:
        return report("album storage",
                      setsysSetPrimaryAlbumStorage(static_cast<SetSysPrimaryAlbumStorage>(value)));
      case SystemOption::vibration:
        return report("vibration",
                      setsysSetVibrationMasterVolume(static_cast<float>(value) / 100.0f));
      case SystemOption::tv_resolution:
      case SystemOption::tv_range:
      case SystemOption::tv_cec:
      case SystemOption::tv_burn_in: {
        SetSysTvSettings tv{};
        const Result result = setsysGetTvSettings(&tv);
        if (R_FAILED(result)) return report("tv settings", result);
        const u32 bit = option == SystemOption::tv_cec ? kTvCec : kTvBurnIn;
        if (option == SystemOption::tv_resolution) {
          tv.tv_resolution = value;
        } else if (option == SystemOption::tv_range) {
          tv.rgb_range = value;
        } else {
          tv.flags = on ? tv.flags | bit : tv.flags & ~bit;
        }
        return report("tv settings", setsysSetTvSettings(&tv));
      }
      case SystemOption::tv_sound: return set_sound_mode(AudioTarget_Tv, 0, value);
      case SystemOption::speaker_sound: return set_sound_mode(AudioTarget_Speaker, 1, value);
      case SystemOption::headphone_sound: return set_sound_mode(AudioTarget_Headphone, 2, value);
      case SystemOption::mute_unplugged: return report("speaker auto mute", setsysSetSpeakerAutoMuteFlag(on));
      case SystemOption::wired_pads: {
        const Result result = setsysSetUsbFullKeyEnableFlag(on);
        if (R_SUCCEEDED(result) && R_SUCCEEDED(hidsysInitialize())) {  // at once, not at the next start
          (void)report("usb controllers now", hidsysEnableUsbFullKeyController(on));
          hidsysExit();
        }
        return report("usb controllers", result);
      }
      case SystemOption::touch_mode:
        return report("touch screen mode", setsysSetTouchScreenMode(static_cast<SetSysTouchScreenMode>(value)));
      case SystemOption::notice_volume:
      case SystemOption::notice_downloads:
      case SystemOption::notice_news: {
        SetSysNotificationSettings notices{};
        const Result result = setsysGetNotificationSettings(&notices);
        if (R_FAILED(result)) return report("notifications", result);
        const u32 bit = option == SystemOption::notice_news ? kNoticeNews : kNoticeDownloads;
        if (option == SystemOption::notice_volume) {
          notices.volume = value;
        } else {
          notices.flags = on ? notices.flags | bit : notices.flags & ~bit;
        }
        return report("notifications", setsysSetNotificationSettings(&notices));
      }
      case SystemOption::language: {
        Result result = setInitialize();
        if (R_FAILED(result)) return report("language", result);
        u64 code = 0;
        result = setMakeLanguageCode(static_cast<SetLanguage>(value), &code);
        setExit();
        if (R_SUCCEEDED(result)) result = setsysSetLanguageCode(code);
        if (R_SUCCEEDED(result)) language_ = static_cast<SetLanguage>(value);
        return report("language", result);
      }
      case SystemOption::region: return report("region", setsysSetRegionCode(static_cast<SetRegion>(value)));
    }
    return {};
  }

  // ---------------------------------------------------- lists of the console
  std::vector<SystemEntry> system_list(SystemList list) override {
    switch (list) {
      case SystemList::networks: return networks();
      case SystemList::nearby: return nearby();
      case SystemList::headphones: return headphones();
      case SystemList::pads: return pads();
      case SystemList::software: return software();
      case SystemList::saves: return saves();
      case SystemList::time_zones: return time_zones();
    }
    return {};
  }

  std::string system_do(SystemCommand command, const std::string& id) override {
    switch (command) {
      case SystemCommand::archive_title:
        log_line("[xmb] archiving %s", id.c_str());
        return report("nsDeleteApplicationEntity", nsDeleteApplicationEntity(std::strtoull(id.c_str(), nullptr, 16)));
      case SystemCommand::delete_save:
        log_line("[xmb] deleting save %s", id.c_str());
        return report("nsDeleteSaveData", nsDeleteSaveData(FsSaveDataSpaceId_User, std::strtoull(id.c_str(), nullptr, 16)));
      case SystemCommand::time_zone: {
        TimeLocationName name{};
        if (id.empty() || id.size() >= sizeof(name.name)) return "ENAMETOOLONG";
        id.copy(name.name, sizeof(name.name) - 1);
        const std::string why = with_clock([&] { return timeSetDeviceLocationName(&name); }, "time zone");
        __libnx_init_time();  // the clock of this program follows
        return why;
      }
      case SystemCommand::clock: return set_clock(id);
      default: break;
    }
    const Result opened = btmsysInitialize();
    if (R_FAILED(opened)) return report("btm:sys", opened);
    BtdrvAddress address{};
    for (std::size_t i = 0; i < 6 && id.size() == 12; ++i) {
      address.address[i] = static_cast<u8>(std::strtoul(id.substr(i * 2, 2).c_str(), nullptr, 16));
    }
    std::string why;
    switch (command) {
      case SystemCommand::headphones_search: why = report("headphones: search", btmsysStartAudioDeviceDiscovery()); break;
      case SystemCommand::headphones_stop: why = report("headphones: stop", btmsysStopAudioDeviceDiscovery()); break;
      case SystemCommand::headphones_connect: why = report("headphones: connect", btmsysConnectAudioDevice(address)); break;
      case SystemCommand::headphones_disconnect:
        why = report("headphones: disconnect", btmsysDisconnectAudioDevice(address));
        break;
      case SystemCommand::headphones_forget: why = report("headphones: forget", btmsysRemoveAudioDevicePairing(address)); break;
      case SystemCommand::pads_forget: why = report("controllers: forget", btmsysClearGamepadPairingDatabase()); break;
      default: break;
    }
    btmsysExit();
    return why;
  }

  std::string set_nickname(const std::string& name) override {
    SetSysDeviceNickName nickname{};
    std::snprintf(nickname.nickname, sizeof(nickname.nickname), "%s", name.c_str());
    return report("console name", setsysSetDeviceNickname(&nickname));
  }

  std::string delete_title(std::uint64_t id) override {
    log_line("[xmb] deleting %016llx", static_cast<unsigned long long>(id));
    return report("nsDeleteApplicationCompletely", nsDeleteApplicationCompletely(id));
  }

  std::tm local_time() override {
    const std::time_t now = std::time(nullptr);
    std::tm out{};
    localtime_r(&now, &out);
    return out;
  }

  int language() override {
    switch (language_) {
      case SetLanguage_RU: return xmb::kRussian;
      case SetLanguage_ES:
      case SetLanguage_ES419: return xmb::kSpanish;
      case SetLanguage_FR:
      case SetLanguage_FRCA: return xmb::kFrench;
      case SetLanguage_DE: return xmb::kGerman;
      case SetLanguage_IT: return xmb::kItalian;
      case SetLanguage_PT:
      case SetLanguage_PTBR: return xmb::kPortuguese;
      case SetLanguage_JA: return xmb::kJapanese;
      default: return xmb::kEnglish;
    }
  }
  // Where a game keeps its name in that language. NACP order: American English,
  // British English, Japanese, French, German, Latin American Spanish, Spanish,
  // Italian, Dutch, Canadian French, Portuguese, Russian, Korean, Traditional
  // and Simplified Chinese, Brazilian Portuguese.
  std::size_t name_index() const {
    switch (language_) {
      case SetLanguage_ENGB: return 1;
      case SetLanguage_JA: return 2;
      case SetLanguage_FR: return 3;
      case SetLanguage_DE: return 4;
      case SetLanguage_ES419: return 5;
      case SetLanguage_ES: return 6;
      case SetLanguage_IT: return 7;
      case SetLanguage_NL: return 8;
      case SetLanguage_FRCA: return 9;
      case SetLanguage_PT: return 10;
      case SetLanguage_RU: return 11;
      case SetLanguage_KO: return 12;
      case SetLanguage_PTBR: return 15;
      default: return 0;
    }
  }
  bool application_mode() override { return application_; }

  // ---------------------------------------------------------------- audio
  void play(Sound sound) override {
    if (!audio_ || ui_volume_ <= 0) return;
    const std::lock_guard lock(sound_mutex_);
    Mix_Chunk* chunk = chunks_[static_cast<std::size_t>(sound)];
    if (chunk != nullptr) {
      Mix_PlayChannel(-1, chunk, 0);
    } else if (sounds_busy_ && sound == Sound::arrive) {
      arrives_ = true;  // as soon as it is read
    }
  }

  void set_volumes(int ui, int music) override {
    static constexpr std::array<int, 4> kLevels{0, 34, 74, MIX_MAX_VOLUME};
    ui_volume_ = kLevels[static_cast<std::size_t>(std::clamp(ui, 0, 3))];
    music_volume_ = kLevels[static_cast<std::size_t>(std::clamp(music, 0, 3))];
    const std::lock_guard lock(sound_mutex_);
    for (Mix_Chunk* chunk : chunks_) {
      if (chunk != nullptr) Mix_VolumeChunk(chunk, ui_volume_);
    }
    if (audio_) Mix_VolumeMusic(music_volume_);
  }

  void load_way(const std::string& name) override {
    want_sounds(nullptr, &name);
  }

  void load_sounds(const std::string& folder) override { want_sounds(&folder, nullptr); }

  // Unpacking them takes tens of milliseconds: a thread does it, the way back
  // from a game first.
  void want_sounds(const std::string* folder, const std::string* way) {
    if (!audio_) return;
    const std::lock_guard lock(sound_mutex_);
    if (folder != nullptr) want_folder_ = *folder;
    if (way != nullptr) want_way_ = *way;
    if (sounds_busy_ || (want_folder_ == sound_folder_ && want_way_ == way_)) return;
    if (sound_thread_.joinable()) sound_thread_.join();  // it is over
    sounds_busy_ = true;
    sound_thread_ = std::thread([this] {
      prepare_worker();
      read_sounds();
    });
  }
  void read_sounds() {
    std::unique_lock lock(sound_mutex_);
    while (true) {
      if (want_way_ != way_) {
        way_ = want_way_;
        const std::string name = *way_;
        lock.unlock();
        for (const auto& [sound, end] : {std::pair{Sound::arrive, "_home.ogg"}, std::pair{Sound::leave, "_go.ogg"}}) {
          put_sound(sound, name.empty() ? nullptr : Mix_LoadWAV(("romfs:/sounds/" + name + end).c_str()));
        }
        lock.lock();
      } else if (want_folder_ != sound_folder_) {
        sound_folder_ = want_folder_;
        const std::string folder = *sound_folder_;
        lock.unlock();
        static constexpr std::array<const char*, 6> kFiles{"down", "up", "ok", "cancel", "notice", "launch"};
        for (std::size_t i = 0; i < kFiles.size(); ++i) {
          Mix_Chunk* chunk = nullptr;
          if (!folder.empty()) {
            for (const char* ext : {".ogg", ".wav"}) {
              const std::string own = folder + "/" + kFiles[i] + ext;
              if (chunk == nullptr && file_exists(own)) chunk = Mix_LoadWAV(own.c_str());
            }
          }
          if (chunk == nullptr) chunk = Mix_LoadWAV((std::string("romfs:/sounds/") + kFiles[i] + ".ogg").c_str());
          if (chunk == nullptr) log_line("[xmb] sound %s: %s", kFiles[i], Mix_GetError());
          put_sound(static_cast<Sound>(i), chunk);
        }
        lock.lock();
      } else {
        sounds_busy_ = arrives_ = false;
        return;
      }
    }
  }
  void put_sound(Sound sound, Mix_Chunk* chunk) {
    Mix_Chunk* old = nullptr;
    {
      const std::lock_guard lock(sound_mutex_);
      old = std::exchange(chunks_[static_cast<std::size_t>(sound)], chunk);
      if (chunk != nullptr) Mix_VolumeChunk(chunk, ui_volume_);
      if (chunk != nullptr && sound == Sound::arrive && std::exchange(arrives_, false)) Mix_PlayChannel(-1, chunk, 0);
    }
    if (old != nullptr) Mix_FreeChunk(old);  // also stops it
  }

  void music_play(const std::string& path, bool loop) override {
    if (!audio_ || (path == music_path_ && Mix_PlayingMusic() != 0)) return;
    music_stop();
    music_ = Mix_LoadMUS(path.c_str());
    if (music_ == nullptr) {
      log_line("[xmb] music %s: %s", path.c_str(), Mix_GetError());
      return;
    }
    music_path_ = path;
    Mix_FadeInMusic(music_, loop ? -1 : 1, loop ? 600 : 0);
    Mix_VolumeMusic(music_volume_);
  }

  void music_stop() override {
    if (music_ == nullptr) return;
    Mix_HaltMusic();
    Mix_FreeMusic(music_);
    music_ = nullptr;
    music_path_.clear();
  }

  bool music_playing() override { return music_ != nullptr && Mix_PlayingMusic() != 0; }
  void set_mixer(std::function<void(std::int16_t*, std::size_t)> mixer) override {
    if (!audio_) return;
    int rate = 0;
    int channels = 0;
    Uint16 format = 0;
    Mix_QuerySpec(&rate, &format, &channels);
    if (rate != 48000 || channels != 2 || format != AUDIO_S16SYS) {
      log_line("[xmb] video sound is off: output is %d Hz, %d channels", rate, channels);
      return;
    }
    Mix_SetPostMix(nullptr, nullptr);  // waits for the audio thread
    mixer_ = std::move(mixer);
    if (!mixer_) return;
    Mix_SetPostMix([](void* self, Uint8* stream, int size) {
      static_cast<SwitchPlatform*>(self)->mixer_(reinterpret_cast<std::int16_t*>(stream),
                                                 static_cast<std::size_t>(size) / 4);
    }, this);
  }

  void backlight(bool on) override {
    if (lit_ == on) return;
    lit_ = on;
    if (!lbl_) return;
    (void)report(on ? "backlight on" : "backlight off", on ? lblSwitchBacklightOn(0) : lblSwitchBacklightOff(0));
  }
  void keep_awake(bool on) override { (void)report("media playback state", appletSetMediaPlaybackState(on)); }

  // -------------------------------------------------------------- artwork
  void art_key(const std::string& key) override { art_.set_key(key); }
  void art_search(ArtKind kind, const std::string& name) override {
    start_art();
    art_.search(kind, name);
  }
  void startup_search(const std::string& text, int page) override {
    start_art();
    art_.search_startups(text, page);
  }
  void theme_search(const ThemeQuery& query) override {
    start_art();
    art_.search_themes(query);
  }
  void art_stop_download() override { art_.stop_download(); }
  void art_cancel() override { art_.cancel(); }
  bool art_results(std::vector<ArtItem>& out) override { return art_.results(out); }
  void art_fetch(const ArtItem& item, const std::string& stem) override {
    start_art();
    art_.fetch(item, stem);
  }
  ArtDownload art_download() override { return art_.download(); }
  void art_request(std::uint64_t id, const std::string& name, const std::string& stem,
                   bool everywhere) override {
    start_art();
    art_.request(id, name, stem, everywhere);
  }
  std::uint64_t art_poll() override { return art_.poll(); }
  void cover_request(std::vector<CoverWanted> list) override {
    if (!list.empty()) start_art();
    art_.covers(std::move(list));
  }
  bool cover_poll(std::uint64_t& id, std::string& path) override { return art_.cover(id, path); }

 private:
  struct Known {
    std::uint64_t updated = 0;
    std::string name;
    std::string author;
    std::string version;
  };

  // The network is opened by the first request that needs it.
  bool open_network() {
    if (!socket_) service("sockets", socketInitializeDefault(), socket_);
    if (!ssl_) service("ssl", sslInitialize(3), ssl_);
    if (!curl_) curl_ = curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK;  // before any thread uses it
    return socket_ && ssl_ && curl_;
  }
  void start_art() {
    (void)open_network();
    art_.start([this] { prepare_worker(); });
  }

  bool volume_range(AudioTarget& target, s32& low, s32& high) const {
    return audctl_ && R_SUCCEEDED(audctlGetActiveOutputTarget(&target)) &&
           R_SUCCEEDED(audctlGetTargetVolumeMin(&low)) &&
           R_SUCCEEDED(audctlGetTargetVolumeMax(&high)) && high > low;
  }

  static std::string internet() {
    // With a working connection there is nothing to ask and no window opens.
    NifmRequest request{};
    Result result = nifmCreateRequest(&request, true);
    if (R_FAILED(result)) return report("network request", result);
    // The window only opens for a request that has been refused.
    result = nifmRequestSubmitAndWait(&request);
    if (R_SUCCEEDED(result)) result = nifmLaHandleNetworkRequestResult(&request);
    log_line("[xmb] network window -> 0x%08x", result);
    nifmRequestClose(&request);
    return {};
  }

  static void service(const char* name, Result result, bool& ready) {
    ready = R_SUCCEEDED(result);
    if (!ready) log_line("[xmb] service %s unavailable: 0x%08x", name, result);
  }

  static bool same_file(const std::string& a, const std::string& b) {
    const auto tail = [](const std::string& path) {
      return path.starts_with("sdmc:") ? path.substr(5) : path;
    };
    return strcasecmp(tail(a).c_str(), tail(b).c_str()) == 0;
  }

  // Reading control data takes tens of milliseconds per game, so names are
  // kept between starts and only new or updated games are read again.
  std::string cache_path() const { return std::string(XMB_DATA_DIR) + "/cache/titles.txt"; }
  std::string cache_header() const {
    return "switchxmb-titles-2 " + std::to_string(static_cast<int>(language_));
  }

  std::map<std::uint64_t, Known> load_title_cache() const {
    std::map<std::uint64_t, Known> out;
    std::ifstream file(cache_path());
    std::string line;
    if (!std::getline(file, line) || line != cache_header()) return out;
    while (std::getline(file, line)) {
      std::array<std::string, 5> part;
      std::istringstream fields(line);
      std::size_t count = 0;
      while (count < part.size() && std::getline(fields, part[count], '\t')) ++count;
      if (count < 3) continue;
      out[std::strtoull(part[0].c_str(), nullptr, 16)] = {
          std::strtoull(part[1].c_str(), nullptr, 16), part[2], part[3], part[4]};
    }
    return out;
  }

  void save_title_cache(const std::map<std::uint64_t, Known>& known) const {
    std::ostringstream out;
    out << cache_header() << '\n';
    for (const auto& [id, title] : known) {
      out << hex16(id) << '\t' << hex16(title.updated) << '\t' << title.name << '\t'
          << title.author << '\t' << title.version << '\n';
    }
    const std::string text = out.str();
    if (!write_file(cache_path(), text.data(), text.size())) {
      log_line("[xmb] cannot write the title cache");
    }
  }

  void read_control(TitleInfo& title, const std::string& icon_path,
                    NsApplicationControlData& control) const {
    std::memset(&control, 0, sizeof(control));
    u64 size = 0;
    const Result result = nsGetApplicationControlData(NsApplicationControlSource_Storage, title.id,
                                                      &control, sizeof(control), &size);
    if (R_FAILED(result)) {
      log_line("[xmb] control data %016llx -> 0x%08x", static_cast<unsigned long long>(title.id),
               result);
      return;
    }
    std::vector<NacpLanguageEntry> names;
    const NacpLanguageEntry* entry = nullptr;
    if (inflate_names(control.nacp, names)) {
      for (const std::size_t index : {name_index(), std::size_t{0}, std::size_t{1}}) {
        if (names[index].name[0] != '\0') {
          entry = &names[index];
          break;
        }
      }
      for (std::size_t i = 0; entry == nullptr && i < names.size(); ++i) {
        if (names[i].name[0] != '\0') entry = &names[i];
      }
    } else {
      NacpLanguageEntry* chosen = nullptr;
      if (R_SUCCEEDED(nsGetApplicationDesiredLanguage(&control.nacp, &chosen))) entry = chosen;
    }
    if (entry != nullptr) {
      title.name = one_line(fixed_string(entry->name));
      title.author = one_line(fixed_string(entry->author));
    }
    title.version = one_line(fixed_string(control.nacp.display_version));
    if (size > sizeof(NacpStruct) &&
        write_file(icon_path, control.icon,
                   std::min<std::size_t>(size - sizeof(NacpStruct), sizeof(control.icon)))) {
      title.icon = icon_path;
    }
  }

  static void collect_nro(const std::string& folder, int depth, std::vector<std::string>& out) {
    DIR* dir = opendir(folder.c_str());
    if (dir == nullptr) return;
    std::vector<std::string> folders;
    while (const dirent* entry = readdir(dir)) {
      const std::string name = entry->d_name;
      if (name.empty() || name.front() == '.') continue;
      if (entry->d_type == DT_DIR) {
        folders.push_back(folder + "/" + name);
      } else if (name.size() > 4 && strcasecmp(name.c_str() + name.size() - 4, ".nro") == 0) {
        out.push_back(folder + "/" + name);
      }
    }
    closedir(dir);
    if (depth <= 0) return;
    for (const std::string& next : folders) collect_nro(next, depth - 1, out);
  }

  // A copy that was cut short has its tail missing: the pictures and fonts.
  static bool complete_nro(const std::string& path) {
    std::FILE* file = std::fopen(path.c_str(), "rb");
    if (file == nullptr) return false;
    NroHeader header{};
    NroAssetHeader assets{};
    bool good = std::fseek(file, sizeof(NroStart), SEEK_SET) == 0 &&
                std::fread(&header, 1, sizeof(header), file) == sizeof(header) && header.magic == NROHEADER_MAGIC &&
                std::fseek(file, static_cast<long>(header.size), SEEK_SET) == 0 &&
                std::fread(&assets, 1, sizeof(assets), file) == sizeof(assets) &&
                assets.magic == NROASSETHEADER_MAGIC && assets.romfs.size > 0;
    good = good && std::fseek(file, 0, SEEK_END) == 0 &&
           static_cast<u64>(std::ftell(file)) >= header.size + assets.romfs.offset + assets.romfs.size;
    std::fclose(file);
    return good;
  }

  static bool read_nro(const std::string& path, HomebrewInfo& app) {
    std::FILE* file = std::fopen(path.c_str(), "rb");
    if (file == nullptr) return false;
    const auto read_at = [&](u64 offset, void* to, std::size_t size) {
      return std::fseek(file, static_cast<long>(offset), SEEK_SET) == 0 &&
             std::fread(to, 1, size, file) == size;
    };
    NroHeader header{};
    if (!read_at(sizeof(NroStart), &header, sizeof(header)) || header.magic != NROHEADER_MAGIC) {
      std::fclose(file);
      return false;
    }
    app.path = path;
    if (struct stat info{}; stat(path.c_str(), &info) == 0) app.changed = static_cast<std::int64_t>(info.st_mtime);
    const std::size_t slash = path.rfind('/');
    app.name = path.substr(slash + 1, path.size() - slash - 5);
    NroAssetHeader assets{};
    if (read_at(header.size, &assets, sizeof(assets)) && assets.magic == NROASSETHEADER_MAGIC) {
      auto nacp = std::make_unique<NacpStruct>();
      if (assets.nacp.size >= sizeof(NacpStruct) &&
          read_at(header.size + assets.nacp.offset, nacp.get(), sizeof(NacpStruct))) {
        NacpLanguageEntry* entry = nullptr;
        if (R_SUCCEEDED(nacpGetLanguageEntry(nacp.get(), &entry)) && entry != nullptr) {
          const std::string name = one_line(fixed_string(entry->name));
          if (!name.empty()) app.name = name;
          app.author = one_line(fixed_string(entry->author));
        }
        app.version = one_line(fixed_string(nacp->display_version));
      }
      if (assets.icon.size > 0 && assets.icon.size < (1U << 20)) {
        // FNV-1a of path and size names the cached copy.
        std::uint64_t hash = 14695981039346656037ULL;
        for (const char c : path + std::to_string(header.size) + "/" + std::to_string(assets.icon.size)) {
          hash = (hash ^ static_cast<unsigned char>(c)) * 1099511628211ULL;
        }
        const std::string icon = std::string(kNroCacheDir) + "/" + hex16(hash) + ".jpg";
        if (file_exists(icon)) {
          app.icon = icon;
        } else {
          std::vector<u8> image(static_cast<std::size_t>(assets.icon.size));
          if (read_at(header.size + assets.icon.offset, image.data(), image.size()) &&
              write_file(icon, image.data(), image.size())) {
            app.icon = icon;
          }
        }
      }
    }
    std::fclose(file);
    return true;
  }

  // The applet request is the polite way; spsm works where it is refused.
  static std::string power(const char* what, Result result, bool reboot) {
    log_line("[xmb] %s (applet) -> 0x%08x", what, result);
    if (R_SUCCEEDED(result)) return {};
    Result fallback = spsmInitialize();
    if (R_SUCCEEDED(fallback)) {
      fallback = spsmShutdown(reboot);
      spsmExit();
    }
    return report("spsmShutdown", fallback);
  }

  // Closing one of these windows without doing anything is reported as an error.
  template <typename Show>
  static std::string window(const char* what, Show show) {
    const u64 opened = armGetSystemTick();
    const Result result = show();
    const bool shown = armTicksToNs(armGetSystemTick() - opened) > 700'000'000ULL;
    log_line("[xmb] %s -> 0x%08x, window %s", what, result, shown ? "shown" : "not shown");
    return R_SUCCEEDED(result) || shown ? std::string{} : error_code(result);
  }

  // Bits of SetSysTvSettings::flags and SetSysNotificationSettings::flags, see
  // switchbrew.org/wiki/Settings_services.
  static constexpr u32 kTvCec = BIT(2);
  static constexpr u32 kTvBurnIn = BIT(3);
  static constexpr u32 kNoticeDownloads = BIT(1);
  static constexpr u32 kNoticeNews = BIT(8);

  int sound_mode(AudioTarget target) const {
    AudioOutputMode mode{};
    return audctl_ && R_SUCCEEDED(audctlGetOutputModeSetting(&mode, target)) && mode != AudioOutputMode_Invalid
               ? static_cast<int>(mode)
               : -1;
  }
  // `saved`: the same output as the settings of the console count it.
  std::string set_sound_mode(AudioTarget target, int saved, int value) const {
    const auto mode = static_cast<AudioOutputMode>(value);
    const Result result = audctlSetOutputModeSetting(target, mode);
    if (R_SUCCEEDED(result)) {
      (void)report("sound mode now", audctlSetAudioOutputMode(target, mode));
      (void)report("sound mode saved", setsysSetAudioOutputMode(static_cast<SetSysAudioOutputModeTarget>(saved),
                                                                static_cast<SetSysAudioOutputMode>(value)));
    }
    return report("sound mode", result);
  }

  // Changing the clock takes another door of the time service than reading it.
  template <typename Change>
  static std::string with_clock(Change change, const char* what) {
    const TimeServiceType before = __nx_time_service_type;
    timeExit();
    __nx_time_service_type = TimeServiceType_Menu;
    Result result = timeInitialize();
    if (R_SUCCEEDED(result)) {
      result = change();
      timeExit();
    }
    __nx_time_service_type = before;
    if (const Result back = timeInitialize(); R_FAILED(back)) log_line("[xmb] time -> 0x%08x", back);
    return report(what, result);
  }

  // SetStandardUserSystemClockAutomaticCorrectionEnabled, switchbrew.org/wiki/PSC_services
  static Result correct_clock(bool on) {
    const u8 value = on ? 1 : 0;
    return serviceDispatchIn(timeGetServiceSession(), 101, value);
  }

  std::string set_clock(const std::string& text) const {
    int day = 0, month = 0, year = 0, hour = 0, minute = 0;
    if (std::sscanf(text.c_str(), "%d.%d.%d %d:%d", &day, &month, &year, &hour, &minute) != 5 || day < 1 ||
        day > 31 || month < 1 || month > 12 || year < 2017 || year > 2060 || hour < 0 || hour > 23 || minute < 0 ||
        minute > 59) {
      return xmb::tr("нужен вид 18.12.2026 15:25", "it has to look like 18.12.2026 15:25");
    }
    const TimeCalendarTime wanted{static_cast<u16>(year), static_cast<u8>(month), static_cast<u8>(day),
                                  static_cast<u8>(hour), static_cast<u8>(minute), 0, 0};
    u64 moment = 0;
    s32 count = 0;
    const Result result = timeToPosixTimeWithMyRule(&wanted, &moment, 1, &count);
    if (R_FAILED(result)) return report("clock", result);
    if (count < 1) return xmb::tr("такого времени нет", "there is no such time");
    // The clock of the user cannot be set (2116-0990): it shows the local one, or
    // the one of the network while the correction is on.
    const std::string why = with_clock([moment] {
      if (const Result off = correct_clock(false); R_FAILED(off)) log_line("[xmb] clock correction off -> 0x%08x", off);
      return timeSetCurrentTime(TimeType_LocalSystemClock, moment);
    }, "clock");
    // std::time() counts from the moment the program started: without this the
    // menu shows the old time until it is opened again.
    __libnx_init_time();
    if (u64 now = 0; R_SUCCEEDED(timeGetCurrentTime(TimeType_Default, &now))) {
      log_line("[xmb] the clock is %lld s away from what was asked", static_cast<long long>(now) - static_cast<long long>(moment));
    }
    return why;
  }

  // The profile also holds the password: only the name leaves this function.
  std::string network_name() const {
    const auto profile = std::make_unique<NifmNetworkProfileData>();
    if (R_FAILED(nifmGetCurrentNetworkProfile(profile.get()))) return {};
    const std::string name = one_line(fixed_string(profile->network_name));
    std::memset(static_cast<void*>(profile.get()), 0, sizeof(*profile));
    return name;
  }

  std::vector<SystemEntry> networks() const {
    std::vector<SystemEntry> out;
    if (!nifm_) return out;
    // libnx 4.12 has no call for this list yet: EnumerateNetworkProfiles of
    // nifm's IGeneralService, switchbrew.org/wiki/Network_Interface_services.
    struct Profile {
      Uuid uuid;
      char network_name[0x40];
      u8 type;
      u8 connection;
      u8 ssid_len;
      char ssid[0x20];
      u8 authentication;
      u8 encryption;
    };
    static_assert(sizeof(Profile) == 0x75);
    std::vector<Profile> list(32);
    s32 count = 0;
    Service* general = nifmGetServiceSession_GeneralService();
    serviceAssumeDomain(general);
    const u8 saved_by_user = 1;
    const Result result = serviceDispatchInOut(general, 7, saved_by_user, count,
                                               .buffer_attrs = {SfBufferAttr_HipcMapAlias | SfBufferAttr_Out},
                                               .buffers = {{list.data(), list.size() * sizeof(Profile)}});
    log_line("[xmb] saved networks: %d, 0x%08x", count, result);
    if (R_FAILED(result)) return out;
    const std::string now = network_name();
    for (s32 i = 0; i < std::min<s32>(count, static_cast<s32>(list.size())); ++i) {
      const Profile& one = list[static_cast<std::size_t>(i)];
      SystemEntry entry;
      entry.id = std::to_string(i);
      entry.name = one_line(fixed_string(one.network_name));
      if (entry.name.empty()) entry.name = one_line(std::string(one.ssid, std::min<std::size_t>(one.ssid_len, sizeof(one.ssid))));
      entry.active = !now.empty() && entry.name == now;
      if (!entry.name.empty()) out.push_back(std::move(entry));
    }
    return out;
  }

  // One network as nifm lists it. The size is that of AccessPointData in the
  // SwIPC notes, the fields are described in the sources of the Eden emulator,
  // see THIRD_PARTY_NOTICES.md.
  struct WifiRow {
    u8 ssid_len;
    char ssid[0x20];
    u8 unknown[11];
    u8 strength;
    u8 unknown2[3];
    u8 visible;
    u8 security;  // 1 open, 2 password
    u8 unknown3;
    u8 available;
  };
  static_assert(sizeof(WifiRow) == 52);

  // A session of its own for the search. nifm closes the session that sends a
  // request of a shape it does not expect, and the one of libnx also tells the
  // signal, the address and the state of the radio.
  struct NifmSession {
    Service root{}, general{};
    Result result = 0;
    NifmSession() {
      result = smGetService(&root, "nifm:s");
      if (R_SUCCEEDED(result)) result = serviceConvertToDomain(&root);
      if (R_FAILED(result)) return;
      const u64 reserved = 0;
      serviceAssumeDomain(&root);
      result = serviceDispatchIn(&root, 5, reserved, .in_send_pid = true, .out_num_objects = 1, .out_objects = &general);
    }
    ~NifmSession() {
      serviceClose(&general);
      serviceClose(&root);
    }
    NifmSession(const NifmSession&) = delete;
    NifmSession& operator=(const NifmSession&) = delete;
  };

  // CreateScanRequest (2): Submit, IsProcessing, GetResult.
  static Result scan_air(NifmSession& nifm, Result& outcome) {
    if (R_FAILED(nifm.result)) return nifm.result;
    Service scan{};
    serviceAssumeDomain(&nifm.general);
    Result result = serviceDispatch(&nifm.general, 2, .out_num_objects = 1, .out_objects = &scan);
    if (R_FAILED(result)) return result;
    serviceAssumeDomain(&scan);
    result = serviceDispatch(&scan, 0);
    u8 busy = 1;
    for (int wait = 0; R_SUCCEEDED(result) && busy != 0 && wait < 80; ++wait) {
      svcSleepThread(100'000'000);
      result = serviceDispatchOut(&scan, 1, busy);
    }
    if (R_SUCCEEDED(result)) outcome = serviceDispatch(&scan, 2);
    serviceClose(&scan);
    return result;
  }

  // GetScanData. Command 35 (firmware 4) is documented: a mapped buffer, a
  // count back. Of 47 (firmware 19) only the name is known, so it is asked
  // after 35 and in the shapes left once the plain one was refused on 22.5.
  enum class ScanList { documented, with_input, by_pointer };
  static Result read_scan(NifmSession& nifm, ScanList way, std::vector<WifiRow>& rows, s32& count) {
    count = 0;
    if (R_FAILED(nifm.result)) return nifm.result;
    Service* general = &nifm.general;
    serviceAssumeDomain(general);
    if (way == ScanList::documented) {
      return serviceDispatchOut(general, 35, count,
                                .buffer_attrs = {SfBufferAttr_HipcMapAlias | SfBufferAttr_Out},
                                .buffers = {{rows.data(), rows.size() * sizeof(WifiRow)}});
    }
    if (way == ScanList::with_input) {
      const u64 zero = 0;
      return serviceDispatchInOut(general, 47, zero, count,
                                  .buffer_attrs = {SfBufferAttr_HipcMapAlias | SfBufferAttr_Out},
                                  .buffers = {{rows.data(), rows.size() * sizeof(WifiRow)}});
    }
    const std::size_t fit = std::min<std::size_t>(rows.size(), general->pointer_buffer_size / sizeof(WifiRow));
    if (fit == 0) return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    return serviceDispatchOut(general, 47, count,
                              .buffer_attrs = {SfBufferAttr_HipcPointer | SfBufferAttr_Out},
                              .buffers = {{rows.data(), fit * sizeof(WifiRow)}});
  }

  std::vector<SystemEntry> nearby() const {
    std::vector<SystemEntry> out;
    if (hosversionBefore(4, 0, 0)) {
      log_line("[xmb] Wi-Fi scan: not on this firmware");
      return out;
    }
    std::vector<WifiRow> rows(64);
    s32 count = 0;
    Result result = 0;
    {
      NifmSession nifm;
      Result outcome = 0;
      result = scan_air(nifm, outcome);
      log_line("[xmb] Wi-Fi scan: 0x%08x, outcome 0x%08x", result, outcome);
      if (R_FAILED(result)) return out;
      result = read_scan(nifm, ScanList::documented, rows, count);
      log_line("[xmb] Wi-Fi list, command 35: %d networks, 0x%08x", count, result);
    }
    if (hosversionAtLeast(19, 0, 0)) {
      for (const ScanList way : {ScanList::with_input, ScanList::by_pointer}) {
        if (R_SUCCEEDED(result) && count > 0) break;
        std::fill(rows.begin(), rows.end(), WifiRow{});
        NifmSession nifm;
        result = read_scan(nifm, way, rows, count);
        log_line("[xmb] Wi-Fi list, command 47 %s: %d networks, 0x%08x",
                 way == ScanList::with_input ? "with input" : "by pointer", count, result);
      }
    }
    if (R_FAILED(result)) return out;
    for (s32 i = 0; i < std::min<s32>(count, 3); ++i) {  // the layout in numbers, without the names
      const WifiRow& row = rows[static_cast<std::size_t>(i)];
      log_line("[xmb] Wi-Fi row %d: name of %u, signal %u, visible %u, security %u, available %u", i, row.ssid_len,
               row.strength, row.visible, row.security, row.available);
    }
    const std::string now = network_name();
    const std::vector<SystemEntry> saved = networks();
    for (s32 i = 0; i < std::min<s32>(count, static_cast<s32>(rows.size())); ++i) {
      const WifiRow& row = rows[static_cast<std::size_t>(i)];
      const std::string name = one_line(std::string(row.ssid, std::min<std::size_t>(row.ssid_len, sizeof(row.ssid))));
      if (name.empty() || name.find('\0') != std::string::npos) continue;
      const int signal = std::min<int>(row.strength, 3);
      const auto same = std::find_if(out.begin(), out.end(), [&](const SystemEntry& one) { return one.name == name; });
      if (same != out.end()) {  // the 2.4 and 5 GHz halves of one router
        same->value = std::max(same->value, signal);
        continue;
      }
      SystemEntry entry;
      entry.id = std::to_string(out.size());
      entry.name = name;
      entry.value = signal;
      entry.secured = row.security != 1;
      entry.active = name == now;
      entry.known = std::any_of(saved.begin(), saved.end(), [&](const SystemEntry& one) { return one.name == name; });
      out.push_back(std::move(entry));
    }
    std::stable_sort(out.begin(), out.end(), [](const SystemEntry& a, const SystemEntry& b) {
      return std::pair(a.active, a.value) > std::pair(b.active, b.value);
    });
    for (std::size_t i = 0; i < out.size(); ++i) out[i].id = std::to_string(i);
    return out;
  }

  static std::vector<SystemEntry> headphones() {
    std::vector<SystemEntry> out;
    if (R_FAILED(btmsysInitialize())) return out;
    constexpr s32 kMost = 10;
    std::vector<BtmAudioDevice> list(kMost);
    const auto address = [](const BtmAudioDevice& one) {
      char text[16];
      const u8* a = one.addr.address;
      std::snprintf(text, sizeof(text), "%02x%02x%02x%02x%02x%02x", a[0], a[1], a[2], a[3], a[4], a[5]);
      return std::string(text);
    };
    const auto add = [&](const BtmAudioDevice& one, bool known) {
      SystemEntry entry;
      entry.id = address(one);
      entry.name = one_line(fixed_string(one.name));
      if (entry.name.empty()) entry.name = entry.id;
      entry.known = known;
      const bool listed = std::any_of(out.begin(), out.end(), [&](const SystemEntry& other) { return other.id == entry.id; });
      if (!listed) out.push_back(std::move(entry));
    };
    s32 count = 0;
    if (R_SUCCEEDED(btmsysGetPairedAudioDevices(list.data(), kMost, &count))) {
      for (s32 i = 0; i < std::min(count, kMost); ++i) add(list[static_cast<std::size_t>(i)], true);
    }
    count = 0;
    if (R_SUCCEEDED(btmsysGetConnectedAudioDevices(list.data(), kMost, &count))) {
      for (s32 i = 0; i < std::min(count, kMost); ++i) {
        add(list[static_cast<std::size_t>(i)], true);
        for (SystemEntry& entry : out) entry.active = entry.active || entry.id == address(list[static_cast<std::size_t>(i)]);
      }
    }
    count = 0;
    if (R_SUCCEEDED(btmsysGetDiscoveredAudioDevice(list.data(), kMost, &count))) {
      for (s32 i = 0; i < std::min(count, kMost); ++i) add(list[static_cast<std::size_t>(i)], false);
    }
    btmsysExit();
    return out;
  }

  std::vector<SystemEntry> pads() const {
    std::vector<SystemEntry> out;
    const auto add = [&](HidNpadIdType id, std::string name, const HidPowerInfo& power, const char* side, unsigned parts) {
      SystemEntry entry;
      entry.id = std::to_string(static_cast<int>(id)) + side;
      entry.name = std::move(name);
      if (id != HidNpadIdType_Handheld) entry.user = std::to_string(static_cast<int>(id) + 1);
      entry.value = static_cast<int>(std::min<u32>(power.battery_level, 4));
      entry.active = power.is_charging;
      entry.parts = parts;
      out.push_back(std::move(entry));
    };
    constexpr unsigned kLeft = 1U << static_cast<int>(CalibrationPart::left_stick);
    constexpr unsigned kRight = 1U << static_cast<int>(CalibrationPart::right_stick);
    constexpr unsigned kMotion = 1U << static_cast<int>(CalibrationPart::motion);
    const std::string left = xmb::tr("Joy-Con, левый", "Joy-Con, left");
    const std::string right = xmb::tr("Joy-Con, правый", "Joy-Con, right");
    for (const HidNpadIdType id : {HidNpadIdType_Handheld, HidNpadIdType_No1, HidNpadIdType_No2, HidNpadIdType_No3,
                                   HidNpadIdType_No4, HidNpadIdType_No5, HidNpadIdType_No6, HidNpadIdType_No7,
                                   HidNpadIdType_No8}) {
      const u32 style = hidGetNpadStyleSet(id);
      HidPowerInfo one{}, two{};
      if (style & HidNpadStyleTag_NpadFullKey) {
        hidGetNpadPowerInfoSingle(id, &one);
        add(id, "Pro Controller", one, "", kLeft | kRight | kMotion);
      } else if (style & (HidNpadStyleTag_NpadHandheld | HidNpadStyleTag_NpadJoyDual)) {
        hidGetNpadPowerInfoSplit(id, &one, &two);
        const u32 device = hidGetNpadDeviceType(id);
        if (device & (HidDeviceTypeBits_JoyLeft | HidDeviceTypeBits_HandheldLeft)) add(id, left, one, "l", kLeft | kMotion);
        if (device & (HidDeviceTypeBits_JoyRight | HidDeviceTypeBits_HandheldRight)) add(id, right, two, "r", kRight | kMotion);
      } else if (style & (HidNpadStyleTag_NpadJoyLeft | HidNpadStyleTag_NpadJoyRight)) {
        const bool is_left = (style & HidNpadStyleTag_NpadJoyLeft) != 0;
        hidGetNpadPowerInfoSingle(id, &one);
        add(id, is_left ? left : right, one, "", (is_left ? kLeft : kRight) | kMotion);
      }
    }
    return out;
  }

  // ---- calibration: libnx has no calls for it, the numbers are of
  // switchbrew.org/wiki/HID_services (hid:sys).
  struct StickOfPad {
    HidsysUniquePadId pad;
    s64 stick;  // AnalogStickPosition: 0 left, 1 right
  };
  static Result pad_of(const std::string& entry, CalibrationPart part, HidsysUniquePadId& out) {
    char* side = nullptr;
    const auto id = static_cast<HidNpadIdType>(std::strtoul(entry.c_str(), &side, 10));
    std::array<HidsysUniquePadId, 8> pads{};
    s32 count = 0;
    Result result = hidsysGetUniquePadsFromNpad(id, pads.data(), static_cast<s32>(pads.size()), &count);
    log_line("[xmb] controller %s: %d parts, 0x%08x", entry.c_str(), static_cast<int>(count), result);
    if (R_FAILED(result)) return result;
    for (s32 i = 0; i < count && i < static_cast<s32>(pads.size()); ++i) {
      HidsysUniquePadType type{};
      result = hidsysGetUniquePadType(pads[static_cast<std::size_t>(i)], &type);
      log_line("[xmb] part %d is of type %d, 0x%08x", static_cast<int>(i), static_cast<int>(type), result);
      if (R_FAILED(result)) return result;
      const bool left_only = type == HidsysUniquePadType_LeftController, right_only = type == HidsysUniquePadType_RightController;
      if ((*side == 'l' || part == CalibrationPart::left_stick) && right_only) continue;
      if ((*side == 'r' || part == CalibrationPart::right_stick) && left_only) continue;
      out = pads[static_cast<std::size_t>(i)];
      return 0;
    }
    return kNoPad;
  }
  static constexpr Result kNoPad = MAKERESULT(Module_Libnx, LibnxError_NotFound);

  static Result sensor_of(HidsysUniquePadId pad, u32& handle) {
    std::array<u32, 8> handles{};
    s64 count = 0;
    const Result result = serviceDispatchInOut(hidsysGetServiceSession(), 800, pad, count,
      .buffer_attrs = { SfBufferAttr_HipcPointer | SfBufferAttr_Out },
      .buffers = { { handles.data(), sizeof(handles) } });
    if (R_FAILED(result)) {
      log_line("[xmb] motion sensors of the controller -> 0x%08x", result);
      return result;
    }
    log_line("[xmb] the controller has %lld motion sensors", static_cast<long long>(count));
    if (count < 1) return kNoPad;
    handle = handles[0];
    u8 able = 0;
    const Result asked = serviceDispatchInOut(hidsysGetServiceSession(), 801, handle, able);
    if (R_FAILED(asked)) return asked;
    return (able & 1) != 0 ? 0 : MAKERESULT(Module_Libnx, LibnxError_IncompatSysVer);
  }

  static std::string calibration_error(const char* what, Result result) {
    const std::string code = report(what, result);
    if (result == kNoPad) return xmb::tr("контроллер не найден", "the controller was not found");
    if (result == MAKERESULT(Module_Libnx, LibnxError_IncompatSysVer)) {
      return xmb::tr("этот контроллер так не умеет", "this controller cannot do it");
    }
    return code;
  }

  // 2202-0161 is described nowhere: what the console says about the stick meanwhile.
  static void describe_stick(const StickOfPad& stick) {
    HidAnalogStickState at{};
    u64 stage = 0;
    u64 bus = 0;
    u8 released = 0;
    u8 edge = 0;
    Service* hid = hidsysGetServiceSession();
    const Result where = serviceDispatchInOut(hid, 825, stick, at), staged = serviceDispatchInOut(hid, 826, stick, stage);
    const Result still = serviceDispatchInOut(hid, 828, stick, released), round = serviceDispatchInOut(hid, 829, stick, edge);
    const Result by = serviceDispatchInOut(hid, 808, stick.pad, bus);
    log_line("[xmb] stick %d: at %d %d (0x%x), stage %llu (0x%x), released %d (0x%x), edge %d (0x%x), connection %llu (0x%x)",
             static_cast<int>(stick.stick), at.x, at.y, where, static_cast<unsigned long long>(stage), staged, released & 1, still,
             edge & 1, round, static_cast<unsigned long long>(bus), by);
  }

  // Finds what is meant and sends it `sensor` or `stick`, a command without an answer.
  Result calibration_send(const std::string& entry, CalibrationPart part, u32 sensor, u32 stick) {
    Result result = pad_of(entry, part, calibrated_.pad);
    if (R_FAILED(result)) return result;
    // ActivateUniquePad. Without it the sticks answered 2202-0161 (log of 1.16.0).
    const struct {
      u64 owner;
      HidsysUniquePadId pad;
    } wake{appletGetAppletResourceUserId(), calibrated_.pad};
    log_line("[xmb] controller made ready -> 0x%08x",
             serviceDispatchIn(hidsysGetServiceSession(), 700, wake, .in_send_pid = true));
    if (part == CalibrationPart::motion) {
      result = sensor_of(calibrated_.pad, sensor_);
      return R_FAILED(result) ? result : serviceDispatchIn(hidsysGetServiceSession(), sensor, sensor_);
    }
    calibrated_.stick = part == CalibrationPart::right_stick ? 1 : 0;
    for (int attempt = 0;; ++attempt) {  // it may take the console a moment
      result = serviceDispatchIn(hidsysGetServiceSession(), stick, calibrated_);
      if (result != kSticksNotReady) return result;
      if (attempt == 5) break;
      svcSleepThread(30'000'000);
    }
    describe_stick(calibrated_);
    // Every stick says "stage 6", finished: perhaps the last calibration was never
    // closed. The log tells whether ending it helps.
    Service* hid = hidsysGetServiceSession();
    const Result closed = serviceDispatchIn(hid, 823, calibrated_);
    svcSleepThread(100'000'000);
    result = serviceDispatchIn(hid, stick, calibrated_);
    log_line("[xmb] stick: closed 0x%x, again 0x%x", closed, result);
    return result;
  }
  static constexpr Result kSticksNotReady = MAKERESULT(202, 161);

  std::string calibration_start(const std::string& pad, CalibrationPart part) override {
    calibration_stop();
    Result result = hidsysInitialize();
    if (R_FAILED(result)) return report("calibration", result);
    result = calibration_send(pad, part, 803, 821);
    if (R_FAILED(result)) {
      hidsysExit();
      return calibration_error("calibration", result);
    }
    log_line("[xmb] calibration %d of controller %s", static_cast<int>(part), pad.c_str());
    calibrating_ = true;
    calibrated_part_ = part;
    calibration_seen_ = false;
    calibration_stage_ = -1;
    calibration_since_ = armGetSystemTick();
    return {};
  }

  Calibration calibration() override {
    Calibration out;
    if (!calibrating_) {
      out.state = Calibration::State::failed;
      return out;
    }
    const bool motion = calibrated_part_ == CalibrationPart::motion;
    s64 raw = 0;
    const Result result = motion ? serviceDispatchInOut(hidsysGetServiceSession(), 811, sensor_, raw)
                                 : serviceDispatchInOut(hidsysGetServiceSession(), 826, calibrated_, raw);
    if (R_FAILED(result)) {
      out.state = Calibration::State::failed;
      out.error = calibration_error("calibration stage", result);
      return out;
    }
    const int stage = static_cast<int>(static_cast<s32>(raw));
    if (stage != std::exchange(calibration_stage_, stage)) log_line("[xmb] calibration stage %d", stage);
    // Right after the start the answer may still be that of the time before.
    const int saving = motion ? 1 : 5;
    if (stage < saving) calibration_seen_ = true;
    const bool stale = !calibration_seen_ && armTicksToNs(armGetSystemTick() - calibration_since_) < 1'000'000'000ULL;
    if (stage < saving || stale) {
      out.step = stale ? 0 : stage;
    } else {
      out.state = stage == saving ? Calibration::State::saving : Calibration::State::done;
    }
    if (!motion) {
      HidAnalogStickState at{};
      if (R_SUCCEEDED(serviceDispatchInOut(hidsysGetServiceSession(), 825, calibrated_, at))) {
        out.located = true;
        out.x = std::clamp(static_cast<float>(at.x) / static_cast<float>(JOYSTICK_MAX), -1.0f, 1.0f);
        out.y = std::clamp(static_cast<float>(at.y) / static_cast<float>(JOYSTICK_MAX), -1.0f, 1.0f);
      }
    }
    return out;
  }

  void calibration_stop() override {
    if (!std::exchange(calibrating_, false)) return;
    const bool motion = calibrated_part_ == CalibrationPart::motion;
    if (calibration_stage_ < (motion ? 2 : 6)) {
      (void)report("calibration cancelled", motion ? serviceDispatchIn(hidsysGetServiceSession(), 804, sensor_)
                                                   : serviceDispatchIn(hidsysGetServiceSession(), 823, calibrated_));
    }
    hidsysExit();
  }

  std::string calibration_reset(const std::string& pad, CalibrationPart part) override {
    calibration_stop();
    Result result = hidsysInitialize();
    if (R_FAILED(result)) return report("calibration reset", result);
    result = calibration_send(pad, part, 802, 824);
    hidsysExit();
    return calibration_error("calibration reset", result);
  }

  StickOfPad calibrated_{};
  u32 sensor_ = 0;
  CalibrationPart calibrated_part_ = CalibrationPart::left_stick;
  bool calibrating_ = false;
  bool calibration_seen_ = false;  // a stage before the last ones
  int calibration_stage_ = -1;
  u64 calibration_since_ = 0;

  std::vector<SystemEntry> software() {
    std::vector<SystemEntry> out;
    if (!ns_) return out;
    std::vector<NsApplicationRecord> records(64);
    for (s32 offset = 0;;) {
      s32 count = 0;
      if (R_FAILED(nsListApplicationRecord(records.data(), static_cast<s32>(records.size()), offset, &count)) || count <= 0) break;
      for (s32 i = 0; i < count; ++i) {
        SystemEntry entry;
        entry.title = records[static_cast<std::size_t>(i)].application_id;
        if (entry.title == 0) continue;
        entry.id = hex16(entry.title);
        entry.size = title_size(entry.title);
        out.push_back(std::move(entry));
      }
      offset += count;
    }
    std::stable_sort(out.begin(), out.end(), [](const SystemEntry& a, const SystemEntry& b) { return a.size > b.size; });
    return out;
  }

  static std::vector<SystemEntry> saves() {
    std::vector<SystemEntry> out;
    FsSaveDataInfoReader reader{};
    Result result = fsOpenSaveDataInfoReader(&reader, FsSaveDataSpaceId_User);
    if (R_SUCCEEDED(result)) {
      std::vector<FsSaveDataInfo> part(32);
      s64 count = 0;
      while (R_SUCCEEDED(result = fsSaveDataInfoReaderRead(&reader, part.data(), part.size(), &count)) && count > 0) {
        for (s64 i = 0; i < count; ++i) {
          const FsSaveDataInfo& one = part[static_cast<std::size_t>(i)];
          const bool own = one.save_data_type == FsSaveDataType_Account;
          if ((!own && one.save_data_type != FsSaveDataType_Device) || one.application_id == 0) continue;
          SystemEntry entry;
          entry.id = hex16(one.save_data_id);
          entry.title = one.application_id;
          entry.size = one.size;
          if (own) entry.user = uid_text(one.uid);
          out.push_back(std::move(entry));
        }
      }
      fsSaveDataInfoReaderClose(&reader);
    }
    log_line("[xmb] saves: %zu, 0x%08x", out.size(), result);
    std::stable_sort(out.begin(), out.end(), [](const SystemEntry& a, const SystemEntry& b) { return a.size > b.size; });
    return out;
  }

  static std::vector<SystemEntry> time_zones() {
    std::vector<SystemEntry> out;
    TimeLocationName now{};
    (void)timeGetDeviceLocationName(&now);
    const std::string current = fixed_string(now.name);
    std::vector<TimeLocationName> part(64);
    Result result = 0;
    for (s32 at = 0;;) {
      s32 count = 0;
      result = timeLoadLocationNameList(at, part.data(), static_cast<s32>(part.size()), &count);
      if (R_FAILED(result) || count <= 0) break;
      for (s32 i = 0; i < count; ++i) {
        SystemEntry entry;
        entry.id = entry.name = fixed_string(part[static_cast<std::size_t>(i)].name);
        entry.active = entry.name == current;
        if (!entry.name.empty()) out.push_back(std::move(entry));
      }
      at += count;
    }
    log_line("[xmb] time zones: %zu, 0x%08x, now %s", out.size(), result, current.c_str());
    std::sort(out.begin(), out.end(), [](const SystemEntry& a, const SystemEntry& b) { return a.name < b.name; });
    return out;
  }

  std::string ask(home::Command command, const std::string& text = {}) {
    home::Request request;
    request.command = command;
    text.copy(request.text, sizeof(request.text) - 1);
    return send(request);
  }

  std::string send(const home::Request& request) {
    AppletStorage storage;
    Result result = libappletCreateWriteStorage(&storage, &request, sizeof(request));
    if (R_SUCCEEDED(result)) result = appletPushOutData(&storage);  // closes it
    log_line("[xmb] request %u -> 0x%08x", static_cast<unsigned>(request.command), result);
    if (R_FAILED(result)) return error_code(result);
    using home::Command;
    const Command command = request.command;
    if (command != Command::ready && command != Command::sleep && command != Command::close_title &&
        command != Command::music_back) {
      leaving_ = true;  // carried out when this window has closed
    }
    return {};
  }

  // Games that choose their players themselves must not be given one.
  static bool wants_user(std::uint64_t id) {
    const auto control = std::make_unique<NsApplicationControlData>();
    u64 size = 0;
    const Result result = nsGetApplicationControlData(NsApplicationControlSource_Storage, id,
                                                      control.get(), sizeof(*control), &size);
    return R_FAILED(result) || control->nacp.startup_user_account != 0;
  }

  // Keeps a user that exists, takes the only one, asks when there are several.
  static bool choose_user(AccountUid& user) {
    std::array<AccountUid, ACC_USER_LIST_SIZE> list{};
    s32 count = 0;
    if (R_FAILED(accountListAllUsers(list.data(), ACC_USER_LIST_SIZE, &count)) || count <= 0) return true;
    for (s32 i = 0; i < count; ++i) {
      const AccountUid& one = list[static_cast<std::size_t>(i)];
      if (one.uid[0] == user.uid[0] && one.uid[1] == user.uid[1]) return true;
    }
    user = list[0];
    if (count == 1) return true;
    PselUserSelectionSettings options{};
    menu_behind_window();
    const Result result = pselShowUserSelector(&user, &options);
    log_line("[xmb] user selector -> 0x%08x", result);
    return R_SUCCEEDED(result) && accountUidIsValid(&user);
  }

  static std::string browse(const std::string& url) {
    auto config = std::make_unique<WebCommonConfig>();
    Result result = webPageCreate(config.get(), url.c_str());
    if (R_SUCCEEDED(result)) result = webConfigSetWhitelist(config.get(), "^http*");
    if (R_SUCCEEDED(result)) result = webConfigShow(config.get(), nullptr);
    return report("browser", result);
  }

  void open_audio() {
    Mix_Init(MIX_INIT_OGG | MIX_INIT_MP3 | MIX_INIT_FLAC);
    // 1024 frames keep the delay between a button and its click near 20 ms.
    if (Mix_OpenAudio(48000, MIX_DEFAULT_FORMAT, 2, 1024) != 0) {
      log_line("[xmb] audio unavailable: %s", Mix_GetError());
      return;
    }
    audio_ = true;
    load_sounds({});
  }

  HomeMenu home_;
  bool linked_ = false;
  bool leaving_ = false;
  bool handing_over_ = false;
  bool shown_ = false;
  HomeOptions options_;
  bool lit_ = true;
  u64 sleeping_since_ = 0;
  std::string self_;
  const u32 main_core_;  // where the frame loop runs
  bool ns_ = false, account_ = false, pdm_ = false, psm_ = false, nifm_ = false;
  bool setsys_ = false, lbl_ = false, audctl_ = false, socket_ = false, ssl_ = false;
  bool application_ = false;
  SetLanguage language_ = SetLanguage_ENUS;
  bool audio_ = false;
  std::mutex sound_mutex_;  // for all of these
  std::thread sound_thread_;
  bool sounds_busy_ = false;
  bool arrives_ = false;  // Sound::arrive was asked for too early
  std::optional<std::string> want_way_ = std::string{}, way_ = std::string{};
  std::optional<std::string> want_folder_, sound_folder_;  // nothing = never read
  std::array<Mix_Chunk*, 8> chunks_{};  // same order as enum Sound
  Mix_Music* music_ = nullptr;
  std::function<void(std::int16_t*, std::size_t)> mixer_;
  std::string music_path_;
  int ui_volume_ = 74;
  int music_volume_ = 74;
  bool album_ = false;
  bool album_card_ = false;
  ArtService art_;
  Updater updater_;
  bool curl_ = false;
};

}  // namespace

std::unique_ptr<Platform> make_switch_platform(const char* self, bool home, unsigned main_core) {
  return std::make_unique<SwitchPlatform>(self, home, main_core);
}

void finish_update() {
  if (g_update_from.empty()) return;
  const std::string why = home::replace_program(home::Places{}, g_update_from, g_update_to);
  log_line("[xmb] update from %s: %s", g_update_from.c_str(), why.empty() ? "done" : why.c_str());
}

bool small_memory() {
  const AppletType type = appletGetAppletType();
  return type != AppletType_Application && type != AppletType_SystemApplication;
}

HomeShell& home_shell(Platform& platform) { return static_cast<SwitchPlatform&>(platform); }

}  // namespace xmb
