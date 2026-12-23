#pragma once

// Shared logging for the Switch port: nxlink stdout plus
// sdmc:/switch/SwitchXMB/log.txt.
//
// Every log_line() flushes the file, so a crash cannot lose the lines that were
// already written. open_log() also registers close_log() with atexit, so the
// file is closed on a normal return from main even when the caller forgets.
void open_log();
void close_log();
bool log_file_open();
// The last lines, for the report of a crash. Takes no lock.
const char* log_tail();

void log_line(const char* format, ...);

// Flushes the log file without closing it.
void log_flush();
