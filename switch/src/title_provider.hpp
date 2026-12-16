#pragma once

#include <cstddef>

namespace openxmb::switch_port {

// Stage V4: enumerates the installed applications through libnx `ns`, reads
// each NACP (name, author, icon) and fills the scene title catalogue that the
// Game rail draws. Icons are cached as JPEG under
// sdmc:/switch/OpenXMB/cache/icons/<application id>.jpg.
//
// Returns the number of titles that reached the catalogue; 0 means the service
// failed or nothing is installed. The caller decides how to present an empty
// Game rail.
std::size_t load_installed_titles();

}  // namespace openxmb::switch_port
