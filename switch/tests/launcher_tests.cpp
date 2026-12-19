// Unit tests for the launcher's data: settings file, library, name order.
// Runs in an empty directory that has a `sdmc:` folder.

#include "launcher/library.hpp"
#include "launcher/p3t.hpp"
#include "launcher/settings.hpp"
#include "launcher/theme.hpp"
#include "sample_p3t.hpp"

#include <atomic>
#include <cmath>
#include "paths.hpp"

#include <sys/stat.h>

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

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

}  // namespace

int main() {
  using namespace xmb;
  mkdir("sdmc:/switch", 0777);
  mkdir(kLegacyDir, 0777);
  const std::string config = std::string(kDataDir) + "/config.txt";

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
  write(config, "color=999\nsort=abc\nstatus_style=-5\nnonsense\n=\nrender_scale=1\n");
  Settings broken;
  load_settings(broken);
  check(broken.color >= -1 && broken.color <= 17, "colour is kept in range");
  check(broken.sort == 0, "non-numeric value falls back");
  check(broken.status_style >= 0 && broken.status_style <= 2, "style is kept in range");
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
  const Theme read = load_theme(folder, true);
  check(read.name == made.name && read.has_colors && !read.has_wave, "theme is written and read");
  check(read.waves == 2 && read.speed == 50 && read.panels == 1 && read.status == 2 &&
            read.icon_set == made.icon_set,
        "theme keeps its settings");
  check(std::abs(read.bottom[1] - 0.6f) < 0.01f, "theme keeps its colours");
  write(folder + "/theme.txt", "name=Old\nwaves=petals\n");
  check(load_theme(folder, true).waves == 11, "wave names of 1.3 still work");
  write(folder + "/theme.txt", "top=#12\nbottom=red\nwaves=lava\nspeed=9999\n=\n");
  const Theme bad = load_theme(folder, true);
  check(!bad.has_colors && bad.waves == -1 && bad.speed == 200, "a damaged theme is harmless");
  check(load_theme("sdmc:/nowhere", true).path.empty(), "a missing theme is no theme");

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
    const Theme ps3 = load_theme(at, true);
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
    const Theme moving = load_theme(std::string(kThemeDir) + "/Moving", false);
    check(moving.name == "Sample" && moving.picture.empty() && moving.waves == 0,
          "a moving theme gets the wave instead of its scene");
    const auto scene_to = [&](const char* name, const sample::Bytes& scene) {
      store("sdmc:/scene.p3t", sample::theme({}, scene));
      const std::string folder = std::string(kThemeDir) + "/" + name;
      check(import_p3t("sdmc:/scene.p3t", folder).empty(), "a dynamic theme opens");
      return load_theme(folder, false);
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
    check(solid.moving.empty() && solid.waves == 0, "a 3D scene is left out");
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
    write(std::string(kThemeDir) + "/Moving.p3t", "");
    store("sdmc:/switch/SwitchXMB/Flip.p3t", sample::theme({}, sample::packed_scene(good)));
    std::remove((std::string(kThemeDir) + "/Moving.p3t").c_str());
  }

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
  check(Library::clean_folder_name("  a\tb\n ").find('\n') == std::string::npos, "folder names are one line");

  check(compare_names("Игра 2", "игра 10") < 0, "numbers sort naturally");
  check(compare_names("абв", "ГДЕ") < 0, "Cyrillic ignores case");
  check(compare_names("Zelda", "Альфа") != 0, "scripts are ordered");
  std::vector<TitleInfo> list{title(1, "Б", 10, 5), title(2, "А", 30, 1), title(3, "В", 0, 9)};
  loaded.sort(list, 0);
  check(list[0].id == 3 && list[1].id == 2 && list[2].id == 1, "pinned first, then the latest");
  loaded.sort(list, 1);
  check(list[0].id == 3 && list[1].id == 2, "pinned first, then by name");

  std::printf("RESULT  %d checks, %d failed\n", checks, failures);
  return failures == 0 ? 0 : 1;
}
