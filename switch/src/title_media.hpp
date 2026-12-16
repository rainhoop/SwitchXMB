#pragma once

#include <cstddef>
#include <cstdint>

namespace openxmb::switch_port {

// Stage V5: user-supplied per-game background and music.
//
// The launcher never ships or rips proprietary assets. The user drops files on
// the SD card and the Game rail picks them up when a title is highlighted:
//
//   sdmc:/switch/OpenXMB/titles/<16 lowercase hex app id>/background.png|jpg|jpeg
//   sdmc:/switch/OpenXMB/titles/<16 lowercase hex app id>/music.ogg|mp3|wav|flac
//
// If the per-title file is missing, one shared fallback is used:
//
//   sdmc:/switch/OpenXMB/background.png|jpg|jpeg
//   sdmc:/switch/OpenXMB/music.ogg|mp3|wav|flac
//
// Both functions write the first existing path into `out` and return true.
// `out` is left empty and the function returns false when nothing exists.
bool resolve_title_background(std::uint64_t application_id, char* out,
                              std::size_t size);
bool resolve_title_music(std::uint64_t application_id, char* out,
                         std::size_t size);

// Stage V7: cached SteamGridDB hero artwork. The network worker (Switch only)
// writes sdmc:/switch/OpenXMB/cache/steamgriddb/<id>.png|jpg|jpeg; the renderer
// reads it before falling back to the title's NACP icon. `<id>.none` marks a
// definitive "no artwork found" result so the worker does not search again.
bool resolve_steamgriddb_art(std::uint64_t application_id, char* out,
                             std::size_t size);
bool steamgriddb_cache_miss(std::uint64_t application_id);
// Builds the cache path for a worker write. `extension` includes the dot
// (".png", ".jpg", ".tmp", ".none").
void make_steamgriddb_cache_path(std::uint64_t application_id,
                                 const char* extension, char* out,
                                 std::size_t size);

}  // namespace openxmb::switch_port
