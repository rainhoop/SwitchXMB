#pragma once
// When the program fails: writes /switch/SwitchXMB/logs/crash_<date>.txt and ends the
// process quietly. The usual way ends in an error screen of the whole console;
// this way the service of the HOME menu opens the menu again.

#include <atomic>
#include <cstddef>

// Free heap in bytes as of the last second, for the report.
extern std::atomic<std::size_t> g_free_heap;

void install_crash_handler();
// Before another .nro takes the place of this one in the same process.
void remove_crash_handler();
