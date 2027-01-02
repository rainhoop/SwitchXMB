#pragma once

// Shared logging for the Switch port: nxlink stdout plus
// sdmc:/switch/SwitchXMB/logs/menu.txt, which loses its older half when it gets long.
// Crashes go to crash.txt beside it. The setting "logs" turns all of it off. A line
// that comes several times in a row is written once, with their number.
//
// Every log_line() flushes the file, so a crash cannot lose the lines that were
// already written. open_log() also registers close_log() with atexit, so the
// file is closed on a normal return from main even when the caller forgets.
void open_log();
void close_log();
bool log_file_open();
// The setting has changed: ends the file, or goes on with it.
void log_to_file(bool on);
// "2026-12-24_15-03-22", when this start began: the report of a crash has it
// in its name, the log before the lines of this start.
const char* log_stamp();
// The last lines, for the report of a crash. Takes no lock.
const char* log_tail();

void log_line(const char* format, ...);

// Flushes the log file without closing it.
void log_flush();
// The same, and the file is closed and opened again: the lines stay there even when the
// console freezes and is switched off by force. Slow, for a few steps of the start.
void log_keep();
