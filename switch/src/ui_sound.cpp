// PSP/PS3 style XMB interface sounds from the bundled icon+sound pack.
//
// The chunks are decoded once at startup and live for the whole session. The
// music player owns Mix_OpenAudio()/Mix_Quit(), so this module never touches
// the device state or calls Mix_Init() itself.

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

std::size_t index_of(ui_sound sound) {
  return static_cast<std::size_t>(sound);
}

}  // namespace

void ui_sounds_initialize() {
  if (g_ready) {
    return;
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
  g_ready = false;
}

}  // namespace openxmb::switch_port
