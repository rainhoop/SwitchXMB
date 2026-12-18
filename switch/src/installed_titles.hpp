#pragma once

#include "maxmb/xmb_model.hpp"

#include <cstdint>
#include <vector>

// Installed-title provider for the Switch HOME-menu port.
//
// Reads installed applications through libnx `ns` (NsApplicationRecord +
// NACP control data) and turns them into Game-column rows for
// maxmb::build_base_columns(). Control-data icons (JPEG) are cached under
// sdmc:/switch/OpenXMB/cache/icons/<16 lowercase hex id>.jpg. Only the
// MaXMBSwitch NRO links this unit (libnx); the host harness never sees it.
namespace openxmb::switch_port {

// Enumerates installed titles (storage records), reads each NACP name/author
// and caches its icon. Returns an empty list when ns fails or no title is
// installed; logs counts and failures. Called once at startup.
[[nodiscard]] std::vector<maxmb::installed_title> load_installed_titles();

// Launches the installed application through appletRequestLaunchApplication
// (A on a Game row). Returns true when the call succeeded and logs the Result.
[[nodiscard]] bool launch_installed_title(std::uint64_t application_id);

}  // namespace openxmb::switch_port
