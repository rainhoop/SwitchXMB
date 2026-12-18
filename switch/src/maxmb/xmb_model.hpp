// MaXMB XMB column/category model (Switch port): the category row (users plus
// the system columns) and custom sections (System Settings > Sections) built
// from the content scanner's entries.
//
// Specification: MaXMB (github.com/MaxiBono/MaXMB, MIT) —
//   src/js/xmb.js            _buildColumns / _buildColumn (base columns)
//   src/js/xmb-shared.js     BASE_COLUMNS (column order)
//   src/js/sections.js       _withSections, _sectionColumn, _subItem,
//                            _nestedItem, _sectionItem, _sectionChildren,
//                            SECTION_MODES / TYPE_MODES / NOUNS
//   src/js/api.js            cmpNatural (natural, case/accent-blind order),
//                            noExt (FILE_EXT_RE)
//
// This is a pure data model: no file system, no rendering, no allocation in
// any render loop. Rendering replaces the legacy UI in a later step.
//
// Scope of this step (what is modelled and what waits for its subsystem):
//   - base column descriptors in MaXMB's order (users first, then
//     BASE_COLUMNS), the users column (Turn Off System, Create New User,
//     profiles), the look of the PSN column (original / modern), the fixed
//     rows of the TV/Video and Network columns, and the Game column built
//     from installed titles (name / author / icon / application id);
//   - the Photo / Music / Video stub columns are deferred in the v0.1
//     HOME-menu scope and are emitted only with `media_categories` set;
//   - variable bodies wait for their subsystems: the Settings menu tree
//     (_settingsItems), the media libraries and playlists (_mediaSectionItems
//     / _musicItems / _photoPlaylistItems), game folders/albums from the game
//     library (_gameItems), the PSN and Friends columns (accounts, trophies,
//     players);
//   - custom sections: placement (after), subsections (within, nested up to
//     the caller's depth; MAX_LAYERS = 50 is enforced when a section is
//     edited), item/folder/group building from content_item entries in every
//     SECTION_MODES order, and folder-count names;
//   - custom-section item icons reduce MaXMB's `_secIcon` spec
//     (`cust:<flags>:<url>`) to the picture path (icon_ref::kind::custom):
//     icon style / colour / transparency flags need image alpha detection and
//     theme settings that are not ported yet;
//   - content_item does not carry media tags, dates, game console / created
//     date / duplicates yet, so:
//       * "artist", "genre", "ryear", "year" and "month" group every item
//         under "Unknown" (MaXMB groups by the tags / file or game dates);
//       * "track" sorts by title (no track numbers → all 0, MaXMB's
//         fallback order);
//       * "format" groups games under "PS3" (the default console in MaXMB's
//         _formatName) and other media under Music / Photo / Video;
//       * game rows have no "Created" sub line; music/photos show their file
//         extension as the sub line, videos have no sub line (date, time and
//         duration are not read yet); music has no artist/album `pre` line;
//         there are no embedded cover thumbnails (music default icon, video
//         default icon, photo = its file);
//   - natural order follows Intl.Collator({numeric: true, sensitivity:
//     "base"}) for ASCII/Latin-1 letters (case- and accent-blind, digits
//     compared by value); other scripts compare by code point without case
//     folding (no ICU on the console).

#pragma once

#include "maxmb/content.hpp"

#include <cstdint>
#include <utility>
#include <vector>
#include <string>
#include <string_view>

namespace maxmb {

// ---------------------------------------------------------------- helpers

// MaXMB api.js noExt: strips a trailing picture / video / document / program /
// disc-image extension (FILE_EXT_RE) when something is left; "Vol. 2" stays.
[[nodiscard]] std::string no_ext(std::string_view name);

// Natural order (numeric: "Track 2" before "Track 10"; base sensitivity:
// case- and accent-blind). Negative when a < b, 0 when equal.
[[nodiscard]] int compare_natural(std::string_view a, std::string_view b);

// ------------------------------------------------------------------ icons

struct icon_ref {
  enum class kind { none, sys, art, folder, avatar, custom };
  kind type = kind::none;
  // sys: system icon file name (e.g. "tex_settings.png");
  // art: picture path; avatar: profile picture; custom: section picture path
  // (MaXMB's `cust:<flags>:<path>` with the flags not yet modelled).
  std::string path;
  std::string folder_art;  // kind::folder: first item's art ("" = none)
  std::string preview;     // animated preview (gif / video) of an item icon
  std::string full;        // full-size picture of a photo item
  item_kind folder = item_kind::game;  // kind::folder: folder type
  bool no_icon = false;    // default placeholder art, not the item's own
  bool game_art = false;   // rendered as game art (TV/Video YouTube row)
  bool plain_label = false;
  std::string art_class;   // extra art CSS class ("yt-art")
};

// --------------------------------------------------------------- items

enum class xmb_item_kind {
  action,       // "action": row with an action id (act)
  placeholder,  // "ph": visual-only row
  drill,        // drills into `children`
  game,         // "game" row
  music,        // "music" row
  photo,        // "photo" row
  video,        // "video" row
  user,         // "user": profile under Create New User
  new_user,     // "newuser": Create New User
  empty,        // "empty": empty playlist placeholder
};

// MaXMB item kind string ("action", "ph", "drill", "game", "music", "photo",
// "video", "user", "newuser", "empty").
[[nodiscard]] std::string_view xmb_item_kind_name(xmb_item_kind kind) noexcept;

struct xmb_item {
  xmb_item_kind kind = xmb_item_kind::placeholder;
  std::string title;
  std::string sub;
  std::string pre;         // music artist / album line
  icon_ref icon;
  std::string action;      // "act" of action rows
  // Installed Switch title id of a kind::game row (0 = none / source-less).
  std::uint64_t application_id = 0;
  std::string background;  // info-box backdrop or item folder background
  std::string music;       // item folder music
  bool user_sub = false;   // sub line is the user name (game utility rows)
  bool section_item = false;  // "secItem": program in a custom section
  bool app_mode = false;   // "appMode": program starts like an app
  std::vector<xmb_item> children;  // drill rows
};

struct xmb_column {
  std::string id;
  std::string label;
  std::string cat_label;  // drawn instead of label when non-empty
  icon_ref icon;
  std::vector<xmb_item> items;
  std::string section_id;  // custom-section columns only
};

// --------------------------------------------------------- base columns

struct user_profile {
  std::string name;
  std::string avatar;  // profile picture path ("" = none)
};

// One installed application read from the console's ns service: NACP name,
// author and the cached control-data icon path ("" = no icon available).
struct installed_title {
  std::uint64_t application_id = 0;
  std::string name;
  std::string author;
  std::string icon_path;
};

struct base_columns_options {
  bool locked = false;         // locked: only the users column is built
  bool logged_in_once = false; // users label "Users" instead of "Log In"
  bool psn_modern = false;     // modern PSN icon + single-line title
  // v0.1 HOME-menu scope: the Photo / Music / Video columns are deferred.
  // Without this flag (config.txt media_categories=on) they are omitted;
  // the Game column is always present.
  bool media_categories = false;
  std::vector<user_profile> users;  // profiles listed under Create New User
  // Rows of the Game column (installed titles); sorted naturally by name with
  // application id as the tie-breaker. Empty means an empty Game column.
  std::vector<installed_title> installed_titles;
};

// MaXMB BASE_COLUMNS: the system columns after Users, in order.
[[nodiscard]] const std::vector<std::string>& base_column_ids() noexcept;

// Builds the category row: [users] when locked, else [users, ...BASE_COLUMNS].
// Media columns (photo / music / video) are emitted only when
// options.media_categories is set. The Game column rows come from
// options.installed_titles; the remaining variable bodies wait for their
// subsystems (see the scope notes at the top).
[[nodiscard]] std::vector<xmb_column> build_base_columns(
    const base_columns_options& options = {});

// ------------------------------------------------------ custom sections

// Square orders (SECTION_MODES).
enum class section_mode {
  all, album, title, artist, genre, track, ryear, year, month, format,
};

[[nodiscard]] std::string_view section_mode_id(section_mode mode) noexcept;

// The orders a section folder type offers (TYPE_MODES; unknown types use
// Music's orders, as in MaXMB's _secModes).
[[nodiscard]] std::vector<section_mode> section_type_modes(std::string_view type);

// The order in use: `requested` when the type offers it, else "album".
[[nodiscard]] section_mode resolve_section_mode(std::string_view type,
                                                 std::string_view requested);

struct section_noun {
  std::string one;
  std::string many;
};

struct section_node {
  std::string title;
  std::string desc;
  std::string icon;  // picture path ("" = the section's icon / folder icon)
  // Legacy layout (older sections kept type and noun on their first
  // subsection); still read by MaXMB's _secType / _secNoun.
  std::string type;
  std::vector<std::string> noun;  // [one, many] or empty
  std::vector<section_node> children;  // subsections inside this one
};

struct section_spec {
  std::string id;
  std::string name;  // "" = "Section"
  std::string icon;  // section picture path ("" = system icon_setting.png)
  // Placement (MaXMB _withSections): "^" = first of all, "" = right after
  // Users, otherwise the id of the column this section goes after.
  std::string after;
  std::string type;  // "music" / "photo" / "video" / "game" ("" = legacy/game)
  std::vector<std::string> noun;  // [one, many] or empty
  std::vector<section_node> subs;  // first-layer subsections
};

// The section's folder type: spec.type, else the first subsection's legacy
// type, else "game".
[[nodiscard]] std::string section_type(const section_spec& spec);

// The section's folder-count name: spec.noun (when two entries), else the
// first subsection's legacy noun (when two entries), else the type's default
// (Track/Tracks, Image/Images, Title/Titles).
[[nodiscard]] section_noun section_noun_for(const section_spec& spec);

// Entries read for a section: first-layer subsection folders (index-aligned
// with spec.subs) and the section's own folders.
struct section_inputs {
  std::vector<std::vector<content_item>> sub_entries;
  std::vector<content_item> entries;
};

// MaXMB _sectionColumn: drops section-level entries whose group names one of
// the subsection folders (case-insensitive; subsections with an empty title
// have no folder).
[[nodiscard]] std::vector<content_item> filter_section_entries(
    const section_spec& spec, std::vector<content_item> entries);

// Builds a custom-section column: id "sec:<id>", label name or "Section",
// icon (custom picture or sys icon_setting.png), the first-layer subsection
// rows (nested subsections then their files), then the section's own entries
// in the requested order (invalid requests fall back to "album").
[[nodiscard]] xmb_column build_section_column(
    const section_spec& spec, const section_inputs& inputs,
    std::string_view requested_mode = {});

// MaXMB _withSections: a section column placed after `after` ("^" first, ""
// right after Users, else after the column with that id). Placement is
// retried as other sections land (30 passes, as in MaXMB); sections whose
// anchor never appears are appended at the end in their original order.
struct placed_section {
  std::string after;
  xmb_column column;
};

[[nodiscard]] std::vector<xmb_column> apply_sections(
    std::vector<xmb_column> columns,
    const std::vector<placed_section>& sections);

}  // namespace maxmb
