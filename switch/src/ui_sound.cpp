// PSP/PS3 style XMB interface sounds from the bundled icon+sound pack.
//
// The chunks are decoded once at startup and live for the whole session. Step 6
// retired the music rail from the app shell, so this module now owns the
// SDL_mixer device for the interface sounds (Mix_Init/Mix_OpenAudio here,
// Mix_CloseAudio/Mix_Quit in ui_sounds_shutdown).

#include "ui_sound.hpp"

#include "log.hpp"

#include <SDL2/SDL_mixer.h>

#include <array>
#include <cstddef>

namespace openxmb::switch_port {
namespace {

constexpr std::size_t kSoundCount = 7;

constexpr std::array<const char*, kSoundCount> kSoundPaths{{
    "romfs:/sounds/up.ogg",
    "romfs:/sounds/down.ogg",
    "romfs:/sounds/ok.ogg",
    "romfs:/sounds/cancel.ogg",
    "romfs:/sounds/notice.ogg",
    "romfs:/sounds/notice_back.ogg",
    "romfs:/sounds/launch.ogg",
}};

std::array<Mix_Chunk*, kSoundCount> g_chunks{};
bool g_ready = false;
bool g_audio_open = false;

std::size_t index_of(ui_sound sound) {
  return static_cast<std::size_t>(sound);
}

}  // namespace

void ui_sounds_initialize() {
  if (g_ready) {
    return;
  }
  // OGG is the interface-sound format; Mix_Init loads the decoder, and
  // Mix_LoadWAV needs an open device before it can decode chunks.
  (void)Mix_Init(MIX_INIT_OGG);
  if (Mix_OpenAudio(44100, MIX_DEFAULT_FORMAT, 2, 4096) != 0) {
    log_line("[OpenXMB] ui sound: Mix_OpenAudio failed: %s", Mix_GetError());
  } else {
    g_audio_open = true;
  }
  int loaded = 0;
  for (std::size_t index = 0; index < kSoundCount; ++index) {
    g_chunks[index] = Mix_LoadWAV(kSoundPaths[index]);
    if (g_chunks[index] == nullptr) {
      log_line("[OpenXMB] ui sound: Mix_LoadWAV(%s) failed: %s",
               kSoundPaths[index], Mix_GetError());
      continue;
    }
    Mix_VolumeChunk(g_chunks[index], MIX_MAX_VOLUME * 2 / 3);
    ++loaded;
  }
  g_ready = loaded > 0;
  log_line("[OpenXMB] ui sounds: %d/%zu chunks loaded", loaded, kSoundCount);
}

void ui_sounds_play(ui_sound sound) {
  if (!g_ready) {
    return;
  }
  const std::size_t index = index_of(sound);
  if (index >= g_chunks.size() || g_chunks[index] == nullptr) {
    return;
  }
  if (Mix_PlayChannel(-1, g_chunks[index], 0) < 0) {
    log_line("[OpenXMB] ui sound: Mix_PlayChannel failed: %s",
             Mix_GetError());
  }
}

void ui_sounds_shutdown() {
  for (Mix_Chunk*& chunk : g_chunks) {
    if (chunk != nullptr) {
      Mix_FreeChunk(chunk);
      chunk = nullptr;
    }
  }
  if (g_audio_open) {
    Mix_CloseAudio();
    Mix_Quit();
    g_audio_open = false;
  }
  g_ready = false;
}

}  // namespace openxmb::switch_port
