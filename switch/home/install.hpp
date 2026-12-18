#pragma once

#include <string>

// Puts the service and its loader where Atmosphère looks for replacements of
// system programs, and takes them away again. Plain files only, so the tests
// run it on a folder. Used by the launcher and by the service itself.
namespace xmb::home {

enum class InstallState {
  unsupported,  // no Atmosphère on this card
  absent,
  foreign,      // another HOME menu replacement is there
  outdated,     // ours, from another version
  installed,
};

struct Places {
  std::string card = "sdmc:";
  std::string package = "romfs:/system";                 // home.nsp, loader.nsp
  std::string data = "sdmc:/switch/SwitchXMB/system";
};

InstallState install_state(const Places& places);
// Both return "" or what went wrong ("file: reason"). `menu` is the .nro that
// becomes the menu. A failed installation leaves the card as it was.
std::string install(const Places& places, const std::string& menu);
std::string uninstall(const Places& places);

}  // namespace xmb::home
