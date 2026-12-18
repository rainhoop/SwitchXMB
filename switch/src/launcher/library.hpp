#pragma once

#include "launcher/platform.hpp"

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace xmb {

// What the user decided about their games: pinned, hidden and folders.
// Stored in sdmc:/switch/SwitchXMB/library.txt, independent of what is
// currently installed, so reinstalling a game keeps its place.
class Library {
 public:
  void load();
  bool save() const;

  [[nodiscard]] bool favorite(std::uint64_t id) const { return favorites_.contains(id); }
  [[nodiscard]] bool hidden(std::uint64_t id) const { return hidden_.contains(id); }
  [[nodiscard]] std::string folder_of(std::uint64_t id) const;
  [[nodiscard]] const std::vector<std::string>& folders() const { return folders_; }

  void set_favorite(std::uint64_t id, bool value);
  void set_hidden(std::uint64_t id, bool value);
  // Empty name takes the game out of its folder; unknown names are created.
  void set_folder(std::uint64_t id, const std::string& name);
  bool rename_folder(const std::string& from, const std::string& to);
  void remove_folder(const std::string& name);  // games return to the root

  // Pinned first, then `mode` (Settings::sort). Stable for equal keys.
  void sort(std::vector<TitleInfo>& titles, int mode) const;

  [[nodiscard]] static std::string clean_folder_name(const std::string& name);

 private:
  std::set<std::uint64_t> favorites_;
  std::set<std::uint64_t> hidden_;
  std::vector<std::string> folders_;
  std::map<std::uint64_t, std::string> folder_of_;
};

// Natural, case-blind order for Latin and Cyrillic ("Игра 2" < "игра 10").
[[nodiscard]] int compare_names(const std::string& a, const std::string& b);
[[nodiscard]] bool name_contains(const std::string& text, const std::string& part);  // case-blind

}  // namespace xmb
