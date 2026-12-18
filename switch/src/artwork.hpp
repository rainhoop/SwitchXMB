#pragma once

#include "launcher/platform.hpp"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace xmb {

// Pictures and trailers for games from several sites, on one worker thread.
//   SteamGridDB   heroes, grids; needs the user's API key
//   Steam store   library art, screenshots, trailers; no key
//   Nintendo      store art of the European eShop; no key
// Only the game name leaves the console, and only when the user opens the
// picker or has switched automatic backgrounds on.
class ArtService {
 public:
  ArtService();
  ~ArtService();

  // `prepare` runs first on the worker thread.
  void start(std::function<void()> prepare);
  void stop();
  void set_key(const std::string& key);

  // Replaces any search in progress.
  void search(ArtKind kind, const std::string& name);
  void cancel();
  // Hands over what has been found since the last call. False when the search
  // is over and everything has been handed over.
  bool results(std::vector<ArtItem>& out);

  // Downloads `item` to `stem` + extension.
  void fetch(const ArtItem& item, const std::string& stem);
  [[nodiscard]] ArtDownload download() const;

  // Finds one background for a game and stores it as `stem` + extension.
  void request(std::uint64_t id, const std::string& name, const std::string& stem, bool everywhere);
  std::uint64_t poll();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace xmb
