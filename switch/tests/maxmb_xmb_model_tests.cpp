// Unit tests for the MaXMB XMB column/category model
// (switch/src/maxmb/xmb_model.cpp).
//
// Usage: maxmb_xmb_model_tests
// Prints one "PASS  <label>" / "FAIL  <label>" line per check (mapped by
// switch/tools/run_tests.sh); details go to stderr and the exit code is
// non-zero when any check failed.

#include "maxmb/xmb_model.hpp"

#include <cstddef>
#include <iostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

int g_failures = 0;

void check(const std::string& label, bool ok, const std::string& detail = {}) {
  if (ok) {
    std::cout << "PASS  " << label << '\n';
  } else {
    ++g_failures;
    std::cout << "FAIL  " << label << '\n';
    if (!detail.empty()) std::cerr << "    " << label << ": " << detail << '\n';
  }
}

using namespace maxmb;

const xmb_column* find_column(const std::vector<xmb_column>& columns,
                              std::string_view id) {
  for (const xmb_column& column : columns) {
    if (column.id == id) return &column;
  }
  return nullptr;
}

const xmb_item* find_item(const std::vector<xmb_item>& items,
                          std::string_view title) {
  for (const xmb_item& item : items) {
    if (item.title == title) return &item;
  }
  return nullptr;
}

bool tree_has_title(const std::vector<xmb_item>& items, std::string_view title) {
  for (const xmb_item& item : items) {
    if (item.title == title || tree_has_title(item.children, title)) return true;
  }
  return false;
}

std::size_t tree_count(const std::vector<xmb_item>& items) {
  std::size_t total = items.size();
  for (const xmb_item& item : items) total += tree_count(item.children);
  return total;
}

std::vector<std::string> titles(const std::vector<xmb_item>& items) {
  std::vector<std::string> out;
  for (const xmb_item& item : items) out.push_back(item.title);
  return out;
}

content_item media_entry(item_kind kind, std::string title, std::string file,
                         std::string file_name, std::string group = {}) {
  content_item entry;
  entry.kind = kind;
  entry.title = std::move(title);
  entry.group = std::move(group);
  entry.file = std::move(file);
  entry.file_name = std::move(file_name);
  return entry;
}

content_item game_entry(std::string title, std::string group = {},
                        std::string icon = {}, std::string preview = {}) {
  content_item entry;
  entry.kind = item_kind::game;
  entry.title = std::move(title);
  entry.group = std::move(group);
  entry.assets.icon = std::move(icon);
  entry.assets.preview = std::move(preview);
  return entry;
}

xmb_column dummy_section(const std::string& id) {
  xmb_column column;
  column.id = "sec:" + id;
  column.label = id;
  column.section_id = id;
  return column;
}

// ------------------------------------------------------------------ helpers

void test_helpers() {
  check("natural order puts Track 2 before Track 10",
        compare_natural("Track 2", "Track 10") < 0);
  check("natural order is case-insensitive",
        compare_natural("Apple", "apple") == 0);
  check("natural order is accent-blind (Cafe = Café)",
        compare_natural("Cafe", "Caf\u00E9") == 0);
  check("natural order compares digit runs by value (a1 = a01)",
        compare_natural("a1", "a01") == 0);
  check("natural order compares numbers above 9 correctly (Game 2 < Game 10)",
        compare_natural("Game 2", "Game 10") < 0 &&
            compare_natural("Game 10", "Game 9") > 0);
  check("natural order falls back to text (a < b)",
        compare_natural("a", "b") < 0 && compare_natural("b", "a") > 0);

  check("no_ext strips picture extension (photo.JPG -> photo)",
        no_ext("photo.JPG") == "photo");
  check("no_ext strips document extension (file.pdf -> file)",
        no_ext("file.pdf") == "file");
  check("no_ext keeps names with a version number (Vol. 2)",
        no_ext("Vol. 2") == "Vol. 2");
  check("no_ext keeps unknown extensions (file.txt)",
        no_ext("file.txt") == "file.txt");
  check("no_ext ignores a leading-dot name (.mp3)",
        no_ext(".mp3") == ".mp3");
  check("no_ext ignores an unknown final extension (a.tar.gz)",
        no_ext("a.tar.gz") == "a.tar.gz");
  check("no_ext strips a compound known extension (installer.appref-ms)",
        no_ext("installer.appref-ms") == "installer");

  check("item kind names follow MaXMB (ph / newuser / empty)",
        xmb_item_kind_name(xmb_item_kind::placeholder) == "ph" &&
            xmb_item_kind_name(xmb_item_kind::new_user) == "newuser" &&
            xmb_item_kind_name(xmb_item_kind::empty) == "empty" &&
            xmb_item_kind_name(xmb_item_kind::action) == "action");
}

// -------------------------------------------------------------- base columns

void test_base_columns() {
  const std::vector<std::string> expected_ids = {
      "settings", "photo", "music", "video", "tvvideo",
      "game", "network", "psn", "friends"};
  check("base_column_ids matches MaXMB BASE_COLUMNS",
        base_column_ids() == expected_ids);

  const std::vector<xmb_column> columns = build_base_columns();
  std::vector<std::string> ids;
  for (const xmb_column& column : columns) ids.push_back(column.id);
  check("default row hides media: users + seven system columns",
        ids == std::vector<std::string>{"users", "settings", "tvvideo",
                                        "game", "network", "psn", "friends"});

  base_columns_options with_media;
  with_media.media_categories = true;
  const std::vector<xmb_column> full_columns = build_base_columns(with_media);
  std::vector<std::string> full_ids;
  for (const xmb_column& column : full_columns) full_ids.push_back(column.id);
  check("media_categories flag restores the ten-column MaXMB order",
        full_ids ==
            std::vector<std::string>{"users", "settings", "photo", "music",
                                     "video", "tvvideo", "game", "network",
                                     "psn", "friends"});
  check("media columns are absent without the media_categories flag",
        find_column(columns, "photo") == nullptr &&
            find_column(columns, "music") == nullptr &&
            find_column(columns, "video") == nullptr);

  base_columns_options locked;
  locked.locked = true;
  const std::vector<xmb_column> locked_columns = build_base_columns(locked);
  check("locked row holds only the users column",
        locked_columns.size() == 1 && locked_columns[0].id == "users");

  const xmb_column* users = find_column(columns, "users");
  check("users column label is Log In before signing in",
        users && users->label == "Log In" && users->cat_label.empty() &&
            users->icon.type == icon_ref::kind::sys &&
            users->icon.path == "tex_user.png");
  check("users column has Turn Off System then Create New User",
        users && users->items.size() == 2 &&
            users->items[0].kind == xmb_item_kind::action &&
            users->items[0].action == "turnoff" &&
            users->items[0].title == "Turn Off System" &&
            users->items[0].icon.type == icon_ref::kind::sys &&
            users->items[0].icon.path == "icon_poweroff.png" &&
            users->items[1].kind == xmb_item_kind::new_user &&
            users->items[1].title == "Create New User" &&
            users->items[1].icon.path == "icon_newuser.png");

  base_columns_options with_users;
  with_users.logged_in_once = true;
  with_users.users = {{"Alice", "alice.png"}, {"Bob", ""}};
  const std::vector<xmb_column> user_columns = build_base_columns(with_users);
  const xmb_column* user_col = find_column(user_columns, "users");
  check("users column label is Users after signing in",
        user_col && user_col->label == "Users");
  check("profiles follow Create New User as user rows",
        user_col && user_col->items.size() == 4 &&
            user_col->items[2].kind == xmb_item_kind::user &&
            user_col->items[2].title == "Alice" &&
            user_col->items[2].icon.type == icon_ref::kind::avatar &&
            user_col->items[2].icon.path == "alice.png" &&
            user_col->items[2].sub.empty() &&
            user_col->items[3].title == "Bob" && user_col->items[3].sub.empty());

  const xmb_column* settings = find_column(columns, "settings");
  check("settings column descriptor",
        settings && settings->label == "Settings" &&
            settings->icon.type == icon_ref::kind::sys &&
            settings->icon.path == "tex_sysconf.png" &&
            settings->items.empty());

  const xmb_column* photo = find_column(full_columns, "photo");
  check("photo column descriptor and fixed rows",
        photo && photo->label == "Photo" &&
            photo->icon.path == "tex_photo.png" && photo->items.size() == 3 &&
            photo->items[0].kind == xmb_item_kind::placeholder &&
            photo->items[0].title == "Search for Media Servers" &&
            photo->items[0].icon.path == "icon_mediaserver_search.png" &&
            photo->items[1].kind == xmb_item_kind::action &&
            photo->items[1].action == "photo_gallery" &&
            photo->items[1].title == "Photo Gallery" &&
            photo->items[1].background == "cinfo-bg-photogallery.jpg" &&
            photo->items[1].icon.path == "photo_gallery.png" &&
            photo->items[1].sub.find("possibilities are endless!") !=
                std::string::npos &&
            photo->items[2].kind == xmb_item_kind::drill &&
            photo->items[2].title == "Playlists" &&
            photo->items[2].icon.path == "icon_playlist.png" &&
            photo->items[2].children.empty());

  const xmb_column* music = find_column(full_columns, "music");
  check("music column descriptor and fixed rows",
        music && music->label == "Music" &&
            music->icon.path == "icon_music.png" && music->items.size() == 2 &&
            music->items[0].title == "Search for Media Servers" &&
            music->items[1].kind == xmb_item_kind::drill &&
            music->items[1].title == "Playlists" &&
            music->items[1].icon.path == "icon_playlist.png");

  const xmb_column* video = find_column(full_columns, "video");
  check("video column descriptor and fixed rows",
        video && video->label == "Video" &&
            video->icon.path == "icon_video.png" && video->items.size() == 4 &&
            video->items[0].title == "BD Data Utility" &&
            video->items[0].icon.path == "icon_gamedata.png" &&
            video->items[1].title == "Search for Media Servers" &&
            video->items[2].title == "Video Editor & Uploader" &&
            video->items[2].icon.path == "icon_video_upload.png" &&
            video->items[3].title == "PlayStation\u00AEStore" &&
            video->items[3].background == "cinfo-bg-storevideo.jpg" &&
            video->items[3].icon.path == "store.png");

  const xmb_column* game = find_column(columns, "game");
  check("game column descriptor has no rows without installed titles",
        game && game->label == "Game" && game->icon.path == "tex_game.png" &&
            game->items.empty());

  base_columns_options with_titles;
  with_titles.installed_titles = {
      {0x0100000000000002ULL, "Zelda 10", "Nintendo",
       "sdmc:/switch/OpenXMB/cache/icons/0100000000000002.jpg"},
      {0x0100000000000001ULL, "Alpha 2", "Indie", ""},
      {0x0100000000000003ULL, "Zelda 2", "", "icon.png"},
  };
  const std::vector<xmb_column> titled_columns =
      build_base_columns(with_titles);
  const xmb_column* titled_game = find_column(titled_columns, "game");
  check("game column rows come from installed titles sorted naturally",
        titled_game && titled_game->items.size() == 3 &&
            titled_game->items[0].kind == xmb_item_kind::game &&
            titled_game->items[0].title == "Alpha 2" &&
            titled_game->items[0].sub == "Indie" &&
            titled_game->items[0].application_id == 0x0100000000000001ULL &&
            titled_game->items[0].icon.type == icon_ref::kind::art &&
            titled_game->items[0].icon.path.empty() &&
            titled_game->items[0].icon.no_icon &&
            titled_game->items[1].kind == xmb_item_kind::game &&
            titled_game->items[1].title == "Zelda 2" &&
            titled_game->items[1].sub.empty() &&
            titled_game->items[1].application_id == 0x0100000000000003ULL &&
            !titled_game->items[1].icon.no_icon &&
            titled_game->items[1].icon.path == "icon.png" &&
            titled_game->items[2].kind == xmb_item_kind::game &&
            titled_game->items[2].title == "Zelda 10" &&
            titled_game->items[2].sub == "Nintendo" &&
            titled_game->items[2].application_id == 0x0100000000000002ULL &&
            titled_game->items[2].icon.path ==
                "sdmc:/switch/OpenXMB/cache/icons/0100000000000002.jpg" &&
            !titled_game->items[2].icon.no_icon);

  base_columns_options ties;
  ties.installed_titles = {
      {0x20ULL, "Same Name", "B", "b.png"},
      {0x10ULL, "Same Name", "A", "a.png"},
  };
  const std::vector<xmb_column> tie_columns = build_base_columns(ties);
  const xmb_column* tie_game = find_column(tie_columns, "game");
  check("equal title names are ordered by application id",
        tie_game && tie_game->items.size() == 2 &&
            tie_game->items[0].application_id == 0x10ULL &&
            tie_game->items[0].icon.path == "a.png" &&
            tie_game->items[1].application_id == 0x20ULL);

  base_columns_options unnamed;
  unnamed.installed_titles = {{0x01000000000000abULL, "", "", ""}};
  const std::vector<xmb_column> unnamed_columns =
      build_base_columns(unnamed);
  const xmb_column* unnamed_game = find_column(unnamed_columns, "game");
  check("title without a NACP name falls back to Title <id>",
        unnamed_game && unnamed_game->items.size() == 1 &&
            unnamed_game->items[0].title == "Title 01000000000000ab" &&
            unnamed_game->items[0].icon.no_icon);

  const xmb_column* network = find_column(columns, "network");
  check("network column descriptor and fixed rows",
        network && network->label == "Network" &&
            network->icon.path == "icon_network.png" &&
            network->items.size() == 5 &&
            network->items[0].title == "Online Instruction Manuals" &&
            network->items[1].title == "Remote Play" &&
            network->items[1].sub.find("remote play device") !=
                std::string::npos &&
            network->items[2].kind == xmb_item_kind::action &&
            network->items[2].action == "inet_browser" &&
            network->items[2].title == "Internet Browser" &&
            network->items[3].kind == xmb_item_kind::action &&
            network->items[3].action == "inet_search" &&
            network->items[3].title == "Internet Search" &&
            network->items[4].title == "Download Management" &&
            network->items[4].icon.path == "icon_download.png");

  const xmb_column* tvvideo = find_column(columns, "tvvideo");
  check("tvvideo column descriptor and fixed rows",
        tvvideo && tvvideo->label == "TV/Video Services" &&
            tvvideo->icon.path == "icon_tv.png" &&
            tvvideo->items.size() == 2 &&
            tvvideo->items[0].kind == xmb_item_kind::placeholder &&
            tvvideo->items[0].title == "My Channels" &&
            tvvideo->items[0].background == "cinfo-bg-whatsnew.jpg" &&
            tvvideo->items[0].icon.path == "mychannels.png" &&
            tvvideo->items[1].kind == xmb_item_kind::action &&
            tvvideo->items[1].action == "youtube" &&
            tvvideo->items[1].title == "YouTube" &&
            tvvideo->items[1].icon.type == icon_ref::kind::art &&
            tvvideo->items[1].icon.path ==
                "./assets/icons/system/youtube.png" &&
            tvvideo->items[1].icon.game_art &&
            tvvideo->items[1].icon.plain_label &&
            tvvideo->items[1].icon.art_class == "yt-art");

  const xmb_column* psn = find_column(columns, "psn");
  check("psn column original look (sphere, two-line title)",
        psn && psn->label == "PlayStation\u00AE\nNetwork" &&
            psn->cat_label == "PlayStation\u00AE\nNetwork" &&
            psn->icon.type == icon_ref::kind::sys &&
            psn->icon.path == "psn_sphere.png" && psn->items.empty());
  base_columns_options modern;
  modern.psn_modern = true;
  const std::vector<xmb_column> modern_columns = build_base_columns(modern);
  const xmb_column* modern_psn = find_column(modern_columns, "psn");
  check("psn column modern look (tex_psn, one-line title)",
        modern_psn &&
            modern_psn->cat_label == "PlayStation\u2122Network" &&
            modern_psn->icon.path == "tex_psn.png");

  const xmb_column* friends = find_column(columns, "friends");
  check("friends column descriptor",
        friends && friends->label == "Friends" &&
            friends->icon.path == "icon_friend.png" && friends->items.empty());
}

// ----------------------------------------------------------- section modes

void test_section_helpers() {
  check("section_mode_id names",
        section_mode_id(section_mode::all) == "all" &&
            section_mode_id(section_mode::album) == "album" &&
            section_mode_id(section_mode::ryear) == "ryear" &&
            section_mode_id(section_mode::format) == "format");

  auto ids = [](const std::vector<section_mode>& modes) {
    std::vector<std::string> out;
    for (section_mode mode : modes) out.push_back(std::string(section_mode_id(mode)));
    return out;
  };
  check("music orders match TYPE_MODES.music",
        ids(section_type_modes("music")) ==
            std::vector<std::string>{"all", "album", "artist", "genre",
                                     "track", "title", "ryear"});
  check("photo orders match TYPE_MODES.photo",
        ids(section_type_modes("photo")) ==
            std::vector<std::string>{"all", "month", "year", "album"});
  check("video orders match TYPE_MODES.video",
        ids(section_type_modes("video")) ==
            std::vector<std::string>{"all", "title", "month", "album"});
  check("game orders match TYPE_MODES.game",
        ids(section_type_modes("game")) ==
            std::vector<std::string>{"all", "format", "album"});
  check("unknown type uses the music orders",
        ids(section_type_modes("weird")) == ids(section_type_modes("music")));

  check("order valid for the type is kept (video: title)",
        resolve_section_mode("video", "title") == section_mode::title);
  check("order not offered by the type falls back to album (photo: title)",
        resolve_section_mode("photo", "title") == section_mode::album);
  check("unknown order falls back to album",
        resolve_section_mode("music", "bogus") == section_mode::album);

  section_spec spec;
  spec.id = "s";
  check("section type defaults to game", section_type(spec) == "game");
  spec.subs.push_back(section_node{"One", "", "", "music", {}, {}});
  check("legacy subsection type is used when the section has none",
        section_type(spec) == "music");
  spec.type = "video";
  check("section type wins over legacy subsection type",
        section_type(spec) == "video");

  section_spec nouns;
  check("default noun for game is Title/Titles",
        section_noun_for(nouns).one == "Title" &&
            section_noun_for(nouns).many == "Titles");
  nouns.type = "music";
  check("default noun for music is Track/Tracks",
        section_noun_for(nouns).one == "Track" &&
            section_noun_for(nouns).many == "Tracks");
  nouns.type = "photo";
  check("default noun for photo is Image/Images",
        section_noun_for(nouns).one == "Image" &&
            section_noun_for(nouns).many == "Images");
  section_spec custom;
  custom.type = "video";
  custom.noun = {"Episode", "Episodes"};
  check("custom section noun is used",
        section_noun_for(custom).one == "Episode" &&
            section_noun_for(custom).many == "Episodes");
  section_spec legacy;
  legacy.subs.push_back(section_node{"Sub", "", "", "", {"Disc", "Discs"}, {}});
  check("legacy subsection noun is used when the section has none",
        section_noun_for(legacy).one == "Disc" &&
            section_noun_for(legacy).many == "Discs");
  section_spec bad;
  bad.type = "music";
  bad.noun = {"Broken"};
  bad.subs.push_back(section_node{"Sub", "", "", "", {"Disc", "Discs"}, {}});
  check("malformed section noun falls back to the type default",
        section_noun_for(bad).one == "Track" &&
            section_noun_for(bad).many == "Tracks");
}

// ------------------------------------------------------- section building

void test_section_column_basics() {
  section_spec spec;
  spec.id = "s1";
  spec.name = "My Stuff";
  spec.icon = "sec.png";
  spec.type = "music";
  section_node sub;
  sub.title = "Faves";
  sub.desc = "Favourite songs";
  sub.icon = "faves.png";
  spec.subs.push_back(sub);
  section_inputs inputs;
  inputs.sub_entries.resize(1);

  const xmb_column column = build_section_column(spec, inputs);
  check("section column id, label, section id and icon",
        column.id == "sec:s1" && column.label == "My Stuff" &&
            column.section_id == "s1" &&
            column.icon.type == icon_ref::kind::custom &&
            column.icon.path == "sec.png");
  check("empty subsection (no files, no nested) is a placeholder",
        column.items.size() == 1 &&
            column.items[0].kind == xmb_item_kind::placeholder &&
            column.items[0].title == "Faves" &&
            column.items[0].sub == "Favourite songs" &&
            column.items[0].icon.type == icon_ref::kind::custom &&
            column.items[0].icon.path == "faves.png");

  section_spec bare;
  bare.id = "bare";
  const xmb_column bare_column = build_section_column(bare, {});
  check("section without name/icon uses Section and icon_setting.png",
        bare_column.label == "Section" &&
            bare_column.icon.type == icon_ref::kind::sys &&
            bare_column.icon.path == "icon_setting.png" &&
            bare_column.items.empty());

  section_spec no_sub_icon = spec;
  no_sub_icon.subs[0].icon.clear();
  const xmb_column inherited = build_section_column(no_sub_icon, {});
  check("subsection without its own icon uses the section icon",
        inherited.items.size() == 1 &&
            inherited.items[0].icon.type == icon_ref::kind::custom &&
            inherited.items[0].icon.path == "sec.png");

  section_spec no_icons = spec;
  no_icons.icon.clear();
  no_icons.subs[0].icon.clear();
  const xmb_column folders = build_section_column(no_icons, {});
  check("subsection without any picture is a music folder icon",
        folders.icon.type == icon_ref::kind::sys &&
            folders.icon.path == "icon_setting.png" &&
            folders.items.size() == 1 &&
            folders.items[0].icon.type == icon_ref::kind::folder &&
            folders.items[0].icon.folder == item_kind::music);

  section_spec untitled = spec;
  untitled.subs[0].title.clear();
  const xmb_column untitled_column = build_section_column(untitled, {});
  check("empty subsection title shows Subsection",
        untitled_column.items.size() == 1 &&
            untitled_column.items[0].title == "Subsection");
}

void test_section_subsections() {
  section_spec spec;
  spec.id = "s2";
  spec.name = "Music";
  spec.icon = "sec.png";
  spec.type = "music";
  section_node sub;
  sub.title = "Faves";
  sub.desc = "desc";
  sub.icon = "faves.png";
  spec.subs.push_back(sub);
  section_inputs inputs;
  inputs.sub_entries.resize(1);
  inputs.sub_entries[0].push_back(
      media_entry(item_kind::music, "Song B", "b.mp3", "b.mp3"));
  inputs.sub_entries[0].push_back(
      media_entry(item_kind::music, "Song A", "a.mp3", "a.mp3"));

  const xmb_column column = build_section_column(spec, inputs);
  check("subsection with files is a drill with the files in album order",
        column.items.size() == 1 &&
            column.items[0].kind == xmb_item_kind::drill &&
            column.items[0].title == "Faves" && column.items[0].sub == "desc" &&
            column.items[0].icon.path == "faves.png" &&
            column.items[0].children.size() == 2 &&
            column.items[0].children[0].title == "Song A" &&
            column.items[0].children[1].title == "Song B" &&
            column.items[0].children[0].kind == xmb_item_kind::music &&
            column.items[0].children[0].sub == "MP3" &&
            column.items[0].children[0].icon.type == icon_ref::kind::sys &&
            column.items[0].children[0].icon.path == "icon_music_default.png");

  section_node leaf;
  leaf.title = "Leaf";
  leaf.desc = "leaf desc";
  section_node parent;
  parent.title = "Disc 1";
  parent.desc = "disc desc";
  parent.children.push_back(leaf);
  section_node nested;
  nested.title = "Albums";
  nested.desc = "nested desc";
  nested.children.push_back(parent);
  spec.subs.push_back(nested);
  section_node solo_leaf;
  solo_leaf.title = "Leaf";
  solo_leaf.desc = "leaf desc";
  spec.subs.push_back(solo_leaf);
  section_inputs nested_inputs;
  nested_inputs.sub_entries.resize(3);
  nested_inputs.sub_entries[2].push_back(
      media_entry(item_kind::music, "Leaf Song", "l.mp3", "l.mp3"));
  const xmb_column with_nested = build_section_column(spec, nested_inputs);
  const xmb_item* nest_item =
      with_nested.items.size() >= 3 ? &with_nested.items[1] : nullptr;
  check("nested subsections become drill rows with placeholder leaves",
        nest_item && nest_item->kind == xmb_item_kind::drill &&
            nest_item->title == "Albums" &&
            nest_item->sub == "nested desc" &&
            nest_item->icon.type == icon_ref::kind::custom &&
            nest_item->icon.path == "sec.png" &&
            nest_item->children.size() == 1 &&
            nest_item->children[0].kind == xmb_item_kind::drill &&
            nest_item->children[0].title == "Disc 1" &&
            nest_item->children[0].sub == "disc desc" &&
            nest_item->children[0].children.size() == 1 &&
            nest_item->children[0].children[0].kind ==
                xmb_item_kind::placeholder &&
            nest_item->children[0].children[0].title == "Leaf" &&
            nest_item->children[0].children[0].sub == "leaf desc");
  check("sub_entries are aligned with spec.subs (third subsection gets its files)",
        with_nested.items.size() == 3 &&
            with_nested.items[0].kind == xmb_item_kind::placeholder &&
            with_nested.items[2].kind == xmb_item_kind::drill &&
            with_nested.items[2].children.size() == 1 &&
            with_nested.items[2].children[0].title == "Leaf Song");

  section_spec mixed_spec;
  mixed_spec.id = "mixed";
  mixed_spec.type = "music";
  section_node mixed_sub;
  mixed_sub.title = "Mix";
  mixed_sub.desc = "mixed desc";
  mixed_sub.children.push_back(solo_leaf);
  mixed_spec.subs.push_back(mixed_sub);
  section_inputs mixed;
  mixed.sub_entries.resize(1);
  mixed.sub_entries[0].push_back(
      media_entry(item_kind::music, "Song", "s.mp3", "s.mp3"));
  const xmb_column mixed_col = build_section_column(mixed_spec, mixed);
  check("subsection with nested rows and files lists nested rows first",
        mixed_col.items.size() == 1 &&
            mixed_col.items[0].kind == xmb_item_kind::drill &&
            mixed_col.items[0].children.size() == 2 &&
            mixed_col.items[0].children[0].title == "Leaf" &&
            mixed_col.items[0].children[0].kind ==
                xmb_item_kind::placeholder &&
            mixed_col.items[0].children[1].title == "Song" &&
            mixed_col.items[0].children[1].kind == xmb_item_kind::music);
}

void test_section_filtering() {
  section_spec spec;
  spec.id = "s3";
  spec.name = "Filtered";
  spec.type = "music";
  spec.subs.push_back(section_node{"Faves", "", "", {}, {}, {}});
  spec.subs.push_back(section_node{"", "", "", {}, {}, {}});
  section_inputs inputs;
  inputs.sub_entries.resize(2);
  inputs.entries.push_back(
      media_entry(item_kind::music, "Hidden 1", "h1.mp3", "h1.mp3", "faves"));
  inputs.entries.push_back(
      media_entry(item_kind::music, "Hidden 2", "h2.mp3", "h2.mp3", "FAVES"));
  inputs.entries.push_back(
      media_entry(item_kind::music, "Grouped", "g.mp3", "g.mp3", "Other"));
  inputs.entries.push_back(
      media_entry(item_kind::music, "Loose", "l.mp3", "l.mp3"));

  const xmb_column column = build_section_column(spec, inputs);
  check("section entries in a subsection's group are filtered out (case-insensitive)",
        !tree_has_title(column.items, "Hidden 1") &&
            !tree_has_title(column.items, "Hidden 2") &&
            tree_has_title(column.items, "Grouped") &&
            tree_has_title(column.items, "Loose"));
  check("root items are subsections first, then section entries",
        column.items.size() == 4 &&
            column.items[0].title == "Faves" &&
            column.items[1].title == "Subsection" &&
            column.items[2].title == "Other" &&
            column.items[3].title == "Loose");
}

void test_album_order() {
  section_spec spec;
  spec.id = "s4";
  spec.name = "Albums";
  spec.type = "music";
  section_inputs inputs;
  content_item art = media_entry(item_kind::music, "A Art", "a.mp3", "a.mp3", "Zed");
  art.assets.icon = "art.png";
  inputs.entries.push_back(art);
  inputs.entries.push_back(
      media_entry(item_kind::music, "B Plain", "b.mp3", "b.mp3", "Zed"));
  inputs.entries.push_back(
      media_entry(item_kind::music, "Only One", "o.mp3", "o.mp3", "Solo"));
  content_item b = media_entry(item_kind::music, "B", "hb.mp3", "hb.mp3", "Albums");
  b.assets.icon = "cover_b.png";
  inputs.entries.push_back(b);
  inputs.entries.push_back(
      media_entry(item_kind::music, "A", "ha.mp3", "ha.mp3", "Albums"));
  inputs.entries.push_back(
      media_entry(item_kind::music, "Loose 10", "l10.mp3", "l10.mp3"));
  inputs.entries.push_back(
      media_entry(item_kind::music, "Loose 2", "l2.mp3", "l2.mp3"));

  const xmb_column column = build_section_column(spec, inputs);
  check("album order: folders sorted by name, then loose items sorted by title",
        titles(column.items) ==
            std::vector<std::string>{"Albums", "Solo", "Zed", "Loose 2",
                                     "Loose 10"});
  const xmb_item* albums = find_item(column.items, "Albums");
  const xmb_item* solo = find_item(column.items, "Solo");
  const xmb_item* zed = find_item(column.items, "Zed");
  check("folder rows count their items with the section noun (plural/singular)",
        albums && albums->kind == xmb_item_kind::drill &&
            albums->sub == "2 Tracks" && solo && solo->sub == "1 Track" &&
            zed && zed->sub == "2 Tracks");
  check("folder icon uses the section folder type and the first item's art",
        albums && albums->icon.type == icon_ref::kind::folder &&
            albums->icon.folder == item_kind::music &&
            albums->icon.folder_art.empty() &&  // first "A" has the default icon
            zed && zed->icon.folder_art == "art.png" &&
            solo && solo->icon.folder_art.empty());
  check("folder children stay sorted by title",
        albums && titles(albums->children) ==
                      std::vector<std::string>{"A", "B"} &&
            zed && titles(zed->children) ==
                       std::vector<std::string>{"A Art", "B Plain"} &&
            albums->children[1].icon.type == icon_ref::kind::art &&
            albums->children[1].icon.path == "cover_b.png");
  check("loose items keep their media kind",
        column.items.size() == 5 &&
            column.items[3].kind == xmb_item_kind::music &&
            column.items[4].kind == xmb_item_kind::music);

  section_spec photo;
  photo.id = "p1";
  photo.type = "photo";
  section_inputs photo_inputs;
  photo_inputs.entries.push_back(
      media_entry(item_kind::photo, "Alpha", "pics/alpha.jpg", "alpha.jpg", "Trip"));
  photo_inputs.entries.push_back(
      media_entry(item_kind::photo, "Beta", "pics/beta.jpg", "beta.jpg", "Trip"));
  const xmb_column photo_col = build_section_column(photo, photo_inputs);
  check("photo folder art comes from its first photo and noun is Image(s)",
        photo_col.items.size() == 1 &&
            photo_col.items[0].title == "Trip" &&
            photo_col.items[0].sub == "2 Images" &&
            photo_col.items[0].icon.folder == item_kind::photo &&
            photo_col.items[0].icon.folder_art == "pics/alpha.jpg");

  section_spec custom = spec;
  custom.noun = {"Episode", "Episodes"};
  custom.type = "video";
  section_inputs custom_inputs;
  custom_inputs.entries.push_back(
      media_entry(item_kind::video, "One", "one.mp4", "one.mp4", "Season 1"));
  custom_inputs.entries.push_back(
      media_entry(item_kind::video, "Two", "two.mp4", "two.mp4", "Season 1"));
  custom_inputs.entries.push_back(
      media_entry(item_kind::video, "Extra", "x.mp4", "x.mp4", "Bonus"));
  const xmb_column custom_col = build_section_column(custom, custom_inputs);
  check("custom folder noun is used for singular and plural",
        custom_col.items.size() == 2 &&
            custom_col.items[0].title == "Bonus" &&
            custom_col.items[0].sub == "1 Episode" &&
            custom_col.items[1].title == "Season 1" &&
            custom_col.items[1].sub == "2 Episodes");
}

void test_sort_modes() {
  section_spec music;
  music.id = "m1";
  music.type = "music";
  section_inputs inputs;
  inputs.entries.push_back(
      media_entry(item_kind::music, "Song 10", "s10.mp3", "s10.mp3"));
  inputs.entries.push_back(
      media_entry(item_kind::music, "Song 2", "s2.mp3", "s2.mp3"));
  inputs.entries.push_back(
      media_entry(item_kind::music, "Song 1", "s1.mp3", "s1.mp3"));

  const xmb_column all = build_section_column(music, inputs, "all");
  check("All order is a flat natural title order",
        titles(all.items) ==
            std::vector<std::string>{"Song 1", "Song 2", "Song 10"} &&
            all.items[0].kind == xmb_item_kind::music);

  const xmb_column track = build_section_column(music, inputs, "track");
  check("By Track without track numbers falls back to title order",
        titles(track.items) ==
            std::vector<std::string>{"Song 1", "Song 2", "Song 10"} &&
            track.items[0].kind == xmb_item_kind::music);

  section_inputs title_inputs;
  title_inputs.entries.push_back(
      media_entry(item_kind::music, "apple", "a.mp3", "a.mp3"));
  title_inputs.entries.push_back(
      media_entry(item_kind::music, "Banana", "b.mp3", "b.mp3"));
  title_inputs.entries.push_back(
      media_entry(item_kind::music, "10cc", "c.mp3", "c.mp3"));
  title_inputs.entries.push_back(
      media_entry(item_kind::music, "\u00E9l\u00E9phant", "e.mp3", "e.mp3"));
  title_inputs.entries.push_back(
      media_entry(item_kind::music, "banana", "b2.mp3", "b2.mp3"));
  const xmb_column by_title = build_section_column(music, title_inputs, "title");
  std::string by_title_detail;
  for (const xmb_item& item : by_title.items) by_title_detail += "[" + item.title + "]";
  const bool by_title_ok =
      titles(by_title.items) ==
          std::vector<std::string>{"1", "A", "B", "\u00C9"} &&
      by_title.items.size() == 4 &&
      by_title.items[1].children.size() == 1 &&
      by_title.items[1].children[0].title == "apple" &&
      by_title.items[2].children.size() == 2 &&
      by_title.items[3].children.size() == 1 &&
      by_title.items[3].children[0].title == "\u00E9l\u00E9phant" &&
      by_title.items[0].sub == "1 Track" &&
      by_title.items[2].sub == "2 Tracks";
  check("By Title folds groups to the uppercased first character", by_title_ok,
        by_title_detail);

  section_inputs falling;
  falling.entries.push_back(
      media_entry(item_kind::music, "Song", "s.mp3", "s.mp3", "Album"));
  falling.entries.push_back(
      media_entry(item_kind::music, "Loose", "l.mp3", "l.mp3"));
  section_spec photo = music;
  photo.type = "photo";
  const xmb_column fallback = build_section_column(photo, falling, "title");
  check("order not offered by the type behaves as By Album",
        titles(fallback.items) ==
                std::vector<std::string>{"Album", "Loose"} &&
            fallback.items[0].kind == xmb_item_kind::drill &&
            fallback.items[0].children[0].kind == xmb_item_kind::music);

  for (std::string_view mode : {"artist", "genre", "ryear"}) {
    const xmb_column grouped = build_section_column(music, inputs, mode);
    check(std::string("music order ") + std::string(mode) +
              " groups all items under Unknown (tags not read yet)",
          grouped.items.size() == 1 &&
              grouped.items[0].kind == xmb_item_kind::drill &&
              grouped.items[0].title == "Unknown" &&
              grouped.items[0].children.size() == 3);
  }
  for (std::string_view mode : {"year", "month"}) {
    const xmb_column grouped = build_section_column(photo, falling, mode);
    check(std::string("photo order ") + std::string(mode) +
              " groups all items under Unknown (dates not read yet)",
          grouped.items.size() == 1 &&
              grouped.items[0].kind == xmb_item_kind::drill &&
              grouped.items[0].title == "Unknown" &&
              grouped.items[0].children.size() == 2);
  }

  section_spec game;
  game.id = "g1";
  game.type = "game";
  section_inputs mixed;
  mixed.entries.push_back(game_entry("Some Game"));
  mixed.entries.push_back(
      media_entry(item_kind::music, "Song", "s.mp3", "s.mp3"));
  mixed.entries.push_back(
      media_entry(item_kind::photo, "Pic", "p.jpg", "p.jpg"));
  mixed.entries.push_back(
      media_entry(item_kind::video, "Clip", "c.mp4", "c.mp4"));
  const xmb_column by_format = build_section_column(game, mixed, "format");
  check("By Format groups games as PS3 and media as Music/Photo/Video",
        titles(by_format.items) ==
            std::vector<std::string>{"Music", "Photo", "PS3", "Video"});
  const xmb_item* ps3 = find_item(by_format.items, "PS3");
  const xmb_item* music_folder = find_item(by_format.items, "Music");
  check("By Format folder children keep their kinds and folder type",
        ps3 && ps3->icon.folder == item_kind::game &&
            ps3->children.size() == 1 &&
            ps3->children[0].kind == xmb_item_kind::game &&
            ps3->children[0].title == "Some Game" &&
            music_folder && music_folder->children.size() == 1 &&
            music_folder->children[0].kind == xmb_item_kind::music);
}

void test_section_items() {
  section_spec photo;
  photo.id = "p";
  photo.type = "photo";
  section_inputs inputs;
  content_item pic = media_entry(item_kind::photo, "Holiday.JPG",
                                 "pics/holiday.jpg", "holiday.jpg");
  inputs.entries.push_back(pic);
  const xmb_column photo_col = build_section_column(photo, inputs, "all");
  check("photo title drops the extension; icon is the picture itself",
        photo_col.items.size() == 1 &&
            photo_col.items[0].kind == xmb_item_kind::photo &&
            photo_col.items[0].title == "Holiday" &&
            photo_col.items[0].sub == "JPG" &&
            photo_col.items[0].icon.type == icon_ref::kind::art &&
            photo_col.items[0].icon.path == "pics/holiday.jpg" &&
            photo_col.items[0].icon.full == "pics/holiday.jpg");

  section_spec music;
  music.id = "m";
  music.type = "music";
  section_inputs music_inputs;
  music_inputs.entries.push_back(media_entry(
      item_kind::music, "Track 01.MP3", "t.mp3", "track.mp3"));
  const xmb_column music_col =
      build_section_column(music, music_inputs, "all");
  check("music title keeps its extension, default icon and MP3 sub",
        music_col.items.size() == 1 &&
            music_col.items[0].kind == xmb_item_kind::music &&
            music_col.items[0].title == "Track 01.MP3" &&
            music_col.items[0].sub == "MP3" &&
            music_col.items[0].pre.empty() &&
            music_col.items[0].icon.type == icon_ref::kind::sys &&
            music_col.items[0].icon.path == "icon_music_default.png");

  section_spec video;
  video.id = "v";
  video.type = "video";
  section_inputs video_inputs;
  video_inputs.entries.push_back(
      media_entry(item_kind::video, "Clip.MP4", "c.mp4", "clip.mp4"));
  const xmb_column video_col =
      build_section_column(video, video_inputs, "all");
  check("video uses the default video icon and has no sub line yet",
        video_col.items.size() == 1 &&
            video_col.items[0].kind == xmb_item_kind::video &&
            video_col.items[0].title == "Clip" &&
            video_col.items[0].sub.empty() &&
            video_col.items[0].icon.type == icon_ref::kind::sys &&
            video_col.items[0].icon.path == "icon_default_h.png");

  section_inputs meta_inputs;
  content_item meta = media_entry(item_kind::photo, "Plain title",
                                  "p.jpg", "p.jpg");
  meta.assets.icon = "folder_icon.png";
  meta.assets.preview = "anim.gif";
  meta.assets.background = "bg.jpg";
  meta.assets.music = "theme.mp3";
  meta_inputs.entries.push_back(meta);
  const xmb_column meta_col =
      build_section_column(photo, meta_inputs, "all");
  check("folder meta overrides the icon and adds preview/background/music",
        meta_col.items.size() == 1 &&
            meta_col.items[0].title == "Plain title" &&
            meta_col.items[0].sub == "JPG" &&
            meta_col.items[0].icon.type == icon_ref::kind::art &&
            meta_col.items[0].icon.path == "folder_icon.png" &&
            meta_col.items[0].icon.preview == "anim.gif" &&
            meta_col.items[0].icon.full == "p.jpg" &&
            meta_col.items[0].background == "bg.jpg" &&
            meta_col.items[0].music == "theme.mp3");

  section_inputs icon_only_inputs;
  content_item icon_only = media_entry(item_kind::photo, "Icon only",
                                       "p.jpg", "p.jpg");
  icon_only.assets.icon = "folder_icon.png";
  icon_only_inputs.entries.push_back(icon_only);
  const xmb_column icon_only_col =
      build_section_column(photo, icon_only_inputs, "all");
  check("folder icon alone does not add background/music/preview",
        icon_only_col.items.size() == 1 &&
            icon_only_col.items[0].icon.path == "folder_icon.png" &&
            icon_only_col.items[0].icon.preview.empty() &&
            icon_only_col.items[0].background.empty() &&
            icon_only_col.items[0].music.empty());

  section_inputs music_meta_inputs;
  content_item music_meta =
      media_entry(item_kind::music, "Short.mp3", "t.mp3", "track.mp3");
  music_meta.assets.icon = "cover.png";
  music_meta_inputs.entries.push_back(music_meta);
  const xmb_column music_meta_col =
      build_section_column(music, music_meta_inputs, "all");
  check("music folder meta title keeps its extension",
        music_meta_col.items.size() == 1 &&
            music_meta_col.items[0].title == "Short.mp3" &&
            music_meta_col.items[0].icon.type == icon_ref::kind::art &&
            music_meta_col.items[0].icon.path == "cover.png");
}

void test_section_game_items() {
  section_spec game;
  game.id = "g";
  game.type = "game";
  section_inputs inputs;
  content_item entry = game_entry("Game 1.MP4", "", "gameicon.png",
                                  "preview.gif");
  entry.assets.background = "gbg.jpg";
  entry.assets.music = "gmusic.mp3";
  inputs.entries.push_back(entry);
  const xmb_column game_col = build_section_column(game, inputs, "all");
  check("game item carries title (no ext), icon, preview, background and music",
        game_col.items.size() == 1 &&
            game_col.items[0].kind == xmb_item_kind::game &&
            game_col.items[0].title == "Game 1" && game_col.items[0].sub.empty() &&
            game_col.items[0].icon.type == icon_ref::kind::art &&
            game_col.items[0].icon.path == "gameicon.png" &&
            game_col.items[0].icon.preview == "preview.gif" &&
            !game_col.items[0].icon.no_icon &&
            game_col.items[0].background == "gbg.jpg" &&
            game_col.items[0].music == "gmusic.mp3" &&
            game_col.items[0].section_item &&
            !game_col.items[0].app_mode);

  section_inputs no_art_inputs;
  no_art_inputs.entries.push_back(game_entry("No Art"));
  const xmb_column no_art = build_section_column(game, no_art_inputs, "all");
  check("loose game without art gets the default game icon with no_icon",
        no_art.items.size() == 1 &&
            no_art.items[0].icon.type == icon_ref::kind::art &&
            no_art.items[0].icon.path ==
                "./assets/icons/system/default_game.png" &&
            no_art.items[0].icon.no_icon);

  section_spec music = game;
  music.id = "gm";
  music.type = "music";
  const xmb_column music_game_col =
      build_section_column(music, no_art_inputs, "all");
  check("game in a non-game section starts in app mode",
        music_game_col.items.size() == 1 &&
            music_game_col.items[0].app_mode &&
            music_game_col.items[0].section_item);

  section_inputs grouped_inputs;
  grouped_inputs.entries.push_back(game_entry("In Folder", "Folder"));
  const xmb_column grouped =
      build_section_column(game, grouped_inputs, "album");
  check("game without art inside a folder gets no default icon",
        grouped.items.size() == 1 &&
            grouped.items[0].kind == xmb_item_kind::drill &&
            grouped.items[0].icon.folder == item_kind::game &&
            grouped.items[0].icon.folder_art.empty() &&
            grouped.items[0].children.size() == 1 &&
            grouped.items[0].children[0].kind == xmb_item_kind::game &&
            grouped.items[0].children[0].icon.path.empty() &&
            !grouped.items[0].children[0].icon.no_icon);

  section_inputs version_inputs;
  version_inputs.entries.push_back(game_entry("Version 1.5"));
  const xmb_column version_col =
      build_section_column(game, version_inputs, "all");
  check("game title keeps non-extension dots (Version 1.5)",
        version_col.items.size() == 1 &&
            version_col.items[0].title == "Version 1.5");
}

// ------------------------------------------------------------- placement

void test_apply_sections() {
  base_columns_options options;
  options.media_categories = true;
  const std::vector<xmb_column> base = build_base_columns(options);

  auto ids = [](const std::vector<xmb_column>& columns) {
    std::vector<std::string> out;
    for (const xmb_column& column : columns) out.push_back(column.id);
    return out;
  };
  const std::vector<std::string> base_ids = ids(base);

  check("no sections leaves the base columns unchanged",
        ids(apply_sections(base, {})) == base_ids);

  const std::vector<xmb_column> after_settings =
      apply_sections(base, {{"settings", dummy_section("a")}});
  check("section after settings sits right after it",
        after_settings.size() == base.size() + 1 &&
            after_settings[1].id == "settings" &&
            after_settings[2].id == "sec:a" &&
            after_settings[3].id == "photo");

  const std::vector<xmb_column> first =
      apply_sections(base, {{"^", dummy_section("a")}});
  check("section after ^ is first of all",
        first.size() == base.size() + 1 && first[0].id == "sec:a" &&
            first[1].id == "users");
  const std::vector<xmb_column> first_two =
      apply_sections(base, {{"^", dummy_section("a")},
                            {"^", dummy_section("b")}});
  check("second ^ section lands before the first one",
        first_two.size() == base.size() + 2 &&
            first_two[0].id == "sec:b" && first_two[1].id == "sec:a" &&
            first_two[2].id == "users");

  const std::vector<xmb_column> after_users =
      apply_sections(base, {{"", dummy_section("a")}});
  check("section with no anchor sits right after users",
        after_users.size() == base.size() + 1 &&
            after_users[0].id == "users" &&
            after_users[1].id == "sec:a" &&
            after_users[2].id == "settings");

  const std::vector<xmb_column> chained =
      apply_sections(base, {{"sec:b", dummy_section("a")},
                            {"settings", dummy_section("b")}});
  check("section anchored on another section resolves after it",
        chained.size() == base.size() + 2 &&
            chained[2].id == "sec:b" && chained[3].id == "sec:a" &&
            chained[4].id == "photo");

  const std::vector<xmb_column> unknown =
      apply_sections(base, {{"missing", dummy_section("x")},
                            {"settings", dummy_section("y")}});
  check("section with an unknown anchor is appended after the rest",
        unknown.size() == base.size() + 2 &&
            unknown[2].id == "sec:y" &&
            unknown.back().id == "sec:x" &&
            unknown.front().id == "users");

  const std::vector<xmb_column> cycle =
      apply_sections(base, {{"sec:b", dummy_section("a")},
                            {"sec:a", dummy_section("b")}});
  check("anchors that never resolve are appended in their original order",
        cycle.size() == base.size() + 2 &&
            cycle[cycle.size() - 2].id == "sec:a" &&
            cycle.back().id == "sec:b");

  const std::vector<xmb_column> custom_order =
      apply_sections(base, {{"users", dummy_section("u")},
                            {"sec:u", dummy_section("v")},
                            {"video", dummy_section("w")}});
  check("several sections keep their relative placement",
        ids(custom_order) ==
            std::vector<std::string>{"users", "sec:u", "sec:v", "settings",
                                     "photo", "music", "video", "sec:w",
                                     "tvvideo", "game", "network", "psn",
                                     "friends"});
}

}  // namespace

int main() {
  test_helpers();
  test_base_columns();
  test_section_helpers();
  test_section_column_basics();
  test_section_subsections();
  test_section_filtering();
  test_album_order();
  test_sort_modes();
  test_section_items();
  test_section_game_items();
  test_apply_sections();

  if (g_failures != 0) {
    std::cerr << g_failures << " check(s) failed\n";
    return 1;
  }
  return 0;
}
