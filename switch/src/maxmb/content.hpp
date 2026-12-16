// MaXMB content model: sections and items read from folders.
//
// Specification: MaXMB (github.com/MaxiBono/MaXMB, MIT) — src-tauri/src/sections.rs
// and content/README.txt:
//   - every item has a folder of its own; an item folder holds its main file
//     (video / song / picture / document) and optionally item.json
//     ({ "title": "...", "file": "..." }), plus icon.*, preview.* (gif/video),
//     background.* and music.* files that restyle/inform the item;
//   - the item's main file is the one item.json names, or the first video,
//     then song, then picture in the folder, skipping asset files
//     (icon / preview / background / music / icon0 / pic1);
//   - when item.json is missing or lacks "title"/"file", the defaults (file
//     stem and file name) are written back on first find, then the file
//     belongs to the user;
//   - a folder holding item folders is a group (album); a folder whose
//     subfolders live under the scanned root shows as a group named after the
//     first folder layer; a folder holding two or more loose media files is
//     an album whose files are first moved into folders of their own, and
//     loose media files in the scanned root get a folder of their own too
//     (MaXMB's wrap_loose);
//   - a game folder (game.json / program.json / info.txt) is an item with
//     kind "game".
//
// All scanning happens outside the render loop; nothing here is called per
// frame.

#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace maxmb {

enum class item_kind { game, video, music, photo };

// Display name of a kind ("game", "video", "music", "photo").
std::string_view item_kind_name(item_kind kind) noexcept;

struct item_assets {
  std::string icon;        // icon.* (or icon0.*)
  std::string preview;     // preview.* — gif or short video
  std::string background;  // background.* (or pic1.*)
  std::string music;       // music.*
};

struct content_item {
  item_kind kind = item_kind::photo;
  std::string title;      // item.json "title" or the main file's stem
  std::string group;      // album/group name under the scanned root ("" = none)
  std::string folder;     // the item folder (a game folder for kind == game)
  std::string file;       // main file path ("" for a game folder without one)
  std::string file_name;  // main file name ("" for a game folder without one)
  bool item_json_found = false;    // item.json existed and parsed as an object
  bool item_json_written = false;  // this scan wrote {title, file} into it
  item_assets assets;
};

struct scan_options {
  // MaXMB sections.rs wrap_loose: move loose media files in the scanned root
  // and in albums (two or more loose media files) into item folders of their
  // own. With this off nothing is moved: those loose files are returned as
  // virtual items pointing at their current files (folder = the directory
  // holding them, group = the album name) so a read-only scan lists the same
  // media; virtual items carry no assets and no item.json.
  bool wrap_loose = true;
  // MaXMB writes {title, file} into an item folder's item.json when a key is
  // missing (and replaces a malformed one). Turn off for a strictly read-only
  // scan.
  bool write_item_json = true;
  // MaXMB stops descending after depth 12.
  unsigned max_depth = 12;
};

// Scans `root` (a section folder, e.g. content/<Section>/<Subsection>) into
// the flat item list MaXMB's sections.rs::list returns. Items of one group
// come out together; directories are visited in sorted name order.
//
// A game folder (game.json / program.json / info.txt) becomes kind "game";
// its title is program.json's / game.json's trimmed "title", else the folder
// name, and its icon/preview/background/music assets use the same lookup as
// item folders. Launch-file detection (.exe / shortcuts) and the wrapping of
// programs are deferred, so non-media loose files (apps, text, ...) are left
// alone and never listed; `.xmbl` shortcut targets named by item.json "file"
// are not resolved yet (the scan falls back to the folder's own media).
[[nodiscard]] std::vector<content_item> scan_content_folder(
    const std::string& root, const scan_options& options = {});

}  // namespace maxmb
