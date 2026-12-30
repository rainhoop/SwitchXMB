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
  // A column of the user's own. `rows` are the keys of games and apps in the
  // menu; what is not on the console now keeps its place.
  struct Tab {
    std::string name;
    std::string icon;
    std::vector<std::string> rows;
    [[nodiscard]] bool has(const std::string& row) const;
  };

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

  [[nodiscard]] const std::vector<Tab>& tabs() const { return tabs_; }
  bool add_tab(const std::string& name);  // false: the name is empty or taken
  bool rename_tab(const std::string& from, const std::string& to);
  void remove_tab(const std::string& name);
  void set_tab_icon(const std::string& name, const std::string& icon);
  void set_on_tab(const std::string& name, const std::string& row, bool value);

  // Pinned first, then `mode` (Settings::sort). Stable for equal keys.
  void sort(std::vector<TitleInfo>& titles, int mode) const;

  [[nodiscard]] static std::string clean_folder_name(const std::string& name);

 private:
  std::set<std::uint64_t> favorites_;
  std::set<std::uint64_t> hidden_;
  std::vector<std::string> folders_;
  std::map<std::uint64_t, std::string> folder_of_;
  Tab* find_tab(const std::string& name);
  std::vector<Tab> tabs_;
};

// Natural, case-blind order for Latin and Cyrillic ("Игра 2" < "игра 10").
[[nodiscard]] int compare_names(const std::string& a, const std::string& b);
[[nodiscard]] bool name_contains(const std::string& text, const std::string& part);  // case-blind

}  // namespace xmb
