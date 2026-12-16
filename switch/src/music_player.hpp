#pragma once

namespace openxmb::switch_port {

// Stage V5/V6: per-game and SD-card background music. The implementation is
// Switch-only (SDL2_mixer) and never touches it from the render loop; main.cpp
// calls music_play() only when the highlighted Game/Music row changes.
void music_initialize();
void music_shutdown();
void music_play(const char* path);
void music_stop();

}  // namespace openxmb::switch_port
