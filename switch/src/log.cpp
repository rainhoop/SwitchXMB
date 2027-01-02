#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE 1  // fileno()
#endif
#include "log.hpp"

#include "log_files.hpp"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <condition_variable>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {

constexpr long kLongest = 256 * 1024;

FILE* g_log = nullptr;
char g_stamp[32] = "";
char g_path[128] = "";
bool g_first = false;    // no menu.txt yet: what lies there is of an older version
bool g_collect = false;  // guarded by g_log_mutex: lines go to the file
std::mutex g_log_mutex;  // loader threads log too
// The card may take its time: a thread of its own writes what has come together.
std::mutex g_file_mutex;
std::condition_variable g_log_wake;
std::string g_pending;
bool g_log_over = false;
std::thread g_writer;
char g_last[256] = "";  // guarded by g_log_mutex: the line before, and how often it came again
int g_again = 0;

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

// Up to 1.16.0 there was a file for each day and each crash, before that for
// each start, and at first they lay beside the settings.
void tidy() {
  for (const char* name : {"log.txt", "log-before.txt", "crash.txt"}) {
    std::remove((std::string(xmb::kDataDir) + "/" + name).c_str());
  }
  std::vector<std::string> old;
  DIR* folder = opendir(xmb::kLogDir);
  if (folder == nullptr) return;
  while (const dirent* entry = readdir(folder)) {
    const std::string_view name = entry->d_name;
    if (((name.starts_with("menu_") || name.starts_with("crash_")) && name.ends_with(".txt")) || name == "log.txt" ||
        name == "log-before.txt" || name == "home-before.log" || (g_first && name == "crash.txt")) {
      old.emplace_back(name);
    }
  }
  closedir(folder);
  for (const std::string& name : old) std::remove((std::string(xmb::kLogDir) + "/" + name).c_str());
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

// Under g_log_mutex.
void put(const char* line) {
  keep(line);
  std::fputs(line, stdout);
  std::fputc('\n', stdout);
  std::fflush(stdout);
  if (!g_collect) return;
  g_pending += line;
  g_pending += '\n';
  g_log_wake.notify_one();
}
void write_again() {
  if (g_again == 0) return;
  char line[48];
  std::snprintf(line, sizeof(line), "  (%d more of the same)", g_again);
  g_again = 0;
  put(line);
}

}  // namespace

void open_log() {
  mkdir("sdmc:/switch", 0777);
  mkdir(xmb::kDataDir, 0777);
  const std::time_t now = std::time(nullptr);
  std::tm when{};
  localtime_r(&now, &when);
  std::strftime(g_stamp, sizeof(g_stamp), "%Y-%m-%d_%H-%M-%S", &when);
  std::snprintf(g_path, sizeof(g_path), "%s/menu.txt", xmb::kLogDir);
  log_to_file(xmb::logs_wanted());
  log_line("---- %s", g_stamp);
}

void log_to_file(bool on) {
  {
    const std::lock_guard lock(g_log_mutex);
    if (on == g_collect) return;
  }
  if (!on) return close_log();
  mkdir(xmb::kLogDir, 0777);
  struct stat info {};
  g_first = stat(g_path, &info) != 0;
  xmb::keep_newest(g_path, kLongest);
  g_log = std::fopen(g_path, "a");
  if (g_log == nullptr) return;
  {
    const std::lock_guard lock(g_log_mutex);
    g_collect = true;
  }
  if (!g_writer.joinable()) {
    g_log_over = false;
    g_writer = std::thread([] {
      tidy();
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
    write_again();
    g_last[0] = '\0';
    g_log_over = true;
    g_collect = false;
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

void log_keep() {
  write_pending();
  const std::lock_guard file(g_file_mutex);
  if (g_log == nullptr) return;
  std::fclose(g_log);
  g_log = std::fopen(g_path, "a");
}

const char* log_tail() { return g_tail; }

const char* log_stamp() { return g_stamp; }

void log_line(const char* format, ...) {
  char buffer[1024];

  va_list args;
  va_start(args, format);
  std::vsnprintf(buffer, sizeof(buffer), format, args);
  va_end(args);

  const std::lock_guard lock(g_log_mutex);
  if (std::strncmp(buffer, g_last, sizeof(g_last) - 1) == 0) {  // a refusal can come every frame
    ++g_again;
    return;
  }
  write_again();
  std::snprintf(g_last, sizeof(g_last), "%.255s", buffer);
  put(buffer);
}
