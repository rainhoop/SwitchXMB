#pragma once

#include "launcher/platform.hpp"

#include <functional>
#include <memory>
#include <string>

namespace xmb {

// New versions from the releases of the project on GitHub. One request at a
// time, on its own thread. Nothing about the console leaves it: the address is
// the same for everybody.
class Updater {
 public:
  Updater();
  ~Updater();

  // `prepare` runs first on the thread.
  void check(std::function<void()> prepare);
  // Downloads what check() has found to `path`. The file only gets that name
  // when its size and its SHA-256 are those GitHub told.
  void fetch(const std::string& path, std::function<void()> prepare);
  // Asks the request to end and returns at once; stop() waits for it.
  void cancel();
  void stop();
  [[nodiscard]] UpdateStatus status() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// What GitHub says about the latest release. Public for the tests.
UpdateStatus read_release(const std::string& json, const std::string& repository, const std::string& current);

}  // namespace xmb
