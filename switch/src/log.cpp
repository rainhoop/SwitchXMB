#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE 1  // fileno()
#endif
#include "log.hpp"

#include "paths.hpp"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <sys/stat.h>
#include <unistd.h>

namespace {

constexpr const char* kLogDir = xmb::kDataDir;
constexpr const char* kLogPath = XMB_DATA_DIR "/log.txt";
// The run before this one: the log that tells why it ended.
constexpr const char* kLastPath = XMB_DATA_DIR "/log-before.txt";

FILE* g_log = nullptr;
std::mutex g_log_mutex;  // loader threads log too
// The card may take its time: a thread of its own writes what has come together.
std::mutex g_file_mutex;
std::condition_variable g_log_wake;
std::string g_pending;
bool g_log_over = false;
std::thread g_writer;

void write_pending() {
  const std::lock_guard file(g_file_mutex);  // first, to keep the order
  std::string lines;
  {
    const std::lock_guard lock(g_log_mutex);
    lines.swap(g_pending);
  }
  if (g_log == nullptr || lines.empty()) return;
  std::fwrite(lines.data(), 1, lines.size(), g_log);
  std::fflush(g_log);
}
bool g_atexit_registered = false;
char g_tail[3072] = "";
std::size_t g_tail_used = 0;

void keep(const char* line) {
  const std::size_t size = std::min(std::strlen(line), sizeof(g_tail) / 2);
  if (g_tail_used + size + 2 > sizeof(g_tail)) {  // the older half goes, up to the end of a line
    const char* from = std::strchr(g_tail + sizeof(g_tail) / 2, '\n');
    const std::size_t left = from != nullptr ? g_tail_used - static_cast<std::size_t>(from + 1 - g_tail) : 0;
    if (left > 0) std::memmove(g_tail, from + 1, left);
    g_tail_used = left;
  }
  std::memcpy(g_tail + g_tail_used, line, size);
  g_tail_used += size;
  g_tail[g_tail_used++] = '\n';
  g_tail[g_tail_used] = '\0';
}

}  // namespace

void open_log() {
  mkdir("sdmc:/switch", 0777);
  mkdir(kLogDir, 0777);
  std::remove(kLastPath);
  std::rename(kLogPath, kLastPath);
  g_log = std::fopen(kLogPath, "w");
  if (g_log != nullptr && !g_writer.joinable()) {
    g_log_over = false;
    g_writer = std::thread([] {
      std::unique_lock lock(g_log_mutex);
      while (!g_log_over) {
        g_log_wake.wait(lock, [] { return g_log_over || !g_pending.empty(); });
        lock.unlock();
        write_pending();
        lock.lock();
      }
    });
  }
  if (!g_atexit_registered) {
    // Registered once: a second open_log() would otherwise queue a second
    // close_log() for the same FILE*.
    std::atexit(close_log);
    g_atexit_registered = true;
  }
}

void close_log() {
  {
    const std::lock_guard lock(g_log_mutex);
    g_log_over = true;
  }
  g_log_wake.notify_all();
  if (g_writer.joinable()) g_writer.join();
  write_pending();
  const std::lock_guard file(g_file_mutex);
  if (g_log != nullptr) {
    std::fclose(g_log);
    g_log = nullptr;
  }
}

bool log_file_open() {
  return g_log != nullptr;
}

void log_flush() {
  write_pending();
  const std::lock_guard file(g_file_mutex);
  if (g_log != nullptr) {
    fsync(fileno(g_log));  // survives being closed from the HOME menu
  }
}

const char* log_tail() { return g_tail; }

void log_line(const char* format, ...) {
  char buffer[1024];

  va_list args;
  va_start(args, format);
  std::vsnprintf(buffer, sizeof(buffer), format, args);
  va_end(args);

  const std::lock_guard lock(g_log_mutex);
  keep(buffer);
  std::fputs(buffer, stdout);
  std::fputc('\n', stdout);
  std::fflush(stdout);

  if (g_log != nullptr) {
    g_pending += buffer;
    g_pending += '\n';
    g_log_wake.notify_one();
  }
}
