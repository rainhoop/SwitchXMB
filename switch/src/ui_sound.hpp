#pragma once

namespace openxmb::switch_port {

// Short XMB UI sounds loaded once from romfs:/sounds. They share the SDL2_mixer
// device opened by music_initialize(); init after that call and shut down
// before music_shutdown(). Playback is triggered only from input handlers.
enum class ui_sound {
  up,
  down,
  ok,
  cancel,
  notice,
  notice_back,
  launch,
};

void ui_sounds_initialize();
void ui_sounds_shutdown();
void ui_sounds_play(ui_sound sound);

}  // namespace openxmb::switch_port
