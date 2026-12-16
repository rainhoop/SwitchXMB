// Unit tests for the MaXMB content model (switch/src/maxmb/content.cpp).
//
// Usage: maxmb_content_tests <scratch-dir>
// Every fixture is created under <scratch-dir>; existing fixture folders are
// removed first. Output is one "PASS  <label>" / "FAIL  <label>" line per
// check (mapped by switch/tools/run_tests.sh); details go to stderr and the
// exit code is non-zero when any check failed.

#include "maxmb/content.hpp"

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace {

namespace fs = std::filesystem;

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

void write_file(const fs::path& path, std::string_view data) {
  std::error_code ec;
  fs::create_directories(path.parent_path(), ec);
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out.write(data.data(), static_cast<std::streamsize>(data.size()));
}

std::string read_file(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// Snapshot of a fixture tree: relative generic path -> file bytes / "<dir>".
std::map<std::string, std::string> snapshot(const fs::path& root) {
  std::map<std::string, std::string> state;
  std::error_code ec;
  if (!fs::exists(root, ec)) return state;
  for (fs::recursive_directory_iterator it(root, ec), end;
       !ec && it != end; it.increment(ec)) {
    const std::string rel = fs::relative(it->path(), root).generic_string();
    if (it->is_directory(ec)) {
      state[rel] = "<dir>";
    } else if (it->is_regular_file(ec)) {
      state[rel] = read_file(it->path());
    }
  }
  return state;
}

bool ends_with(std::string_view text, std::string_view suffix) {
  return text.size() >= suffix.size() &&
         text.substr(text.size() - suffix.size()) == suffix;
}

const maxmb::content_item* find_item(const std::vector<maxmb::content_item>& items,
                                     std::string_view title) {
  for (const maxmb::content_item& item : items) {
    if (item.title == title) return &item;
  }
  return nullptr;
}

const maxmb::content_item* find_item_by_file(const std::vector<maxmb::content_item>& items,
                                             std::string_view suffix) {
  for (const maxmb::content_item& item : items) {
    if (ends_with(item.file, suffix)) return &item;
  }
  return nullptr;
}

// "kind:title:group" joined with commas — compact order/identity fingerprint.
std::string summary_of(const std::vector<maxmb::content_item>& items) {
  std::string out;
  for (const maxmb::content_item& item : items) {
    if (!out.empty()) out += ',';
    out += maxmb::item_kind_name(item.kind);
    out += ':';
    out += item.title;
    out += ':';
    out += item.group;
  }
  return out;
}

// --- 1. items need their own folder -----------------------------------------
void test_items_need_their_own_folder(const fs::path& scratch) {
  const fs::path root = scratch / "items";
  std::error_code ec;
  fs::remove_all(root, ec);
  for (const char* dir : {"Song", "Clip", "My Game", "Trips/Beach", "Trips/Hill"}) {
    fs::create_directories(root / dir, ec);
  }
  write_file(root / "loose.mp3", "x");
  write_file(root / "Song" / "song.mp3", "x");
  write_file(root / "Song" / "icon.png", "x");
  write_file(root / "Clip" / "clip.mp4", "x");
  write_file(root / "Clip" / "item.json", R"({"title":"My Clip"})");
  write_file(root / "Clip" / "preview.gif", "x");
  write_file(root / "My Game" / "Game.exe", "x");
  write_file(root / "My Game" / "game.json", R"({"title":"My Game"})");
  write_file(root / "Trips" / "Beach" / "a.jpg", "x");
  write_file(root / "Trips" / "Hill" / "b.jpg", "x");

  const std::vector<maxmb::content_item> items = maxmb::scan_content_folder(root.string());
  const std::string summary = summary_of(items);
  check("content: items need their own folder (loose root media gets wrapped too)",
        items.size() == 6 &&
            summary == "video:My Clip:,game:My Game:,music:song:,photo:a:Trips,photo:b:Trips,music:loose:",
        summary);

  const maxmb::content_item* song = find_item(items, "song");
  const std::string song_json = read_file(root / "Song" / "item.json");
  check("content: missing item.json made with title + file, icon asset found",
        song != nullptr && song->kind == maxmb::item_kind::music &&
            !song->item_json_found && song->item_json_written &&
            song->file_name == "song.mp3" &&
            ends_with(song->file, "/Song/song.mp3") &&
            ends_with(song->assets.icon, "/Song/icon.png") &&
            song_json == "{\n  \"title\": \"song\",\n  \"file\": \"song.mp3\"\n}",
        song == nullptr ? "song item missing" : song_json);

  const maxmb::content_item* clip = find_item(items, "My Clip");
  const std::string clip_json = read_file(root / "Clip" / "item.json");
  check("content: existing title kept, missing file key appended, preview found",
        clip != nullptr && clip->kind == maxmb::item_kind::video &&
            clip->item_json_found && clip->item_json_written &&
            ends_with(clip->file, "/Clip/clip.mp4") &&
            ends_with(clip->assets.preview, "/Clip/preview.gif") &&
            clip_json == "{\n  \"title\": \"My Clip\",\n  \"file\": \"clip.mp4\"\n}",
        clip == nullptr ? "clip item missing" : clip_json);

  const maxmb::content_item* loose = find_item(items, "loose");
  check("content: loose root file wrapped into its own folder with item.json",
        loose != nullptr && loose->group.empty() &&
            ends_with(loose->file, "/loose/loose.mp3") &&
            fs::is_regular_file(root / "loose" / "item.json") &&
            !fs::exists(root / "loose.mp3"),
        loose == nullptr ? "loose item missing" : loose->folder);
}

// --- 2. wrap_loose ----------------------------------------------------------
void test_wrap_loose(const fs::path& scratch) {
  const fs::path root = scratch / "wrap";
  std::error_code ec;
  fs::remove_all(root, ec);
  fs::create_directories(root / "clip", ec);
  fs::create_directories(root / "track", ec);
  fs::create_directories(root / "track (2)", ec);
  write_file(root / "clip.mp4", "clip-bytes");
  write_file(root / "track.mp3", "track-bytes");
  write_file(root / "bad:name?.mp3", "bad-bytes");
  write_file(root / "notes.txt", "keep-me");
  write_file(root / ".mp3", "dotfile");
  write_file(root / "song.exe", "program");

  const std::vector<maxmb::content_item> items = maxmb::scan_content_folder(root.string());
  const std::string summary = summary_of(items);
  check("content: loose media wrapped into safe folder names, collisions numbered",
        items.size() == 3 &&
            summary == "music:bad:name?:,video:clip:,music:track:" &&
            ends_with(items[0].folder, "/bad_name_") &&
            ends_with(items[1].folder, "/clip (2)") &&
            ends_with(items[2].folder, "/track (3)"),
        summary);

  const std::string bad_stem = "bad:name?";
  const bool moved_ok =
      !fs::exists(root / "clip.mp4") && fs::is_regular_file(root / "clip (2)" / "clip.mp4") &&
      read_file(root / "clip (2)" / "clip.mp4") == "clip-bytes" &&
      fs::is_regular_file(root / "clip (2)" / "item.json") &&
      fs::is_regular_file(root / "track (3)" / "track.mp3") &&
      fs::is_regular_file(root / "track (3)" / "item.json") &&
      fs::is_regular_file(root / "bad_name_" / "bad:name?.mp3") &&
      read_file(root / "bad_name_" / "item.json") ==
          "{\n  \"title\": \"" + bad_stem + "\",\n  \"file\": \"bad:name?.mp3\"\n}";
  check("content: wrapped files and item.json live in their new folders", moved_ok);

  check("content: non-media and dotfiles untouched, empty existing folders kept",
        read_file(root / "notes.txt") == "keep-me" &&
            fs::is_regular_file(root / ".mp3") &&
            fs::is_regular_file(root / "song.exe") && !fs::exists(root / "song") &&
            fs::is_empty(root / "clip") && fs::is_empty(root / "track") &&
            fs::is_empty(root / "track (2)"));
}

// --- 3. albums --------------------------------------------------------------
void test_album(const fs::path& scratch) {
  const fs::path root = scratch / "album";
  std::error_code ec;
  fs::remove_all(root, ec);
  write_file(root / "Novels" / "a.pdf", "a");
  write_file(root / "Novels" / "b.cbz", "b");
  write_file(root / "One" / "c.pdf", "c");

  const std::vector<maxmb::content_item> items = maxmb::scan_content_folder(root.string());
  const std::string summary = summary_of(items);
  check("content: album of loose documents is walked as a named group",
        items.size() == 3 &&
            summary == "photo:a:Novels,photo:b:Novels,photo:c:",
        summary);
  check("content: album files moved into own folders; single-file folder untouched",
        fs::is_regular_file(root / "Novels" / "a" / "a.pdf") &&
            fs::is_regular_file(root / "Novels" / "b" / "b.cbz") &&
            fs::is_regular_file(root / "Novels" / "a" / "item.json") &&
            fs::is_regular_file(root / "Novels" / "b" / "item.json") &&
            fs::is_regular_file(root / "One" / "c.pdf") &&
            fs::is_regular_file(root / "One" / "item.json") &&
            !fs::exists(root / "One" / "c"));
}

// --- 4. explicit item.json file and main-file priority ----------------------
void test_item_main_priority(const fs::path& scratch) {
  const fs::path root = scratch / "order";
  std::error_code ec;
  fs::remove_all(root, ec);
  // A: item.json "file" picks the song even though a video is present.
  write_file(root / "A" / "z.mp4", "x");
  write_file(root / "A" / "a.mp3", "x");
  write_file(root / "A" / "b.jpg", "x");
  write_file(root / "A" / "item.json", R"({"file":"a.mp3"})");
  // B: "file" names a missing file -> falls back; existing keys are not changed.
  write_file(root / "B" / "z.mp4", "x");
  write_file(root / "B" / "a.mp3", "x");
  write_file(root / "B" / "b.jpg", "x");
  write_file(root / "B" / "item.json", R"({"file":"missing.mp4","title":"Keep"})");
  // C: empty item.json object -> video beats music and photo even when sorted later.
  write_file(root / "C" / "z.mp4", "x");
  write_file(root / "C" / "a.mp3", "x");
  write_file(root / "C" / "b.jpg", "x");
  write_file(root / "C" / "item.json", "{}");
  // D: music beats photo.
  write_file(root / "D" / "p.jpg", "x");
  write_file(root / "D" / "q.mp3", "x");
  write_file(root / "D" / "item.json", "{}");
  // E: two photos: the first sorted file wins.
  write_file(root / "E" / "e.jpg", "x");
  write_file(root / "E" / "m.pdf", "x");
  write_file(root / "E" / "item.json", "{}");
  // F: two songs: the first sorted file wins.
  write_file(root / "F" / "x.mp3", "x");
  write_file(root / "F" / "y.wav", "x");
  write_file(root / "F" / "item.json", "{}");

  const std::vector<maxmb::content_item> items = maxmb::scan_content_folder(root.string());
  const std::string summary = summary_of(items);
  check("content: main file priority (explicit file, video > music > photo, sorted first)",
        items.size() == 6 &&
            summary == "music:a:,video:Keep:,video:z:,music:q:,photo:e:,music:x:",
        summary);

  const maxmb::content_item* a = find_item(items, "a");
  check("content: item.json file overrides kind priority",
        a != nullptr && a->kind == maxmb::item_kind::music &&
            ends_with(a->file, "/A/a.mp3") && a->item_json_found &&
            a->item_json_written &&
            read_file(root / "A" / "item.json") ==
                "{\n  \"file\": \"a.mp3\",\n  \"title\": \"a\"\n}",
        a == nullptr ? "item a missing" : read_file(root / "A" / "item.json"));

  const maxmb::content_item* keep = find_item(items, "Keep");
  check("content: missing item.json file falls back; present keys kept as-is",
        keep != nullptr && ends_with(keep->file, "/B/z.mp4") &&
            keep->item_json_found && !keep->item_json_written &&
            read_file(root / "B" / "item.json") ==
                R"({"file":"missing.mp4","title":"Keep"})",
        keep == nullptr ? "item Keep missing" : std::to_string(keep->file.size()));

  const maxmb::content_item* z = find_item(items, "z");
  check("content: generated default item.json names the chosen main file",
        z != nullptr && ends_with(z->file, "/C/z.mp4") && z->item_json_written &&
            read_file(root / "C" / "item.json") ==
                "{\n  \"title\": \"z\",\n  \"file\": \"z.mp4\"\n}");

  const maxmb::content_item* e = find_item(items, "e");
  const maxmb::content_item* x = find_item(items, "x");
  check("content: same-kind ties resolved by sorted file order",
        e != nullptr && ends_with(e->file, "/E/e.jpg") &&
            x != nullptr && ends_with(x->file, "/F/x.mp3"));
}

// --- 5. assets and asset-stem skipping --------------------------------------
void test_assets(const fs::path& scratch) {
  const fs::path root = scratch / "assets";
  std::error_code ec;
  fs::remove_all(root, ec);
  // A: all four assets present; asset files are never the main file.
  write_file(root / "A" / "icon.png", "x");
  write_file(root / "A" / "icon0.jpg", "x");
  write_file(root / "A" / "music.flac", "x");
  write_file(root / "A" / "preview.mp4", "x");
  write_file(root / "A" / "background.webp", "x");
  write_file(root / "A" / "pic1.png", "x");
  write_file(root / "A" / "z.mp3", "x");
  write_file(root / "A" / "a.jpg", "x");
  write_file(root / "A" / "item.json", "{}");
  // B: uppercase asset stems / extensions use the icon0 / pic1 fallbacks.
  write_file(root / "B" / "ICON0.JPG", "x");
  write_file(root / "B" / "Music.FLAC", "x");
  write_file(root / "B" / "PIC1.PNG", "x");
  write_file(root / "B" / "Preview.GIF", "x");
  write_file(root / "B" / "song.MP3", "x");
  // C: asset lookup goes by sorted file order; background beats pic1.
  write_file(root / "C" / "icon.gif", "x");
  write_file(root / "C" / "icon.jpg", "x");
  write_file(root / "C" / "background.jpg", "x");
  write_file(root / "C" / "pic1.png", "x");
  write_file(root / "C" / "preview.gif", "x");
  write_file(root / "C" / "preview.mp4", "x");
  write_file(root / "C" / "music.mp3", "x");
  write_file(root / "C" / "music.flac", "x");
  write_file(root / "C" / "x.jpg", "x");

  const std::vector<maxmb::content_item> items = maxmb::scan_content_folder(root.string());
  check("content: asset files skipped when choosing the main file",
        summary_of(items) == "music:z:,music:song:,photo:x:",
        summary_of(items));

  const maxmb::content_item* a = find_item(items, "z");
  check("content: icon / preview / background / music assets resolved",
        a != nullptr &&
            ends_with(a->assets.icon, "/A/icon.png") &&
            ends_with(a->assets.preview, "/A/preview.mp4") &&
            ends_with(a->assets.background, "/A/background.webp") &&
            ends_with(a->assets.music, "/A/music.flac"),
        a == nullptr ? "item z missing" : a->assets.icon + "|" + a->assets.preview + "|" +
            a->assets.background + "|" + a->assets.music);

  const maxmb::content_item* b = find_item(items, "song");
  check("content: uppercase asset stems / extensions; icon0 and pic1 fallbacks",
        b != nullptr &&
            ends_with(b->assets.icon, "/B/ICON0.JPG") &&
            ends_with(b->assets.preview, "/B/Preview.GIF") &&
            ends_with(b->assets.background, "/B/PIC1.PNG") &&
            ends_with(b->assets.music, "/B/Music.FLAC"),
        b == nullptr ? "item song missing" : b->assets.icon + "|" + b->assets.preview + "|" +
            b->assets.background + "|" + b->assets.music);

  const maxmb::content_item* c = find_item(items, "x");
  check("content: asset lookup picks the sorted-first match, background before pic1",
        c != nullptr &&
            ends_with(c->assets.icon, "/C/icon.gif") &&
            ends_with(c->assets.preview, "/C/preview.gif") &&
            ends_with(c->assets.background, "/C/background.jpg") &&
            ends_with(c->assets.music, "/C/music.flac"),
        c == nullptr ? "item x missing" : c->assets.icon + "|" + c->assets.preview + "|" +
            c->assets.background + "|" + c->assets.music);
}

// --- 6. item.json title handling and unknown members ------------------------
void test_item_json_text(const fs::path& scratch) {
  const fs::path root = scratch / "json";
  std::error_code ec;
  fs::remove_all(root, ec);
  // A: title trim, \t and \u escape, object intact -> not rewritten.
  write_file(root / "A" / "clip.mp4", "x");
  write_file(root / "A" / "item.json",
             R"({"title":"  Fancy\tTitle \u263a  ","custom":[1, {"a":"b"}], "flag":true, "nil":null, "num":-1.5e3, "file":"clip.mp4"})");
  // B: rewrite keeps unknown members raw and keeps the existing title token.
  write_file(root / "B" / "song.mp3", "x");
  write_file(root / "B" / "item.json",
             R"({"title":"Song \"One\"","custom":{"keep":[1, 2, 3]},"flag":true})");
  // C: surrogate pair escape.
  write_file(root / "C" / "v.mp4", "x");
  write_file(root / "C" / "item.json", R"({"title":"\u0041\ud83d\ude00","file":"v.mp4"})");
  // D: whitespace-only title -> display falls back to the file stem.
  write_file(root / "D" / "d.jpg", "x");
  write_file(root / "D" / "item.json", R"({"title":"   ","file":"d.jpg"})");
  // E: non-string title -> display falls back to the file stem, key kept.
  write_file(root / "E" / "e.jpg", "x");
  write_file(root / "E" / "item.json", R"({"title":123,"file":"e.jpg"})");
  // F: only "file" present -> title appended after the existing member.
  write_file(root / "F" / "f.jpg", "x");
  write_file(root / "F" / "item.json", R"({"file":"f.jpg"})");

  const std::string a_before = read_file(root / "A" / "item.json");
  const std::vector<maxmb::content_item> items = maxmb::scan_content_folder(root.string());
  check("content: six item.json title cases scanned",
        items.size() == 6 &&
            summary_of(items) ==
                "video:Fancy\tTitle \xe2\x98\xba:,music:Song \"One\":,video:A\xf0\x9f\x98\x80:,photo:d:,photo:e:,photo:f:",
        summary_of(items));

  const maxmb::content_item* a = find_item(items, "Fancy\tTitle \xe2\x98\xba");
  check("content: title trimmed and \\u-escaped; complete item.json untouched",
        a != nullptr && a->item_json_found && !a->item_json_written &&
            read_file(root / "A" / "item.json") == a_before);

  const maxmb::content_item* b = find_item(items, "Song \"One\"");
  const std::string b_expected =
      "{\n"
      "  \"title\": \"Song \\\"One\\\"\",\n"
      "  \"custom\": {\"keep\":[1, 2, 3]},\n"
      "  \"flag\": true,\n"
      "  \"file\": \"song.mp3\"\n"
      "}";
  check("content: rewrite preserves unknown members raw and appends missing file",
        b != nullptr && b->item_json_found && b->item_json_written &&
            read_file(root / "B" / "item.json") == b_expected,
        read_file(root / "B" / "item.json"));

  const maxmb::content_item* c = find_item(items, "A\xf0\x9f\x98\x80");
  check("content: \\u surrogate pair decoded, complete item.json untouched",
        c != nullptr && c->item_json_found && !c->item_json_written);

  const maxmb::content_item* d = find_item(items, "d");
  const maxmb::content_item* e = find_item(items, "e");
  check("content: blank / non-string title falls back to stem, no rewrite",
        d != nullptr && !d->item_json_written && e != nullptr &&
            e->item_json_found && !e->item_json_written);

  const maxmb::content_item* f = find_item(items, "f");
  check("content: missing title appended after existing members",
        f != nullptr && f->item_json_written &&
            read_file(root / "F" / "item.json") ==
                "{\n  \"file\": \"f.jpg\",\n  \"title\": \"f\"\n}",
        read_file(root / "F" / "item.json"));
}

// --- 7. game folders --------------------------------------------------------
void test_games(const fs::path& scratch) {
  const fs::path root = scratch / "games";
  std::error_code ec;
  fs::remove_all(root, ec);
  write_file(root / "G1" / "game.json", R"({"title":"  My Game  "})");
  write_file(root / "G1" / "icon.png", "x");
  write_file(root / "G1" / "background.jpg", "x");
  write_file(root / "G1" / "preview.mp4", "x");
  write_file(root / "G1" / "music.mp3", "x");
  write_file(root / "G1" / "extra.mp4", "x");
  write_file(root / "G2" / "game.json", R"({"title":"Old"})");
  write_file(root / "G2" / "program.json", R"({"title":"Tool"})");
  write_file(root / "G2" / "tool.exe", "x");
  write_file(root / "G3" / "info.txt", "legacy");
  write_file(root / "G3" / "icon.jpg", "x");
  write_file(root / "G4" / "game.json", "{broken");
  write_file(root / "G5" / "new.exe", "x");

  const std::vector<maxmb::content_item> items = maxmb::scan_content_folder(root.string());
  check("content: game folders detected by game.json / program.json / info.txt",
        items.size() == 4 &&
            summary_of(items) == "game:My Game:,game:Tool:,game:G3:,game:G4:",
        summary_of(items));

  const maxmb::content_item* g1 = find_item(items, "My Game");
  check("content: game title trimmed, assets found, no main file, metadata untouched",
        g1 != nullptr && g1->file.empty() && g1->file_name.empty() &&
            ends_with(g1->folder, "/G1") && g1->group.empty() &&
            ends_with(g1->assets.icon, "/G1/icon.png") &&
            ends_with(g1->assets.background, "/G1/background.jpg") &&
            ends_with(g1->assets.preview, "/G1/preview.mp4") &&
            ends_with(g1->assets.music, "/G1/music.mp3") &&
            read_file(root / "G1" / "game.json") == R"({"title":"  My Game  "})" &&
            !fs::exists(root / "G1" / "program.json"));

  const maxmb::content_item* g2 = find_item(items, "Tool");
  check("content: program.json wins over game.json for a program folder",
        g2 != nullptr && ends_with(g2->folder, "/G2"));

  const maxmb::content_item* g3 = find_item(items, "G3");
  const maxmb::content_item* g4 = find_item(items, "G4");
  check("content: info.txt-only and malformed game.json fall back to folder name",
        g3 != nullptr && ends_with(g3->assets.icon, "/G3/icon.jpg") &&
            g4 != nullptr && ends_with(g4->folder, "/G4"));

  check("content: program-only folder without launch detection is not listed",
        find_item(items, "G5") == nullptr && !fs::exists(root / "G5" / "item.json") &&
            !fs::exists(root / "G5" / "program.json"));
}

// --- 8. malformed / non-object item.json ------------------------------------
void test_malformed_item_json(const fs::path& scratch) {
  const fs::path root = scratch / "malformed";
  std::error_code ec;
  fs::remove_all(root, ec);
  write_file(root / "A" / "x.mp4", "x");
  write_file(root / "A" / "item.json", "{broken");
  write_file(root / "B" / "y.jpg", "x");
  write_file(root / "B" / "item.json", "[1,2,3]");
  write_file(root / "C" / "a.jpg", "x");
  write_file(root / "C" / "b.jpg", "x");
  write_file(root / "C" / "item.json", "{broken");

  const std::vector<maxmb::content_item> items = maxmb::scan_content_folder(root.string());
  check("content: malformed item.json replaced, valid non-object replaced, broken album json ignored",
        items.size() == 4 &&
            summary_of(items) == "video:x:,photo:y:,photo:a:C,photo:b:C",
        summary_of(items));

  const maxmb::content_item* a = find_item(items, "x");
  check("content: malformed item.json rewritten to title + file",
        a != nullptr && !a->item_json_found && a->item_json_written &&
            read_file(root / "A" / "item.json") ==
                "{\n  \"title\": \"x\",\n  \"file\": \"x.mp4\"\n}",
        read_file(root / "A" / "item.json"));

  const maxmb::content_item* b = find_item(items, "y");
  check("content: non-object item.json treated as missing object and rewritten",
        b != nullptr && !b->item_json_found && b->item_json_written &&
            read_file(root / "B" / "item.json") ==
                "{\n  \"title\": \"y\",\n  \"file\": \"y.jpg\"\n}",
        read_file(root / "B" / "item.json"));

  check("content: broken item.json in a two-file album triggers wrapping; album json untouched",
        read_file(root / "C" / "item.json") == "{broken" &&
            fs::is_regular_file(root / "C" / "a" / "a.jpg") &&
            fs::is_regular_file(root / "C" / "b" / "b.jpg") &&
            read_file(root / "C" / "a" / "item.json") ==
                "{\n  \"title\": \"a\",\n  \"file\": \"a.jpg\"\n}");
}

// --- 9. strictly read-only options ------------------------------------------
void test_read_only(const fs::path& scratch) {
  const fs::path root = scratch / "readonly";
  std::error_code ec;
  fs::remove_all(root, ec);
  write_file(root / "loose.mp4", "x");
  write_file(root / "Song" / "song.mp3", "x");
  write_file(root / "Album" / "a.pdf", "x");
  write_file(root / "Album" / "b.jpg", "x");
  write_file(root / "Album" / "Sub" / "c.png", "x");
  const std::map<std::string, std::string> before = snapshot(root);

  maxmb::scan_options options;
  options.wrap_loose = false;
  options.write_item_json = false;
  const std::vector<maxmb::content_item> items =
      maxmb::scan_content_folder(root.string(), options);
  const std::map<std::string, std::string> after = snapshot(root);

  check("content: read-only scan leaves every file and folder untouched",
        before == after);
  const std::string summary = summary_of(items);
  check("content: read-only scan still lists loose root and album media",
        items.size() == 5 &&
            summary == "video:loose:,photo:a:Album,photo:b:Album,photo:c:Album,music:song:",
        summary);

  const maxmb::content_item* loose = find_item(items, "loose");
  const maxmb::content_item* a = find_item(items, "a");
  const maxmb::content_item* song = find_item(items, "song");
  check("content: virtual loose item points at its real file and carries no assets/item.json",
        loose != nullptr && loose->kind == maxmb::item_kind::video &&
            loose->folder == root.string() &&
            loose->file == (root / "loose.mp4").string() &&
            loose->file_name == "loose.mp4" && loose->group.empty() &&
            !loose->item_json_found && !loose->item_json_written &&
            loose->assets.icon.empty() && loose->assets.preview.empty() &&
            loose->assets.background.empty() && loose->assets.music.empty());
  check("content: album loose item is virtual, real item folder item is not marked written",
        a != nullptr && a->folder == (root / "Album").string() &&
            a->group == "Album" && !a->item_json_written && !a->item_json_found &&
            song != nullptr && ends_with(song->file, "/Song/song.mp3") &&
            !song->item_json_found && !song->item_json_written &&
            !fs::exists(root / "Song" / "item.json") &&
            !fs::exists(root / "Album" / "a") && !fs::exists(root / "loose"));
}

// --- 10. extension tables ----------------------------------------------------
void test_extensions(const fs::path& scratch) {
  const fs::path root = scratch / "ext";
  std::error_code ec;
  fs::remove_all(root, ec);
  write_file(root / "PhotoSvg" / "x.svg", "x");
  write_file(root / "PhotoApng" / "x.apng", "x");
  write_file(root / "DocCbz" / "x.cbz", "x");
  write_file(root / "DocPdf" / "x.pdf", "x");
  write_file(root / "MusicOpus" / "x.opus", "x");
  write_file(root / "MusicDsf" / "x.dsf", "x");
  write_file(root / "VideoM2ts" / "x.m2ts", "x");
  write_file(root / "VideoY4m" / "x.y4m", "x");
  write_file(root / "CaseExt" / "X.MP4", "x");
  write_file(root / "Ignored" / "notes.txt", "x");
  write_file(root / "Ignored" / "readme.md", "x");
  write_file(root / "Ignored" / "data.bin", "x");
  write_file(root / "Ignored" / "archive.mp3.bak", "x");
  write_file(root / "AppOnly" / "tool.exe", "x");

  const std::vector<maxmb::content_item> items = maxmb::scan_content_folder(root.string());
  const struct {
    const char* file_suffix;
    maxmb::item_kind kind;
  } expected[] = {
      {"/CaseExt/X.MP4", maxmb::item_kind::video},
      {"/DocCbz/x.cbz", maxmb::item_kind::photo},
      {"/DocPdf/x.pdf", maxmb::item_kind::photo},
      {"/MusicDsf/x.dsf", maxmb::item_kind::music},
      {"/MusicOpus/x.opus", maxmb::item_kind::music},
      {"/PhotoApng/x.apng", maxmb::item_kind::photo},
      {"/PhotoSvg/x.svg", maxmb::item_kind::photo},
      {"/VideoM2ts/x.m2ts", maxmb::item_kind::video},
      {"/VideoY4m/x.y4m", maxmb::item_kind::video},
  };
  bool table_ok = items.size() == 9;
  std::string bad;
  for (const auto& entry : expected) {
    const maxmb::content_item* item = find_item_by_file(items, entry.file_suffix);
    if (item == nullptr || item->kind != entry.kind) {
      table_ok = false;
      bad += entry.file_suffix;
      bad += "; ";
    }
  }
  check("content: extension tables (photo/doc, music, video) and case-insensitive ext",
        table_ok, bad + " summary=" + summary_of(items));
  check("content: non-media files and app-only folders are not listed",
        find_item_by_file(items, "notes.txt") == nullptr &&
            find_item_by_file(items, "tool.exe") == nullptr &&
            !fs::exists(root / "Ignored" / "archive.mp3") &&
            !fs::exists(root / "AppOnly" / "item.json"));

  const fs::path loose_root = scratch / "ext-loose";
  fs::remove_all(loose_root, ec);
  write_file(loose_root / "CLIP.MP4", "x");
  write_file(loose_root / "Track.FLAC", "x");
  write_file(loose_root / "Pic.CBZ", "x");
  const std::vector<maxmb::content_item> loose_items =
      maxmb::scan_content_folder(loose_root.string());
  check("content: uppercase extensions wrap and list like lowercase",
        loose_items.size() == 3 &&
            summary_of(loose_items) == "video:CLIP:,photo:Pic:,music:Track:" &&
            fs::is_regular_file(loose_root / "CLIP" / "CLIP.MP4") &&
            fs::is_regular_file(loose_root / "Track" / "Track.FLAC") &&
            fs::is_regular_file(loose_root / "Pic" / "Pic.CBZ"),
        summary_of(loose_items));

  check("content: item_kind_name covers all four kinds",
        maxmb::item_kind_name(maxmb::item_kind::game) == "game" &&
            maxmb::item_kind_name(maxmb::item_kind::video) == "video" &&
            maxmb::item_kind_name(maxmb::item_kind::music) == "music" &&
            maxmb::item_kind_name(maxmb::item_kind::photo) == "photo");

  // Missing root behaves like an empty folder.
  const fs::path missing = scratch / "does-not-exist";
  fs::remove_all(missing, ec);
  check("content: missing root returns no items and is not created",
        maxmb::scan_content_folder(missing.string()).empty() &&
            !fs::exists(missing));
}

void run_all_tests(const fs::path& scratch) {
  test_items_need_their_own_folder(scratch);
  test_wrap_loose(scratch);
  test_album(scratch);
  test_item_main_priority(scratch);
  test_assets(scratch);
  test_item_json_text(scratch);
  test_games(scratch);
  test_malformed_item_json(scratch);
  test_read_only(scratch);
  test_extensions(scratch);
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::cerr << "usage: maxmb_content_tests <scratch-dir>\n";
    return 2;
  }
  const fs::path scratch(argv[1]);
  std::error_code ec;
  fs::create_directories(scratch, ec);
  if (!fs::is_directory(scratch, ec)) {
    std::cerr << "cannot create scratch dir: " << scratch.string() << '\n';
    return 2;
  }
  run_all_tests(scratch);
  std::cerr << "content tests: " << g_failures << " failed\n";
  return g_failures == 0 ? 0 : 1;
}
