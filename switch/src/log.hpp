#pragma once

// Shared logging for the Switch port: nxlink stdout plus
// sdmc:/switch/SwitchXMB/logs/menu_<date>_<time>.txt, a file for each start. The
// last twenty are kept, and ten reports of crashes. The setting "logs" turns all
// of it off.
//
// Every log_line() flushes the file, so a crash cannot lose the lines that were
// already written. open_log() also registers close_log() with atexit, so the
// file is closed on a normal return from main even when the caller forgets.
void open_log();
void close_log();
bool log_file_open();
// The setting has changed: ends the file, or goes on with it.
void log_to_file(bool on);
// "2026-12-24_15-03-22", when this start began: the report of a crash and the log
// of the same start share it.
const char* log_stamp();
// The last lines, for the report of a crash. Takes no lock.
const char* log_tail();

void log_line(const char* format, ...);

// Flushes the log file without closing it.
void log_flush();
