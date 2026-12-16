#pragma once

#include <cstddef>

namespace openxmb::switch_port {

// Stage V6: SD-card music rail.
//
// The Music category lists every audio file dropped into
//
//   sdmc:/switch/OpenXMB/music/
//
// with the extensions OGG/MP3/WAV/FLAC. Files are sorted by display name at
// startup and the full path is copied into the scene's static arena; the
// render loop only reads string_views. The launcher ships no music.
//
// Returns the number of tracks that reached the catalogue; 0 is valid and the
// category then shows an empty rail.
std::size_t load_music_tracks();

}  // namespace openxmb::switch_port
