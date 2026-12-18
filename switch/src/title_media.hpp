#pragma once

#include <cstddef>
#include <cstdint>

namespace openxmb::switch_port {

// Cached SteamGridDB hero artwork. The network worker (Switch only)
// writes sdmc:/switch/SwitchXMB/cache/steamgriddb/<id>.png|jpg|jpeg; the renderer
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
