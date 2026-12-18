#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE 1  // fileno()
#endif
#include "log.hpp"

#include "paths.hpp"

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <sys/stat.h>
#include <unistd.h>

namespace {

constexpr const char* kLogDir = xmb::kDataDir;
constexpr const char* kLogPath = XMB_DATA_DIR "/log.txt";
// The run before this one: the log that tells why it ended.
constexpr const char* kLastPath = XMB_DATA_DIR "/log-before.txt";

FILE* g_log = nullptr;
std::mutex g_log_mutex;  // loader threads log too
bool g_atexit_registered = false;

}  // namespace

void open_log() {
  mkdir("sdmc:/switch", 0777);
  mkdir(kLogDir, 0777);
  std::remove(kLastPath);
  std::rename(kLogPath, kLastPath);
  g_log = std::fopen(kLogPath, "w");
  if (!g_atexit_registered) {
    // Registered once: a second open_log() would otherwise queue a second
    // close_log() for the same FILE*.
    std::atexit(close_log);
    g_atexit_registered = true;
  }
}

void close_log() {
  if (g_log != nullptr) {
    std::fflush(g_log);
    std::fclose(g_log);
    g_log = nullptr;
  }
}

bool log_file_open() {
  return g_log != nullptr;
}

void log_flush() {
  if (g_log != nullptr) {
    std::fflush(g_log);
    fsync(fileno(g_log));  // survives being closed from the HOME menu
  }
}

void log_line(const char* format, ...) {
  char buffer[1024];

  va_list args;
  va_start(args, format);
  std::vsnprintf(buffer, sizeof(buffer), format, args);
  va_end(args);

  const std::lock_guard lock(g_log_mutex);
  std::fputs(buffer, stdout);
  std::fputc('\n', stdout);
  std::fflush(stdout);

  if (g_log != nullptr) {
    std::fputs(buffer, g_log);
    std::fputc('\n', g_log);
    std::fflush(g_log);
  }
}
