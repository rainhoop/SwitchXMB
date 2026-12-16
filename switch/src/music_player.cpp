// Stage V5/V6: per-game and SD-card music through SDL2_mixer.
//
// The files are user-supplied; the launcher ships no music. Playback starts
// when a Game or Music row becomes the selection and loops until another row is
// highlighted or the rail is left. No work happens per frame.

#include "music_player.hpp"

#include "log.hpp"

#include <SDL2/SDL_mixer.h>

#include <cstdio>
#include <cstring>

namespace openxmb::switch_port {
namespace {

Mix_Music* g_music = nullptr;
bool g_ready = false;
char g_path[512] = {};

}  // namespace

void music_initialize() {
  if (g_ready) {
    return;
  }
  const int requested = MIX_INIT_OGG | MIX_INIT_MP3 | MIX_INIT_FLAC;
  const int decoded = Mix_Init(requested);
  log_line("[OpenXMB] music: Mix_Init flags=0x%x (ogg=%s mp3=%s flac=%s)",
           decoded, (decoded & MIX_INIT_OGG) ? "yes" : "no",
           (decoded & MIX_INIT_MP3) ? "yes" : "no",
           (decoded & MIX_INIT_FLAC) ? "yes" : "no");

  if (Mix_OpenAudio(44100, MIX_DEFAULT_FORMAT, 2, 4096) != 0) {
    log_line("[OpenXMB] music: Mix_OpenAudio failed: %s", Mix_GetError());
    return;
  }
  Mix_VolumeMusic(MIX_MAX_VOLUME * 3 / 4);
  g_ready = true;
  log_line("[OpenXMB] music: ready (44.1 kHz, stereo)");
}

void music_stop() {
  if (g_music != nullptr) {
    Mix_HaltMusic();
    Mix_FreeMusic(g_music);
    g_music = nullptr;
  }
  g_path[0] = '\0';
}

void music_play(const char* path) {
  if (!g_ready || path == nullptr || path[0] == '\0') {
    music_stop();
    return;
  }
  if (g_music != nullptr && std::strcmp(path, g_path) == 0 &&
      Mix_PlayingMusic() != 0) {
    return;
  }

  music_stop();
  Mix_Music* loaded = Mix_LoadMUS(path);
  if (loaded == nullptr) {
    log_line("[OpenXMB] music: Mix_LoadMUS(%s) failed: %s", path,
             Mix_GetError());
    return;
  }
  if (Mix_PlayMusic(loaded, -1) != 0) {
    log_line("[OpenXMB] music: Mix_PlayMusic failed: %s", Mix_GetError());
    Mix_FreeMusic(loaded);
    return;
  }
  g_music = loaded;
  std::snprintf(g_path, sizeof(g_path), "%s", path);
  log_line("[OpenXMB] music: playing %s (loop)", path);
}

void music_shutdown() {
  music_stop();
  if (g_ready) {
    Mix_CloseAudio();
    g_ready = false;
  }
  Mix_Quit();
}

}  // namespace openxmb::switch_port
