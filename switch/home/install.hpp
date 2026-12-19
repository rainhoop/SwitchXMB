#pragma once

#include <cstdint>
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
  std::string package = "romfs:/system";                 // home.nsp, loader.nsp, homebrew.nsp
  std::string data = "sdmc:/switch/SwitchXMB/system";
};

InstallState install_state(const Places& places);
// Both return "" or what went wrong ("file: reason"). `menu` is the .nro that
// becomes the menu. A failed installation leaves the card as it was.
std::string install(const Places& places, const std::string& menu);
std::string uninstall(const Places& places);

// "1.10.0" is newer than "1.9.2".
bool newer_version(const std::string& a, const std::string& b);
// A copy of SwitchXMB found on the card takes the place of the one in use. The
// old one waits in the data folder until update_finished() is asked at the next
// start. On failure everything stays where it was. Returns "" or what went wrong.
std::string replace_program(const Places& places, const std::string& fresh, const std::string& target);
bool update_finished(const Places& places);

// Are both programs on the card, whoever wrote them?
bool present(const Places& places);

// Homebrew with the memory of a game: for the moment of its start the loader
// lies where Atmosphère looks for a replacement of `title`, an installed game.
// Returns "" or what went wrong. A game that already has a replacement of its
// own is left alone.
std::string borrow_title(const Places& places, std::uint64_t title, const std::string& nro);
// Gives the game back. Harmless when nothing is borrowed.
void return_title(const Places& places);

// Since firmware 18 a sleeping console with Wi-Fi on keeps waking up for
// background tasks and may lose its whole charge in a night (Atmosphère issue
// 2528, where the settings used here come from). They go as a marked block to
// the end of atmosphere/config/system_settings.ini; lines of the same names
// are put aside and come back with the block's removal.
int sleep_saver(const Places& places);  // 0 / 1, -1 without Atmosphère
std::string set_sleep_saver(const Places& places, bool on);

}  // namespace xmb::home
