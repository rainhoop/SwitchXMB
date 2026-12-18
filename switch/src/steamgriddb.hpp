#pragma once

#include <cstddef>
#include <cstdint>

namespace openxmb::switch_port {

// Stage V7: optional SteamGridDB hero artwork provider.
//
// The user supplies their own API key in sdmc:/switch/SwitchXMB/config.txt:
//
//   steamgriddb_key=<key>
//
// A background worker searches by the installed title's name, downloads the
// first PNG/JPEG hero and caches it under
// sdmc:/switch/SwitchXMB/cache/steamgriddb/<application id>.<ext>. The render
// loop never performs network I/O: it calls steamgriddb_request() when the
// highlighted Game row changes and polls steamgriddb_take_ready() once per
// frame. User background files stay authoritative.
void steamgriddb_initialize(const char* api_key);
void steamgriddb_shutdown();

// Queues a search/download for `title_name`. Safe to call every time the
// selection changes; cached and already-attempted titles return immediately.
void steamgriddb_request(std::uint64_t application_id, const char* title_name);

// Non-blocking poll for a completed download. Writes the cached path into
// `out` and returns true once; subsequent calls return false until another
// download finishes.
bool steamgriddb_take_ready(std::uint64_t& application_id, char* out,
                            std::size_t size);

}  // namespace openxmb::switch_port
