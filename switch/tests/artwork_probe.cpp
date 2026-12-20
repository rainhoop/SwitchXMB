// Asks the real picture sites, to see that they still answer the way
// artwork.cpp expects: artwork_probe "Hollow Knight" [icon|background|video|theme|startup] [--get]
// Run in a folder that contains sdmc:/switch/SwitchXMB/cache.
#include "artwork.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

int main(int argc, char** argv) {
  if (argc < 2) return 2;
  const std::string type = argc > 2 ? argv[2] : "background";
  const xmb::ArtKind kind = type == "icon"    ? xmb::ArtKind::icon
                            : type == "video" ? xmb::ArtKind::video
                            : type == "theme" ? xmb::ArtKind::theme
                            : type == "startup" ? xmb::ArtKind::startup
                                              : xmb::ArtKind::background;
  xmb::ArtService service;
  if (const char* key = std::getenv("SGDB_KEY")) service.set_key(key);
  service.start({});
  if (kind == xmb::ArtKind::theme) {
    xmb::ThemeQuery query;
    query.text = argv[1];
    service.search_themes(query);
  } else if (kind == xmb::ArtKind::startup) {
    service.search_startups(argv[1], 1);
  } else {
    service.search(kind, argv[1]);
  }
  std::vector<xmb::ArtItem> found;
  while (service.results(found)) std::this_thread::sleep_for(std::chrono::milliseconds(50));
  for (const xmb::ArtItem& item : found) {
    std::printf("%-12s %-30s %s\n             %s\n", item.source.c_str(), item.label.c_str(),
                item.url.c_str(), item.thumb.c_str());
  }
  if (argc > 3 && !found.empty()) {
    service.fetch(found.front(), "probe");
    while (service.download().state == xmb::ArtDownload::State::running) {
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    std::printf("download %s\n",
                service.download().state == xmb::ArtDownload::State::done ? "done" : "failed");
  }
  return found.empty() ? 1 : 0;
}
