#pragma once

#include "launcher/platform.hpp"

#include <memory>

namespace xmb {

// The real console behind the launcher (libnx, SDL2_mixer, SteamGridDB).
// `self` is the path of the running .nro, so it is not listed among the apps.
std::unique_ptr<Platform> make_switch_platform(const char* self);

}  // namespace xmb
