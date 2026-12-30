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
//   libretro      box art of older consoles; no key, only for roms
//   Nintendo      store art of the European eShop; no key
//   RetroAchievements   trophies; needs the user's name and API key
//   Themezer      catalogue of PS3 themes; no key, only when it is opened
// Only the game name leaves the console, and only when the user opens the
// picker or has switched automatic backgrounds or the tabs of older consoles on.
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
  void search_themes(const ThemeQuery& query);
  // Startup films made for the Steam Deck, from steamdeckrepo.com.
  void search_startups(const std::string& text, int page);
  void cancel();
  // Hands over what has been found since the last call. False when the search
  // is over and everything has been handed over.
  bool results(std::vector<ArtItem>& out);

  // Downloads `item` to `stem` + extension. A theme may be stopped.
  void stop_download();
  void fetch(const ArtItem& item, const std::string& stem);
  [[nodiscard]] ArtDownload download() const;

  // Finds one background for a game and stores it as `stem` + extension.
  void request(std::uint64_t id, const std::string& name, const std::string& stem, bool everywhere);
  std::uint64_t poll();

  // Covers of roms, when there is nothing else to do: SteamGridDB, then libretro. The first
  // trouble with the network ends it until the next call.
  void covers(std::vector<CoverWanted> list);
  bool cover(std::uint64_t& id, std::string& path);

  // retroachievements.org: the page first, its pictures when there is nothing else to do.
  void trophies(TrophyAsk what, int game, const std::string& user, const std::string& key);
  bool trophy_page(TrophyPage& page);
  bool trophy_icon(int& id, std::string& path);

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace xmb
