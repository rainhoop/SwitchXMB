// Unit tests for the launcher's data: settings file, library, name order.
// Runs in an empty directory that has a `sdmc:` folder.

#include "image_file.hpp"
#include "image_texture.hpp"
#include "launcher/flight.hpp"
#include "launcher/game_match.hpp"
#include "log.hpp"
#include "log_files.hpp"
#include "launcher/library.hpp"
#include "launcher/p3t.hpp"
#include "launcher/roms.hpp"
#include "launcher/scene.hpp"
#include "launcher/settings.hpp"
#include "launcher/text.hpp"
#include "launcher/theme.hpp"
#include "launcher/wallpaper_engine.hpp"
#include "page_heap.hpp"
#include "sample_p3t.hpp"

#include <atomic>
#include <cmath>
#include "paths.hpp"

#include <sys/stat.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <new>
#include <sstream>
#include <map>
#include <string>
#include <vector>

// The largest piece of memory our own code asks for.
std::size_t g_largest = 0;
void* operator new(std::size_t size) {
  g_largest = std::max(g_largest, size);
  if (void* const out = std::malloc(size)) return out;
  throw std::bad_alloc();
}
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }

namespace {

int failures = 0;
int checks = 0;

void check(bool ok, const char* what) {
  ++checks;
  if (!ok) ++failures;
  std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
}

void write(const std::string& path, const std::string& text) {
  std::ofstream(path, std::ios::binary) << text;
}

std::string contents(const std::string& path) {
  std::ostringstream out;
  out << std::ifstream(path, std::ios::binary).rdbuf();
  return out.str();
}

xmb::TitleInfo title(std::uint64_t id, const char* name, std::uint64_t played,
                     std::uint64_t seconds) {
  xmb::TitleInfo out;
  out.id = id;
  out.name = name;
  out.last_played = played;
  out.play_seconds = seconds;
  return out;
}

// Left to right red, top to bottom green, a blue stripe in the middle column.
std::vector<std::uint8_t> painting(int width, int height) {
  std::vector<std::uint8_t> out(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u, 255);
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      std::uint8_t* at = out.data() + (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)) * 4u;
      at[0] = static_cast<std::uint8_t>(x * 255 / (width - 1));
      at[1] = static_cast<std::uint8_t>(y * 255 / (height - 1));
      at[2] = 40;
    }
  }
  return out;
}

void test_pictures() {
  const std::string file = "sdmc:/picture.png";
  ImagePixels canvas;
  canvas.rgba.reserve(1280u * 720u * 4u);
  const auto* const place = canvas.rgba.data();
  struct Size {
    int width, height;
    const char* what;
  };
  for (const Size size : {Size{1920, 1080, "a larger background"}, Size{1280, 720, "one of the size of the screen"},
                          Size{1000, 1000, "a smaller square one"}, Size{4000, 700, "a wide one"},
                          Size{700, 2600, "a tall one"}, Size{1283, 721, "one a little larger"}, Size{3, 2, "a tiny one"}}) {
    check(xmb::write_png(file, size.width, size.height, painting(size.width, size.height).data()), "a picture is written");
    g_largest = 0;
    const bool read = load_image_pixels(file.c_str(), canvas, 0, {1280, 720});
    const float k = std::max(1280.0f / static_cast<float>(size.width), 720.0f / static_cast<float>(size.height));
    // The colours say which place of the picture a pixel shows.
    const auto near = [&](int x, int y) {
      const std::uint8_t* at = canvas.rgba.data() + (static_cast<std::size_t>(y) * 1280u + static_cast<std::size_t>(x)) * 4u;
      const auto want = [k](int where, int screen, int whole) {
        const float from = (static_cast<float>(whole) - static_cast<float>(screen) / k) * 0.5f + (static_cast<float>(where) + 0.5f) / k - 0.5f;
        return std::clamp(from / static_cast<float>(whole - 1), 0.0f, 1.0f) * 255.0f;
      };
      return std::abs(at[0] - want(x, 1280, size.width)) < 3.0f && std::abs(at[1] - want(y, 720, size.height)) < 3.0f &&
             at[2] == 40 && at[3] == 255;
    };
    const bool right = read && canvas.width == 1280 && canvas.height == 720 && near(0, 0) && near(1279, 0) &&
                       near(0, 719) && near(1279, 719) && near(640, 360) && near(311, 555);
    if (!right) std::printf("INFO  read %d\n", read ? 1 : 0);
    check(right, size.what);
    check(canvas.rgba.data() == place && g_largest < 400'000, "in the memory kept for it, in small pieces");
  }
  g_largest = 0;
  check(load_image_pixels("sdmc:/art/0.jpg", canvas, 0, {1280, 720}) && canvas.width == 1280 && canvas.rgba.data() == place &&
            g_largest < 400'000, "a JPEG as well");
  check(load_image_pixels("sdmc:/art/0.jpg", canvas, 256) && std::max(canvas.width, canvas.height) >= 256 &&
            std::max(canvas.width, canvas.height) < 512, "a cover in a list is small");
  write(file, contents(file).substr(0, 60));
  check(!load_image_pixels(file.c_str(), canvas, 0, {1280, 720}) && canvas.rgba.empty(), "a damaged picture is refused");
}

}  // namespace

// Large blocks of memory come and go as pictures do.
void test_page_heap() {
  using xmb::PageHeap;
  constexpr std::size_t kSize = 64u << 20;
  constexpr std::size_t kReserve = 4u << 20;
  static PageHeap heap;
  char* const memory = static_cast<char*>(std::malloc(kSize));
  const auto start = reinterpret_cast<std::uintptr_t>(memory);
  heap.open(start, start + kSize, kReserve);
  struct Block { unsigned char* at; std::size_t size; unsigned char mark; };
  std::vector<Block> blocks;
  std::uint32_t seed = 7;
  const auto next = [&] { return seed = seed * 1664525u + 1013904223u, seed >> 8; };
  const auto whole = [](const Block& b) {
    for (std::size_t i = 0; i < b.size; i += 4096) if (b.at[i] != b.mark) return false;
    return b.at[b.size - 1] == b.mark;
  };
  const auto fill = [](const Block& b) {
    for (std::size_t i = 0; i < b.size; i += 4096) b.at[i] = b.mark;
    b.at[b.size - 1] = b.mark;
  };
  bool good = true, aligned = true;
  std::uintptr_t floor = start;
  for (int round = 0; round < 200000 && good; ++round) {
    const std::uint32_t what = next() % 10;
    if (what < 5 || blocks.empty()) {
      const std::size_t size = 60000 + next() % (next() % 8 == 0 ? 6000000 : 900000);
      const std::size_t step = next() % 3 == 0 ? 0x20000 : 4096;
      auto* const at = static_cast<unsigned char*>(heap.take(size, step, floor, next() % 50 == 0));
      if (at == nullptr) {
        for (int i = 0; i < 6 && !blocks.empty(); ++i) {
          good = good && whole(blocks.back());
          heap.give_back(blocks.back().at);
          blocks.pop_back();
        }
        continue;
      }
      aligned = aligned && reinterpret_cast<std::uintptr_t>(at) % step == 0 && heap.owns(at) && heap.size_of(at) >= size;
      blocks.push_back({at, size, static_cast<unsigned char>(next())});
      fill(blocks.back());
    } else if (what < 9) {
      const std::size_t i = next() % blocks.size();
      good = whole(blocks[i]);
      heap.give_back(blocks[i].at);
      blocks[i] = blocks.back();
      blocks.pop_back();
    } else {
      Block& b = blocks[next() % blocks.size()];
      good = whole(b);
      const std::size_t size = std::max<std::size_t>(4096, b.size / 2 + next() % b.size);
      if (heap.resize(b.at, size)) {
        b.size = size;
        fill(b);
      }
    }
    floor = std::min(start + next() % (8u << 20), heap.low());
    if (round % 1000 == 0) {
      std::size_t sum = 0;
      for (const Block& b : blocks) sum += heap.size_of(b.at);
      good = good && sum == heap.sum().used;
    }
  }
  for (const Block& b : blocks) good = good && whole(b);
  for (const Block& b : blocks) heap.give_back(b.at);
  check(good, "200000 large blocks keep their contents");
  check(aligned, "and their alignment");
  check(heap.sum().used == 0 && heap.low() >= start + kSize - kReserve - 4096 && !heap.sum().reserve_touched,
        "all of the memory comes back in one piece");
  void* const most = heap.take(kSize - kReserve - 8192, 4096, start, false);
  check(most != nullptr && heap.take(1u << 20, 4096, start, false) == nullptr, "the reserve is not for pictures");
  void* const driver = heap.take(1u << 20, 4096, start, true);
  check(driver != nullptr && heap.sum().reserve_touched, "but for the graphics driver");
  std::free(memory);
}

// A 3D scene from the file of a theme to its first seconds.
void test_scene(const std::string& path) {
  using namespace xmb;
  SceneData scene;
  check(read_scene(path, scene) && scene.actors.size() == 2 && scene.meshes.size() == 1 && scene.pictures.size() == 2,
        "a 3D scene is read");
  if (scene.actors.size() != 2 || scene.meshes.size() != 1) return;
  const SceneMesh& mesh = scene.meshes[0];
  check(mesh.indices == std::vector<std::uint16_t>{0, 1, 2, 2, 1, 3} && mesh.vertices.size() == 4 &&
            mesh.vertices[3].x == 1.0f && mesh.vertices[3].u == 1.0f && mesh.vertices[2].v == 0.0f,
        "its model has the right corners");
  SceneScript script;
  check(script.start(scene) && script.problem().empty(), "its script runs");
  for (int i = 0; i < 61; ++i) script.update(1.0 / 60.0);
  check(scene.actors[0].position[0] == 2.0f && std::abs(scene.actors[0].color[3] - 0.49f) < 0.02f,
        "timers move it and colours change slowly");
  for (int i = 0; i < 61; ++i) script.update(1.0 / 60.0);
  check(scene.actors[0].color[3] == 0.0f && scene.actors[1].color[3] == 1.0f, "a change comes to its end");
  const Matrix view = scene_view(scene.camera, 1.0f);
  check(view[11] < 0.0f && view[0] > 0.0f, "the camera looks ahead");
}

void test_wallpapers() {
  using Bytes = std::vector<std::uint8_t>;
  // "abc", then eleven more copied from three back.
  const Bytes packed{0x37, 'a', 'b', 'c', 3, 0, 0x00};
  Bytes out(14);
  check(xmb::unpack_lz4(packed.data(), packed.size(), out) && std::string(out.begin(), out.end()) == "abcabcabcabcab",
        "LZ4 repeats what it has");
  const Bytes far{0x37, 'a', 'b', 'c', 9, 0};
  check(!xmb::unpack_lz4(far.data(), far.size(), out), "LZ4 does not read before the start");
  out.resize(5);
  check(!xmb::unpack_lz4(packed.data(), packed.size(), out), "LZ4 does not write past the end");
  // Red and blue; the first row walks through all four colours.
  const Bytes dxt1{0x00, 0xF8, 0x1F, 0x00, 0xE4, 0, 0, 0};
  check(xmb::unpack_dxt(dxt1.data(), dxt1.size(), 4, 4, 1, out) && out.size() == 64 && out[0] == 255 && out[2] == 0 &&
            out[4] == 0 && out[6] == 255 && out[8] == 170 && out[10] == 85 && out[12] == 85 && out[14] == 170,
        "DXT1 colours");
  Bytes dxt5{255, 0, 0x81, 0, 0, 0, 0, 0};  // steps 1 (0), 0 (255), 2 (218)
  dxt5.insert(dxt5.end(), dxt1.begin(), dxt1.end());
  check(xmb::unpack_dxt(dxt5.data(), dxt5.size(), 3, 3, 5, out) && out.size() == 36 && out[3] == 0 &&
            out[7] == 255 && out[11] == 218,
        "DXT5 alpha");
  check(!xmb::unpack_dxt(dxt5.data(), dxt5.size(), 8, 8, 5, out), "DXT that is cut short");

  const std::string dir = std::string(xmb::kDataDir) + "/wallpapers";
  const auto list = xmb::list_engine_wallpapers(dir);
  const auto find = [&](const std::string& id) {
    const auto found = std::ranges::find(list, dir + "/" + id, &xmb::EngineWallpaper::folder);
    return found != list.end() ? *found : xmb::EngineWallpaper{};
  };
  using Kind = xmb::EngineWallpaper::Kind;
  check(list.size() == 5 && find("100").kind == Kind::film && find("100").title == "Облака" && !find("100").preview.empty(),
        "wallpapers are found");
  check(find("200").kind == Kind::scene && find("102").kind == Kind::other, "kinds of wallpapers");
  check(find("103").kind == Kind::missing, "a wallpaper does not lead out of its folder");

  const std::string made = dir + "/made.png", scratch = dir + "/part.tmp";
  check(xmb::compose_engine_scene(find("200").file, made, 320, 180, scratch).empty(), "a scene is put together");
  ImagePixels picture;
  check(load_image_pixels(made.c_str(), picture, 1024) && picture.width == 320 && picture.height == 180, "its size");
  if (picture.rgba.size() == 320u * 180u * 4u) {
    const auto at = [&](int x, int y) { return picture.rgba.data() + (y * 320 + x) * 4; };
    check(at(80, 45)[1] > 240 && at(80, 45)[0] < 10, "a layer lies where it should, up is up");
    check(at(80, 111)[1] < 10 && at(80, 111)[0] < 10, "a layer follows its parent and has its colour");
    check(at(160, 90)[1] < 200, "hidden and scripted layers stay away");
  }
  check(std::ifstream(scratch).fail(), "nothing is left behind");
  // Cut short at every length: an answer, never a crash.
  const std::string whole = contents(find("200").file), broken = dir + "/broken.pkg";
  int bad = 0;
  for (std::size_t size = 0; size < whole.size(); size += size < 1600 ? 37 : 2111) {
    write(broken, whole.substr(0, size));
    if (!xmb::compose_engine_scene(broken, made, 64, 36, scratch).empty()) ++bad;
  }
  check(bad > 0, "broken packages are refused");
  for (const std::string& file : {made, broken}) std::remove(file.c_str());
}

// Into a game: the menu starts as it stands and ends black. Back: the reverse.
void test_flight() {
  using namespace xmb::flight;
  const std::array<Spot, 9> spots{icon(-3), icon(0), icon(4), row(-2), row(0), row(5), tile(4, 1, 5), kBar, kCover};
  const auto still = [](const Way& way) {
    return std::abs(way.scale - 1.0f) < 0.001f && std::abs(way.x) < 0.1f && std::abs(way.y) < 0.1f && std::abs(way.alpha - 1.0f) < 0.001f;
  };
  for (int kind = kPast; kind < kKinds; ++kind) {
    Show go{kind, false, 0.0f}, home{kind, true, 0.0f};
    bool starts = go.ground() < 0.001f && go.curtain() < 0.001f;
    bool black = home.curtain() > 0.999f || home.ground() > 0.999f;
    for (const Spot& spot : spots) {
      starts = starts && still(go.of(spot, 500.0f, 300.0f));
      black = black && (home.curtain() > 0.999f || home.of(spot, 500.0f, 300.0f).alpha < 0.001f);
    }
    go.t = go.length();
    home.t = home.length();
    bool ends = home.ground() < 0.001f && home.curtain() < 0.001f && home.title() < 0.001f;
    for (const Spot& spot : spots) ends = ends && still(home.of(spot, 500.0f, 300.0f));
    const std::string name = "way " + std::to_string(kind);
    check(starts, (name + " leaves from the menu as it stands").c_str());
    check(go.curtain() > 0.999f, (name + " ends black").c_str());
    check(black, (name + " comes back from black").c_str());
    check(ends, (name + " ends with the menu in its place").c_str());
  }
}

std::vector<std::string> names_in(const char* folder) {
  std::vector<std::string> out;
  for (const auto& entry : std::filesystem::directory_iterator(folder)) out.push_back(entry.path().filename().string());
  std::sort(out.begin(), out.end());
  return out;
}

void test_logs() {
  using namespace xmb;
  const std::string data = kDataDir, logs = kLogDir;
  mkdir("sdmc:/switch", 0777);
  mkdir(kDataDir, 0777);
  std::filesystem::remove_all(logs);
  std::remove((data + "/config.txt").c_str());
  write(data + "/log.txt", "old");
  write(data + "/crash.txt", "old crash");
  mkdir(kLogDir, 0777);
  for (int i = 10; i < 31; ++i) write(logs + "/menu_2020-01-" + std::to_string(i) + ".txt", "x");
  for (int i = 10; i < 25; ++i) write(logs + "/crash_2020-01-01_00-00-" + std::to_string(i) + ".txt", "x");
  for (const char* name : {"/log-before.txt", "/home-before.log", "/crash.txt"}) write(logs + name, "x");
  write(logs + "/home.log", "of the service");

  open_log();
  const std::string own = logs + "/menu.txt";
  log_line("first");
  log_to_file(false);
  log_line("hidden");
  check(!log_file_open() && std::string(log_tail()).find("hidden") != std::string::npos, "turned off, the log stays in memory");
  log_to_file(true);
  log_to_file(true);
  log_line("second");
  for (int i = 0; i < 40; ++i) log_line("refused");
  log_line("third");
  close_log();
  check(contents(own) == "---- " + std::string(log_stamp()) + "\nfirst\nsecond\nrefused\n  (39 more of the same)\nthird\n",
        "the log goes on in the same file, a line that repeats is written once");
  check(names_in(kLogDir) == std::vector<std::string>{"home.log", "menu.txt"} && contents(data + "/log.txt").empty() &&
            contents(data + "/crash.txt").empty(), "the many files of older versions are gone");
  write(logs + "/crash.txt", "a new crash");
  std::string much;
  for (int i = 0; i < 30'000; ++i) much += "line " + std::to_string(100'000 + i) + "\n";
  write(own, much);
  open_log();
  close_log();
  const std::string left = contents(own);
  check(contents(logs + "/crash.txt") == "a new crash", "a report of this version stays");
  check(left.size() > 100'000 && left.size() < 140'000 && left.starts_with("line 1") &&
            left.find("line 129999\n---- ") != std::string::npos && names_in(kLogDir).size() == 3,
        "a long log keeps its newer half");

  std::filesystem::remove_all(logs);
  write(data + "/config.txt", "sort=1\nlogs=0\n");
  open_log();
  log_line("nothing");
  close_log();
  check(!std::filesystem::exists(logs), "turned off in the settings, no file and no folder");
  std::remove((data + "/config.txt").c_str());

  make_folders();
  bool all = true;
  for (const char* folder : {kWallpaperDir, kStartupDir, kThemeDir, kTitleDir, kMusicDir, kContentDir, kPlaylistDir,
                             kSceneDir, kCoverDir, kThumbDir}) {
    all = all && std::filesystem::is_directory(folder);
  }
  check(all, "every folder is made");
}

void test_roms() {
  using namespace xmb;
  check(rom_name("Legend of Kay, The (Europe) [!].zip") == "The Legend of Kay", "roms: what is in brackets goes, the article comes first");
  check(rom_name("Kay, The - Part 2 (USA).sfc") == "The Kay - Part 2", "roms: an article before a second title");
  check(rom_name("Dr. Kay_2.sfc") == "Dr. Kay 2", "roms: dots stay, underlines are spaces");
  check(rom_name("(Demo).sfc") == "(Demo)", "roms: a name is never empty");
  check(with_file("a.nro", "") == "a.nro" && with_file("a.nro", "b") == "a.nro\nb", "roms: a request with and without a file");
  const std::string root = "sdmc:/rom-test";
  check(scan_roms(root, "sdmc:/none").roms.empty(), "roms: no folder, no games");
  make_rom_folders(root);
  check(std::filesystem::is_directory(root + "/snes") && std::filesystem::is_directory(root + "/psx"), "roms: a folder for each console");
  std::filesystem::remove_all(root + "/nes");
  make_rom_folders(root);
  check(std::filesystem::is_directory(root + "/nes"), "roms: a missing folder is made");
  std::filesystem::remove_all(root);
  std::filesystem::create_directories(root + "/NDS");  // the user began on their own
  std::filesystem::create_directories(root + "/genesis");
  make_rom_folders(root);
  int consoles = 0;  // counted: on some disks "nds" and "NDS" are one
  for ([[maybe_unused]] const auto& one : std::filesystem::directory_iterator(root)) ++consoles;
  check(consoles == static_cast<int>(rom_systems().size()) && std::filesystem::is_directory(root + "/psx") && !std::filesystem::exists(root + "/megadrive"),
        "roms: the folders of the user stay, the others are made");
  std::filesystem::create_directories(root + "/psp/PSP/GAME/Night Train");
  std::filesystem::create_directories(root + "/psx/a/b/c/d");
  for (const char* file : {"/snes/B (USA).sfc", "/snes/a.SMC", "/snes/notes.txt", "/snes/C (USA).sfc", "/snes/C (Japan).sfc", "/psx/Two (Disc 1).cue",
                           "/psx/Two (Disc 1).bin", "/psx/Two (Disc 2).cue", "/psx/a/b/c/three.chd", "/psx/a/b/c/d/deep.chd",
                           "/psp/PSP/GAME/Night Train/EBOOT.PBP"}) write(root + file, "x");
  write(root + "/psx/Two.m3u", "#EXTM3U\nTwo (Disc 1).cue\r\nTwo (Disc 2).cue\n");
  write(root + "/snes/b (usa).png", "x");
  const RomScan found = scan_roms(root, "sdmc:/none");
  std::string names;
  for (const Rom& rom : found.roms) names += rom.name + ";";
  check(names == "a;B;C (Japan);C (USA);three;Two;Night Train;", "roms: found, sorted, discs and other files left out");
  check(found.roms.size() == 7 && found.roms[1].cover == root + "/snes/b (usa).png" && found.roms[0].cover.empty(), "roms: a picture beside the file");
  std::set<std::uint64_t> ids;
  for (const Rom& rom : found.roms) ids.insert(rom.id);
  check(ids.size() == 7 && (*ids.begin() >> 60) == 0xE && ids == [&] {
    std::set<std::uint64_t> second;
    for (const Rom& rom : scan_roms(root, "sdmc:/none").roms) second.insert(rom.id);
    return second;
  }(), "roms: numbers of their own that stay the same");
  write(root + "/NDS/Kay.zip", "x");
  write(root + "/NDS/Kay.sav", "x");
  const RomScan packed = scan_roms(root, "sdmc:/none");
  check(packed.archives == 1 && packed.other.find(".zip 1") != std::string::npos && packed.roms.size() == 7, "roms: an archive the emulator cannot open is told of");
  // Elsewhere on the card
  const std::string card = "sdmc:/rom-card";
  for (const char* folder : {"/Games/Portable", "/switch/melonds/roms", "/Nintendo/x", "/docs", "/PSP/GAME/Kay", "/PSP/NAND", "/a/psx", "/films"}) {
    std::filesystem::create_directories(card + folder);
  }
  for (const char* file : {"/switch/melonds/roms/Kay.NDS", "/Nintendo/x/no.nds", "/docs/README.md", "/docs/a.zip", "/docs/b.bin",
                           "/PSP/GAME/Kay/EBOOT.PBP", "/PSP/NAND/EBOOT.PBP", "/a/psx/Disc.chd", "/films/film.iso"}) write(card + file, "x");
  write(card + "/Games/Portable/One.iso", std::string(0x8008, ' ') + "PSP GAME            ");
  write(card + "/Games/Portable/Four.iso", std::string(0x8008, ' ') + "PLAYSTATION         ");
  std::atomic<bool> stop{false};
  const std::vector<std::string> places = find_rom_places(card, root, stop);
  check(places == std::vector<std::string>{card + "/Games/Portable", card + "/PSP/GAME/Kay", card + "/a/psx", card + "/switch/melonds/roms"},
        "roms: folders with games are found on the card, others are not taken for games");
  names.clear();
  const RomScan all = scan_roms(root, "sdmc:/none", places);
  for (const Rom& rom : all.roms) names += rom.name + "=" + rom_systems()[static_cast<std::size_t>(rom.system)].id + ";";
  check(names == "a=snes;B=snes;C (Japan)=snes;C (USA)=snes;Kay=nds;Disc=psx;Four=psx;three=psx;Two=psx;Kay=psp;Night Train=psp;One=psp;",
        ("roms: they stand beside those of /roms: " + names).c_str());
  // Younger consoles
  std::filesystem::remove_all(root);
  std::filesystem::remove_all(card);
  for (const char* folder : {"/wiiu/Kay World [ALZP01]/code", "/wiiu/Kay World [ALZP01]/content", "/arcade", "/gc", "/ps2"}) {
    std::filesystem::create_directories(root + folder);
  }
  for (const char* file : {"/wiiu/Kay World [ALZP01]/code/red-pro2.rpx", "/wiiu/Kay World [ALZP01]/content/other.rpx", "/arcade/neogeo.zip",
                           "/arcade/kay.zip", "/gc/Isle.iso", "/ps2/Harbor.iso"}) write(root + file, "x");
  std::filesystem::create_directories(card + "/discs");
  std::filesystem::create_directories(card + "/switch/cemu/mlc01/usr/title/code");
  write(card + "/switch/cemu/mlc01/usr/title/code/wiiu.wua", "x");
  const auto disc = [&](const char* file, std::size_t at, const std::string& mark) {
    std::string all(0x8100, '\0');
    all.replace(at, mark.size(), mark);
    write(card + "/discs/" + file, all);
  };
  using namespace std::string_literals;
  disc("a.iso", 0x18, "\x5D\x1C\x9E\xA3"s);
  disc("b.iso", 0x1C, "\xC2\x33\x9F\x3D"s);
  disc("c.iso", 0, "SEGA SEGASATURN");
  disc("d.iso", 0, "SEGADISCSYSTEM");
  disc("e.iso", 0x8008, "PLAYSTATION");
  disc("f.iso", 0x8008, "PLAYSTATION");
  const std::filesystem::path dvd = std::filesystem::temp_directory_path() / "xmb-dvd.iso";  // empty space takes no room there
  std::filesystem::copy_file(card + "/discs/f.iso", dvd, std::filesystem::copy_options::overwrite_existing);
  std::filesystem::resize_file(dvd, 1000ULL << 20);
  std::filesystem::remove(card + "/discs/f.iso");
  std::filesystem::create_symlink(dvd, card + "/discs/f.iso");
  disc("g.rvz", 0, "RVZ\x01"s + std::string(0x44, '\0') + "\0\0\0\x02"s);
  disc("h.rvz", 0, "RVZ\x01"s + std::string(0x44, '\0') + "\0\0\0\x01"s);
  disc("i.rvz", 0, "nothing");
  for (const char* file : {"k.cci", "l.wbfs", "m.wua", "n.a26", "o.zip"}) write(card + "/discs/" + file, "x");
  const std::vector<std::string> discs = find_rom_places(card, root, stop);
  check(discs == std::vector<std::string>{card + "/discs"}, "roms: titles installed in Cemu are not listed");
  std::map<std::string, std::string> kinds;
  for (const Rom& rom : scan_roms(root, "sdmc:/none", discs).roms) kinds[rom.name] = rom_systems()[static_cast<std::size_t>(rom.system)].id;
  check(kinds == std::map<std::string, std::string>{{"Kay World", "wiiu"}, {"kay", "arcade"}, {"Isle", "gc"}, {"Harbor", "ps2"}, {"a", "wii"}, {"b", "gc"},
                                                    {"c", "saturn"}, {"d", "segacd"}, {"e", "psx"}, {"f", "ps2"}, {"g", "wii"}, {"h", "gc"},
                                                    {"k", "3ds"}, {"l", "wii"}, {"m", "wiiu"}, {"n", "atari2600"}},
        "roms: discs and files of younger consoles are told apart");
  std::filesystem::remove(dvd);
  stop = true;
  check(find_rom_places(card, root, stop).empty(), "roms: the search can be stopped");
  std::filesystem::remove_all(card);
  std::filesystem::remove_all(root);
  // tico
  const std::string tico = card + "/tico";
  for (const char* folder : {"/modules/GenesisPlus", "/modules/msx", "/modules/broken", "/modules/gone", "/modules/menu", "/roms/game-gear", "/roms/sega-cd", "/roms/gb/more"}) {
    std::filesystem::create_directories(tico + folder);
  }
  write(tico + "/modules/GenesisPlus/module.json",
        "{ // the \"first\"\n \"name\": \"Genesis // Plus\", \"nro\": \"g.nro\", /* { */ \"launch\": \"\\\"{nro}\\\" \\\"{rom}\\\"\",\n"
        "\"systems\": [{\"slug\": \"genesis\"}, {\"slug\": \"game-gear\"}, {\"slug\": \"sg-1000\"}, {\"slug\": \"sega-cd\"}] }");
  write(tico + "/modules/GenesisPlus/g.nro", "x");
  write(tico + "/modules/msx/module.json", "{\"name\": \"blueMSX\", \"nro\": \"m.nro\", \"launch\": \"{rom}\", \"systems\": [{\"slug\": \"msx\"}]}");
  write(tico + "/modules/msx/m.nro", "x");
  write(tico + "/modules/broken/module.json", "{\"name\": ");
  write(tico + "/modules/gone/module.json", "{\"name\": \"Gone\", \"nro\": \"none.nro\", \"launch\": \"{rom}\", \"systems\": [{\"slug\": \"nes\"}]}");
  write(tico + "/modules/menu/module.json", "{\"name\": \"Menu\", \"nro\": \"m.nro\", \"launch\": \"{nro}\", \"systems\": [{\"slug\": \"nes\"}]}");
  write(tico + "/modules/menu/m.nro", "x");
  for (const char* file : {"/roms/game-gear/Kay.zip", "/roms/sega-cd/Isle.chd", "/roms/gb/more/Salt.gb"}) write(tico + file, "x");
  const RomScan with_tico = scan_roms(root, "sdmc:/none", {}, tico);
  check(with_tico.tico.size() == 1 && with_tico.tico[0].id == "genesisplus" && with_tico.tico[0].name == "Genesis // Plus" &&
            with_tico.tico[0].path == tico + "/modules/GenesisPlus/g.nro",
        "roms: a module of tico is read, comments and all, unusable ones are left out");
  names.clear();
  if (!with_tico.tico.empty()) {
    for (const int one : with_tico.tico[0].systems) names += std::string(rom_systems()[static_cast<std::size_t>(one)].id) + ";";
  }
  check(names == "megadrive;gamegear;segacd;", "roms: a module tells its consoles");
  names.clear();
  for (const Rom& rom : with_tico.roms) names += rom.name + "=" + rom_systems()[static_cast<std::size_t>(rom.system)].id + ";";
  check(names == "Salt=gb;Isle=segacd;Kay=gamegear;", ("roms: games in the folder of tico: " + names).c_str());
  check(scan_roms(root, "sdmc:/none").tico.empty(), "roms: no tico, no modules");
  std::filesystem::remove_all(card);
  // Box art
  check(rom_search_name("0123 - Kay_Quest, The (E)(Group)") == "The Kay Quest" && rom_search_name("1942 (USA)") == "1942", "roms: a name to search for");
  const std::string boxes = "Kay (Japan)\nKay (Europe)\nKay (USA) (Beta)\nKay (USA)\nKay 2 (USA)\nLost Isle, The (Europe)\nSalt _ Sand (World)\n";
  const auto box_for = [](const std::string& all, const std::string& file) {
    const std::vector<std::string> found = boxes_for(all, file);
    return found.empty() ? std::string{} : found.front();
  };
  check(boxes_for(boxes, "Kay (USA)").size() == 4, "roms: the other boxes of a game stand behind");
  check(box_for(boxes, "Kay (Europe) [!]") == "Kay (Europe)" && box_for(boxes, "0007 - Kay (J)") == "Kay (Japan)", "roms: the box of the same region");
  check(box_for(boxes, "kay") == "Kay (USA)" && box_for(boxes, "Kay 2 (E)") == "Kay 2 (USA)", "roms: another region is better than none");
  check(box_for(boxes, "Kay 3").empty() && box_for(boxes, "Ka").empty() && box_for("", "Kay").empty(), "roms: another game is not taken");
  check(box_for(boxes, "The Lost Isle") == "Lost Isle, The (Europe)" && box_for(boxes, "Salt & Sand (World)") == "Salt _ Sand (World)", "roms: articles and signs");
  RomScan covered;
  covered.roms = {{0xE000000000000001ULL, 0, "a", "a.nes", ""}, {0xE000000000000002ULL, 0, "b", "b.nes", "own.png"}, {0xE000000000000003ULL, 0, "c", "c.nes", ""}};
  std::filesystem::create_directories("sdmc:/rom-boxes");
  for (const char* file : {"/e000000000000001.png", "/e000000000000002.jpg", "/Some Console.txt"}) write(std::string("sdmc:/rom-boxes") + file, "x");
  write("sdmc:/rom-boxes/none.txt", "e000000000000003\n");
  add_saved_covers(covered, "sdmc:/rom-boxes");
  check(covered.roms[0].cover == "sdmc:/rom-boxes/e000000000000001.png" && covered.roms[1].cover == "own.png" && covered.roms[2].cover.empty() &&
        covered.no_cover.contains(0xE000000000000003ULL) && covered.no_cover.size() == 1, "roms: downloaded covers are found again");
  std::filesystem::remove_all("sdmc:/rom-boxes");
  std::set<std::string> icons;
  for (const RomSystem& system : rom_systems()) icons.insert(system.id);
  check(icons.size() == rom_systems().size() && icons.size() == 28, "roms: every console once");
  for (const RomSystem& system : rom_systems()) {
    const std::string types = system.extensions;
    check(types.size() > 2 && types.front() == '|' && types.back() == '|' && !system.emulators.empty() &&
              std::filesystem::exists(std::string("romfs:/icons/roms/") + system.id + ".png"),
          (std::string("roms: types, emulators and an icon: ") + system.id).c_str());
  }
}

void test_game_match() {
  using xmb::GameMatch;
  using xmb::match_games;
  const auto is = [](const char* a, const char* b, GameMatch m) { return match_games(a, b) == m && match_games(b, a) == m; };
  check(is("Minecraft", "Minecraft Dungeons II", GameMatch::related), "a game of the same series is not the game");
  check(is("Minecraft", "Minecraft Legends", GameMatch::related), "nor is a spin-off");
  check(is("Minecraft", "Minecraft: Nintendo Switch Edition", GameMatch::edition), "an edition is the game");
  check(is("Hollow Knight", "HOLLOW KNIGHT™", GameMatch::same), "letters and marks do not matter");
  check(is("The Witcher 3: Wild Hunt", "The Witcher III - Wild Hunt", GameMatch::same), "roman numbers are numbers");
  check(is("Portal", "Portal 2", GameMatch::related), "a sequel is another game");
  check(is("Mario Kart 8", "Mario Kart 8 Deluxe", GameMatch::edition), "Deluxe is an edition");
  check(is("Skyrim Special Edition", "Skyrim Anniversary Edition", GameMatch::edition), "two editions of one game");
  check(is("Assassin's Creed", "Assassin\xE2\x80\x99s Creed", GameMatch::same), "both apostrophes are the same");
  check(is("Celeste", "Hades", GameMatch::other), "other names are other games");
  check(is("The Witcher 3: Wild Hunt", "The Hunt", GameMatch::other), "a common The means nothing");
  check(is("", "Hades", GameMatch::other), "no name fits nothing");
}

int main() {
  test_game_match();
  using namespace xmb;
  test_flight();
  test_logs();
  mkdir("sdmc:/switch", 0777);
  mkdir(kLegacyDir, 0777);
  const std::string config = std::string(kDataDir) + "/config.txt";

  test_roms();

  // Migration copies, never overwrites.
  write(std::string(kLegacyDir) + "/config.txt", "steamgriddb_key=old-key\nblur=full\n");
  migrate_legacy_data();
  Settings settings;
  load_settings(settings);
  check(settings.steamgriddb_key == "old-key", "key comes over from the old folder");
  check(!contents(std::string(kLegacyDir) + "/config.txt").empty(), "the old file is kept");

  settings.color = 7;
  settings.status_style = 2;
  settings.startup = 0;
  settings.active_user = "00000000000000000000000000000001";
  check(save_settings(settings), "settings are written");
  migrate_legacy_data();
  Settings again;
  load_settings(again);
  check(again.color == 7 && again.status_style == 2 && again.startup == 0, "settings survive a reload");
  check(again.active_user == settings.active_user && again.steamgriddb_key == "old-key",
        "text settings survive a reload");

  // A damaged file must never break the start.
  write(config, "color=999\nsort=abc\nstatus_look=-5\nnonsense\n=\nrender_scale=1\n");
  Settings broken;
  load_settings(broken);
  check(broken.color >= -1 && broken.color <= 17, "colour is kept in range");
  check(broken.sort == 0, "non-numeric value falls back");
  check(broken.status_style >= 0 && broken.status_style <= 3, "style is kept in range");
  check(broken.render_scale == 0 || broken.render_scale >= 50, "render scale is sane");

  Theme made;
  made.name = "Тест";
  made.top = {0.0f, 0.2f, 0.4f};
  made.bottom = {1.0f, 0.6f, 0.2f};
  made.waves = 2;
  made.speed = 50;
  made.brightness = 80;
  made.sparks = 0;
  made.panels = 1;
  made.status = 2;
  made.icon_set = "romfs:/themes/neon";
  const std::string folder = save_theme(made);
  const Theme read = load_theme(folder, "ru");
  check(read.name == made.name && read.has_colors && !read.has_wave, "theme is written and read");
  check(read.waves == 2 && read.speed == 50 && read.panels == 1 && read.status == 2 &&
            read.icon_set == made.icon_set,
        "theme keeps its settings");
  check(std::abs(read.bottom[1] - 0.6f) < 0.01f, "theme keeps its colours");
  write(folder + "/theme.txt", "name=Old\nwaves=petals\n");
  check(load_theme(folder, "ru").waves == 11, "wave names of 1.3 still work");
  write(folder + "/theme.txt", "top=#12\nbottom=red\nwaves=lava\nspeed=9999\n=\n");
  const Theme bad = load_theme(folder, "ru");
  check(!bad.has_colors && bad.waves == -1 && bad.speed == 200, "a damaged theme is harmless");
  check(load_theme("sdmc:/nowhere", "ru").path.empty(), "a missing theme is no theme");

  {
    const std::string jpeg = contents("sdmc:/art/0.jpg");
    const sample::Bytes whole = sample::theme({jpeg.begin(), jpeg.end()});
    const auto store = [](const std::string& path, const sample::Bytes& bytes) {
      write(path, std::string(bytes.begin(), bytes.end()));
    };
    const std::string at = std::string(kThemeDir) + "/Sample";
    store(at + ".p3t", whole);
    check(new_p3t_files(), "a PS3 theme is noticed");
    check(import_new_p3t().added == 1 && !new_p3t_files(), "a PS3 theme is unpacked once");
    const Theme ps3 = load_theme(at, "ru");
    check(ps3.name == "Образец" && ps3.author == "Tester" && ps3.ps3, "PS3 theme: names");
    check(ps3.color_icons && ps3.waves == 4 && ps3.sparks == 0, "PS3 theme: look");
    check(ps3.has_colors && std::abs(ps3.bottom[2] - 0.75f * 0.9f) < 0.02f, "PS3 theme: colours of the preview");
    check(contents(at + "/background.jpg") == jpeg, "PS3 theme: picture");
    check(contents(at + "/icons/categories/icon_category_game.png").starts_with("\x89PNG"), "PS3 theme: icons");
    check(contents(at + "/preview.png").starts_with("\x89PNG"), "PS3 theme: preview");
    const std::string click = contents(at + "/sounds/up.wav");
    check(click.starts_with("RIFF") && click.size() == 44 + 64 * 28 * 4, "PS3 theme: sounds");
    store("sdmc:/moving.p3t", sample::theme({}));
    check(import_p3t("sdmc:/moving.p3t", std::string(kThemeDir) + "/Moving").empty(), "a moving theme opens");
    const Theme moving = load_theme(std::string(kThemeDir) + "/Moving", "en");
    check(moving.name == "Sample" && moving.picture.empty() && moving.waves == 0,
          "a moving theme gets the wave instead of its scene");
    const auto scene_to = [&](const char* name, const sample::Bytes& scene) {
      store("sdmc:/scene.p3t", sample::theme({}, scene));
      const std::string folder = std::string(kThemeDir) + "/" + name;
      check(import_p3t("sdmc:/scene.p3t", folder).empty(), "a dynamic theme opens");
      return load_theme(folder, "en");
    };
    const Theme flip = scene_to("Flip", sample::packed_scene(sample::scene()));
    check(!flip.moving.empty() && !flip.picture.empty() && flip.waves == 4, "pictures of a scene become a background");
    MovingPicture film;
    std::FILE* opened = open_moving(flip.moving, film);
    check(opened != nullptr, "a moving background is read");
    std::vector<std::uint8_t> one, two;
    const bool got = opened != nullptr && read_moving(opened, film, 1, two) && read_moving(opened, film, 0, one);
    if (opened != nullptr) std::fclose(opened);
    check(film.width == 256 && film.height == 128 && film.format == 1 && film.frames == 3 &&
              got && one.size() == 16384 && two.size() == 16384 && two[0] == 0xE0,
          "its pictures are in order");
    check(film.frame_ms == 250 && film.fade_ms == 100, "its speed comes from the script");
    const Theme solid = scene_to("Solid", sample::packed_scene(sample::scene(true)));
    check(solid.moving.empty() && solid.scene.empty() && solid.waves == 0, "a scene without a camera is left out");
    const Theme real = scene_to("Real", sample::packed_scene(sample::solid_scene()));
    check(!real.scene.empty() && real.moving.empty() && !real.picture.empty() && real.waves == 4, "a 3D scene is a background");
    test_scene(real.scene);
    const Theme painted = scene_to("Painted", sample::packed_scene(sample::scene(true, true)));
    const std::string still = contents(painted.picture);
    check(painted.moving.empty() && painted.waves == 4 && still.size() > 24 && still[18] == 5 && still[22] == 2,
          "its painted backdrop is shown, as wide as the screen");
    write(std::string(kThemeDir) + "/Sample/theme.txt", "name=Old\nsource=ps3\n");
    check(new_p3t_files(), "a theme of an older version is noticed");
    const P3tImport again = import_new_p3t();
    check(again.added == 0 && again.renewed.size() == 1 && !new_p3t_files(), "and unpacked once more");
    write(std::string(kThemeDir) + "/Flip/background.anim", "XMBA");
    check(open_moving(flip.moving, film) == nullptr, "a damaged background is refused");
    store("sdmc:/bad.p3t", {'n', 'o'});
    check(!import_p3t("sdmc:/bad.p3t", std::string(kThemeDir) + "/Bad").empty(), "another file is refused");
    // Damaged files may fail, but must not crash or hang.
    std::uint32_t seed = 1;
    const auto next = [&] { return seed = seed * 1664525u + 1013904223u, seed >> 8; };
    const sample::Bytes small = sample::theme({});
    for (int round = 0; round < 400; ++round) {
      sample::Bytes hurt = small;
      for (int i = 0; i < 12; ++i) hurt[next() % (i < 8 ? 1400 : hurt.size())] = static_cast<std::uint8_t>(next());
      if (round % 4 == 0) hurt.resize(next() % hurt.size());
      store("sdmc:/hurt.p3t", hurt);
      import_p3t("sdmc:/hurt.p3t", std::string(kThemeDir) + "/Hurt");
    }
    check(true, "400 damaged PS3 themes are survived");
    const sample::Bytes good = sample::scene();
    for (int round = 0; round < 200; ++round) {
      sample::Bytes hurt = good;
      for (int i = 0; i < 10; ++i) hurt[next() % (i < 7 ? 1800 : hurt.size())] = static_cast<std::uint8_t>(next());
      if (round % 4 == 0) hurt.resize(next() % hurt.size());
      store("sdmc:/hurt.p3t", sample::theme({}, round % 2 == 0 ? hurt : sample::packed_scene(hurt)));
      import_p3t("sdmc:/hurt.p3t", std::string(kThemeDir) + "/Hurt");
    }
    check(true, "200 damaged scenes are survived");
    const sample::Bytes models = sample::solid_scene();
    for (int round = 0; round < 150; ++round) {
      sample::Bytes hurt = models;
      for (int i = 0; i < 6; ++i) hurt[next() % hurt.size()] = static_cast<std::uint8_t>(next());
      // Most of the damage goes to the model and the script at the end.
      for (int i = 0; i < 4; ++i) hurt[hurt.size() - 1 - next() % 1300] = static_cast<std::uint8_t>(next());
      store("sdmc:/hurt.p3t", sample::theme({}, sample::packed_scene(hurt)));
      import_p3t("sdmc:/hurt.p3t", std::string(kThemeDir) + "/Hurt");
    }
    check(true, "150 damaged 3D scenes are survived");
    const std::string fine = contents(real.scene);
    for (int round = 0; round < 400; ++round) {
      std::string hurt = fine;
      for (int i = 0; i < 4; ++i) hurt[next() % (i < 2 ? 200 : hurt.size())] = static_cast<char>(next());
      write("sdmc:/hurt.scene", hurt);
      SceneData scene;
      SceneScript script;
      if (read_scene("sdmc:/hurt.scene", scene) && script.start(scene)) script.update(1.0);
    }
    check(true, "400 damaged scene files are survived");
    write(std::string(kThemeDir) + "/Moving.p3t", "");
    store("sdmc:/switch/SwitchXMB/Flip.p3t", sample::theme({}, sample::packed_scene(good)));
    std::remove((std::string(kThemeDir) + "/Moving.p3t").c_str());
  }

  test_page_heap();
  test_pictures();
  test_wallpapers();

  Library library;
  library.load();
  library.set_favorite(3, true);
  library.set_hidden(4, true);
  library.set_folder(1, "Гонки");
  library.set_folder(2, "RPG = лучшее");
  check(library.save(), "library is written");
  Library loaded;
  loaded.load();
  check(loaded.favorite(3) && loaded.hidden(4) && !loaded.hidden(3), "pins and hidden games survive");
  check(loaded.folder_of(1) == "Гонки" && loaded.folder_of(2) == "RPG = лучшее", "folders survive");
  check(loaded.rename_folder("Гонки", "Racing") && loaded.folder_of(1) == "Racing", "folder is renamed");
  check(!loaded.rename_folder("Racing", "RPG = лучшее"), "two folders cannot share a name");
  loaded.remove_folder("Racing");
  check(loaded.folder_of(1).empty() && loaded.folders().size() == 1, "removed folder frees its games");
  check(library.add_tab(" Вечер ") && library.add_tab("Вдвоём") && !library.add_tab("Вечер") && !library.add_tab(" "), "tabs have names of their own");
  library.set_tab_icon("Вечер", "xmb/star");
  library.set_on_tab("Вечер", "app:sdmc:/switch/a=b | c.nro", true);
  library.set_on_tab("Вечер", "0100000000000001", true);
  library.set_on_tab("Вечер", "0100000000000001", true);
  library.save();
  loaded.load();
  check(loaded.tabs().size() == 2 && loaded.tabs()[0].icon == "xmb/star" && loaded.tabs()[0].rows.size() == 2 &&
            loaded.tabs()[0].has("app:sdmc:/switch/a=b | c.nro") && loaded.tabs()[1].rows.empty(), "tabs survive");
  check(!loaded.rename_tab("Вечер", "Вдвоём") && loaded.rename_tab("Вечер", "Утро") && loaded.tabs()[0].rows.size() == 2, "a tab is renamed");
  loaded.set_on_tab("Утро", "0100000000000001", false);
  loaded.remove_tab("Вдвоём");
  check(loaded.tabs().size() == 1 && loaded.tabs()[0].rows.size() == 1, "tabs lose rows and go");
  loaded.load();
  loaded.remove_folder("Гонки");
  check(Library::clean_folder_name("  a\tb\n ").find('\n') == std::string::npos, "folder names are one line");

  check(compare_names("Игра 2", "игра 10") < 0, "numbers sort naturally");
  check(compare_names("абв", "ГДЕ") < 0, "Cyrillic ignores case");
  check(compare_names("Zelda", "Альфа") != 0, "scripts are ordered");
  std::vector<TitleInfo> list{title(1, "Б", 10, 5), title(2, "А", 30, 1), title(3, "В", 0, 9)};
  loaded.sort(list, 0);
  check(list[0].id == 3 && list[1].id == 2 && list[2].id == 1, "pinned first, then the latest");
  loaded.sort(list, 1);
  check(list[0].id == 3 && list[1].id == 2, "pinned first, then by name");

  for (int i = kSpanish; i < kLanguages; ++i) {
    set_language(i);
    const std::string text = tr("Настройки", "Settings");
    check(text != "Settings" && text != "Настройки", language_name(i));
  }
  check(std::string(tr("нет такого", "no such text")) == "no such text", "a missing translation is English");
  set_language(kGerman);
  const std::string applet = tr("", "\nSwitchXMB is running in applet mode. Hold R while starting any game to run it with full access.");
  check(applet[0] == '\n' && applet.find("Applet-Modus") != std::string::npos, "line breaks are read");
  const auto form = [](int language, unsigned long long n) {
    set_language(language);
    return plural(n);
  };
  check(form(kRussian, 21) == Plural::one && form(kRussian, 12) == Plural::many && form(kRussian, 22) == Plural::few,
        "Russian forms");
  check(form(kPolish, 1) == Plural::one && form(kPolish, 21) == Plural::many && form(kPolish, 34) == Plural::few &&
            form(kPolish, 13) == Plural::many, "Polish forms");
  check(form(kFrench, 0) == Plural::one && form(kEnglish, 0) == Plural::many, "French and English forms");
  set_language(kRussian);

  std::printf("RESULT  %d checks, %d failed\n", checks, failures);
  return failures == 0 ? 0 : 1;
}
