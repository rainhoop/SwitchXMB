// Headless render + navigation check for the Step 6 app screen
// (openxmb.switch_maxmb_app: xmb_app_screen = xmb_navigator + xmb_view).
//
// This is the Switch shell's XMB boundary: it owns the base columns from
// build_base_columns(), turns app_nav commands into navigator state, rebuilds
// the prepared xmb_view scene only in prepare() (outside the render pass) and
// renders the cached display list. The harness opens a hidden SDL/GLES 3.2
// window under Xvfb, drives the screen through:
//   base        Users -> Settings -> Photo -> Network -> TV/Video actions
//   custom      a drill folder grid (photo children), horizontal cell moves,
//               a plain drill folder (action children), nested drill and back
//   resize      viewport resize drops and re-prepares the scene
// and captures the rendered frames to PNG.
//
// Usage: maxmb_app_headless [--width N] [--height N] [--romfs DIR] [--out DIR]
//
// Under Xvfb this renders with Mesa llvmpipe (software rendering), not with
// Switch hardware. All animation times are fixed so runs are reproducible.

#include <SDL2/SDL.h>
#include <SDL2/SDL_image.h>
#include <GLES3/gl3.h>

#include "log.hpp"
#include "maxmb/xmb_layout.hpp"
#include "maxmb/xmb_model.hpp"

#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

import openxmb.switch_render;
import openxmb.switch_maxmb_app;

namespace {

using maxmb::app_nav;
using maxmb::app_nav_result;
using maxmb::base_columns_options;
using maxmb::icon_ref;
using maxmb::user_profile;
using maxmb::xmb_app_screen;
using maxmb::xmb_column;
using maxmb::xmb_item;
using maxmb::xmb_item_kind;
using openxmb::render::color;
using openxmb::render::rect;
using openxmb::render::renderer;

icon_ref sys_icon(std::string name) {
  icon_ref icon;
  icon.type = icon_ref::kind::sys;
  icon.path = std::move(name);
  return icon;
}

icon_ref art_icon(std::string path) {
  icon_ref icon;
  icon.type = icon_ref::kind::art;
  icon.path = std::move(path);
  return icon;
}

xmb_item make_item(xmb_item_kind kind, std::string title, icon_ref icon = {},
                   std::vector<xmb_item> children = {}) {
  xmb_item item;
  item.kind = kind;
  item.title = std::move(title);
  item.icon = std::move(icon);
  item.children = std::move(children);
  return item;
}

xmb_item make_action(std::string action, std::string title, icon_ref icon) {
  xmb_item item = make_item(xmb_item_kind::action, std::move(title),
                            std::move(icon));
  item.action = std::move(action);
  return item;
}

std::vector<xmb_column> build_custom_columns() {
  std::vector<xmb_column> columns;

  xmb_column users;
  users.id = "users";
  users.label = "Users";
  users.icon = sys_icon("tex_user.png");
  users.items.push_back(make_action("turnoff", "Turn Off System",
                                    sys_icon("icon_poweroff.png")));
  users.items.push_back(make_item(xmb_item_kind::new_user, "Create New User",
                                  sys_icon("icon_newuser.png")));
  columns.push_back(std::move(users));

  xmb_column game;
  game.id = "game";
  game.label = "Game";
  game.icon = sys_icon("tex_game.png");

  // Picture folder: photo children make the navigator treat it as a grid.
  xmb_item album = make_item(xmb_item_kind::drill, "Album",
                             art_icon("romfs:/icons/icon_files_folder.png"));
  for (int index = 0; index < 5; ++index) {
    xmb_item photo = make_item(
        xmb_item_kind::photo, "Photo " + std::to_string(index + 1),
        art_icon("romfs:/covers/cover_" + std::to_string(index) + ".png"));
    photo.sub = "2024-01-01\n10:00";
    album.children.push_back(std::move(photo));
  }
  game.items.push_back(std::move(album));

  // Plain folder: list of actions plus a nested drill folder.
  xmb_item tools = make_item(xmb_item_kind::drill, "Tools",
                             art_icon("romfs:/icons/icon_files_folder.png"));
  tools.sub = "3 Items";
  tools.children.push_back(make_action("photo_gallery", "Tool A",
                                       sys_icon("tex_photo.png")));
  xmb_item placeholder =
      make_item(xmb_item_kind::placeholder, "Tool B", sys_icon("tex_sysconf.png"));
  placeholder.sub = "Not implemented";
  tools.children.push_back(std::move(placeholder));
  xmb_item inside = make_item(xmb_item_kind::drill, "Inside Folder",
                              art_icon("romfs:/icons/icon_files_folder.png"));
  inside.children.push_back(make_action(
      "inet_browser", "Inside Tool", sys_icon("icon_browser.png")));
  tools.children.push_back(std::move(inside));
  game.items.push_back(std::move(tools));

  xmb_item youtube = make_action("youtube", "YouTube",
                                 art_icon("romfs:/covers/cover_5.png"));
  game.items.push_back(std::move(youtube));

  columns.push_back(std::move(game));
  return columns;
}

struct options {
  int width = 1280;
  int height = 720;
  std::string romfs = "switch/romfs";
  std::string out = ".";
};

struct image_stats {
  double mean = 0.0;
  double variance = 0.0;
  double nonblank = 0.0;
  std::uint32_t checksum = 0;
};

image_stats measure(const std::vector<unsigned char>& pixels) {
  image_stats out;
  std::uint64_t sum = 0;
  std::uint64_t sum_sq = 0;
  std::uint64_t nonblank = 0;
  for (std::size_t index = 0; index + 3 < pixels.size(); index += 4) {
    const unsigned char r = pixels[index];
    const unsigned char g = pixels[index + 1];
    const unsigned char b = pixels[index + 2];
    const unsigned char a = pixels[index + 3];
    const unsigned luma = (static_cast<unsigned>(r) * 77u +
                           static_cast<unsigned>(g) * 150u +
                           static_cast<unsigned>(b) * 29u) >>
                          8;
    sum += luma;
    sum_sq += static_cast<std::uint64_t>(luma) * luma;
    if (a != 0 && (r != 0 || g != 0 || b != 0)) ++nonblank;
    out.checksum = out.checksum * 16777619u + r;
    out.checksum = out.checksum * 16777619u + g;
    out.checksum = out.checksum * 16777619u + b;
  }
  const double count = static_cast<double>(pixels.size() / 4);
  out.mean = static_cast<double>(sum) / count;
  const double mean_sq = static_cast<double>(sum_sq) / count;
  out.variance = mean_sq - out.mean * out.mean;
  out.nonblank = static_cast<double>(nonblank) / count;
  return out;
}

std::string gl_string(GLenum name) {
  const GLubyte* value = glGetString(name);
  return value != nullptr ? reinterpret_cast<const char*>(value) : "(null)";
}

int drain_gl_errors() {
  int count = 0;
  while (glGetError() != GL_NO_ERROR) {
    if (++count > 64) break;
  }
  return count;
}

struct event_result {
  bool changed = false;
  bool drilled = false;
  bool has_action = false;
  bool launch_title = false;
  bool user_row = false;
  bool new_user_row = false;
  std::string action;
  std::uint64_t title_id = 0;
};

event_result to_event(const app_nav_result& result) {
  event_result out;
  out.changed = result.changed;
  out.drilled = result.drilled;
  out.has_action = result.has_action;
  out.launch_title = result.launch_title;
  out.user_row = result.user_row;
  out.new_user_row = result.new_user_row;
  out.action = result.action;
  out.title_id = result.title_id;
  return out;
}

class harness {
 public:
  bool init(const options& opts) {
    options_ = opts;
    unlink("romfs:");
    rmdir("romfs:");
    if (symlink(options_.romfs.c_str(), "romfs:") != 0) {
      log_line("[test] symlink(%s, romfs:) failed: %s", options_.romfs.c_str(),
               std::strerror(errno));
      return false;
    }

    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
      log_line("[test] SDL_Init failed: %s", SDL_GetError());
      return false;
    }
    sdl_ready_ = true;
    IMG_Init(IMG_INIT_PNG);

    SDL_GL_SetAttribute(SDL_GL_CONTEXT_EGL, 1);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK,
                        SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 0);

    window_ = SDL_CreateWindow("MaXMB app screen headless", 0, 0,
                               options_.width, options_.height,
                               SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    if (window_ == nullptr) {
      SDL_GL_SetAttribute(SDL_GL_CONTEXT_EGL, 0);
      window_ = SDL_CreateWindow("MaXMB app screen headless", 0, 0,
                                 options_.width, options_.height,
                                 SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    }
    if (window_ == nullptr) {
      log_line("[test] SDL_CreateWindow failed: %s", SDL_GetError());
      return false;
    }
    context_ = SDL_GL_CreateContext(window_);
    if (context_ == nullptr) {
      log_line("[test] GLES context failed: %s", SDL_GetError());
      return false;
    }
    if (SDL_GL_MakeCurrent(window_, context_) != 0) {
      log_line("[test] SDL_GL_MakeCurrent failed: %s", SDL_GetError());
      return false;
    }
    SDL_GL_GetDrawableSize(window_, &window_width_, &window_height_);
    if (window_width_ <= 0 || window_height_ <= 0) {
      window_width_ = options_.width;
      window_height_ = options_.height;
    }
    width_ = window_width_;
    height_ = window_height_;
    log_line("[test] drawable %dx%d", width_, height_);
    log_line("[test] GL_VENDOR=%s", gl_string(GL_VENDOR).c_str());
    log_line("[test] GL_RENDERER=%s", gl_string(GL_RENDERER).c_str());
    log_line("[test] GL_VERSION=%s", gl_string(GL_VERSION).c_str());
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);

    if (!renderer_.initialize()) {
      log_line("[test] renderer initialize failed");
      return false;
    }
    if (!app_.initialize(renderer_, width_, height_)) {
      log_line("[test] xmb_app_screen initialize failed");
      return false;
    }
    log_line("[test] xmb_app_screen initialized %dx%d", width_, height_);
    return true;
  }

  bool run() {
    const bool base_ok = run_base_columns();
    const bool custom_ok = run_custom_fixture();
    const bool actions_ok = run_remaining_actions();
    const bool resize_ok = run_resize();
    const bool texture_ok =
        expect("custom fixture textures all resolve (no missing files)",
               custom_missing_ == 0);
    const bool text_ok =
        expect("every shaped text cache entry prepared (no failures)",
               app_.text_prepare_failures() == 0);
    log_line("[test] summary: textures_loaded=%d textures_missing=%d "
             "text_cache=%d text_failures=%d custom_missing=%d frames=%d "
             "gl_errors=%d image_errors=%d",
             app_.textures_loaded(), app_.textures_missing(),
             app_.text_cache_size(), app_.text_prepare_failures(),
             custom_missing_, frames_, gl_error_events_, image_errors_);
    const bool ok = base_ok && custom_ok && actions_ok && resize_ok &&
                    texture_ok && text_ok && image_errors_ == 0 &&
                    gl_error_events_ == 0 && app_failures_ == 0;
    log_line("[test] exit after %d frames, gl errors: %d", frames_,
             gl_error_events_);
    log_line("[test] result: %s (image_errors=%d app_failures=%d gl_errors=%d)",
             ok ? "PASS" : "FAIL", image_errors_, app_failures_,
             gl_error_events_);
    return ok;
  }

  ~harness() {
    app_.shutdown(renderer_);
    renderer_.shutdown();
    if (context_ != nullptr) SDL_GL_DeleteContext(context_);
    if (window_ != nullptr) SDL_DestroyWindow(window_);
    IMG_Quit();
    if (sdl_ready_) SDL_Quit();
  }

 private:
  bool expect(const char* name, bool condition) {
    if (!condition) {
      ++app_failures_;
      log_line("[test] FAIL %s", name);
    } else {
      log_line("[test] PASS %s", name);
    }
    return condition;
  }

  std::vector<xmb_column> base_columns(bool media = false) const {
    base_columns_options column_options;
    column_options.logged_in_once = true;
    column_options.media_categories = media;
    column_options.users.push_back(user_profile{"Player One", ""});
    column_options.installed_titles = {
        {0x0100000000000002ULL, "Zelda Test", "Nintendo",
         "romfs:/covers/cover_0.png"},
        {0x0100000000000001ULL, "Alpha Test", "", ""},
    };
    return maxmb::build_base_columns(column_options);
  }

  bool prepare_scene(const char* label) {
    const bool ok = app_.prepare(renderer_);
    log_line("[test] prepare %s: ok=%d dirty=%d ready=%d level=%zu "
             "category=%d id=%s row=%d/%d icons=%d texts=%d textures=%d/%d "
             "text_cache=%d text_failures=%d",
             label, ok ? 1 : 0, app_.scene_dirty() ? 1 : 0,
             app_.scene_ready() ? 1 : 0, app_.level_count(),
             app_.selected_category() + 1,
             current_column_id().c_str(), app_.selected_row() + 1,
             app_.row_count(), app_.prepared_icon_count(),
             app_.prepared_text_count(), app_.textures_loaded(),
             app_.textures_missing(), app_.text_cache_size(),
             app_.text_prepare_failures());
    if (!ok || app_.scene_dirty() || !app_.scene_ready()) {
      ++app_failures_;
      log_line("[test] FAIL prepare %s did not produce a clean scene", label);
      return false;
    }
    return true;
  }

  std::string current_column_id() const {
    const xmb_column* column = app_.current_column();
    return column != nullptr ? column->id : "?";
  }

  std::string selected_title() const {
    const xmb_item* item = app_.selected_item();
    return item != nullptr ? item->title : "";
  }

  bool navigate(app_nav command, int repeat_count = 0) {
    last_ = to_event(app_.navigate(command, repeat_count));
    return last_.changed;
  }

  event_result activate() {
    last_ = to_event(app_.navigate(app_nav::activate));
    return last_;
  }

  bool render_frame(double time_seconds, const std::string& path,
                    std::uint32_t* checksum_out = nullptr) {
    (void)drain_gl_errors();
    renderer_.begin_frame(width_, height_, true, color{0.0f, 0.0f, 0.0f, 1.0f});
    renderer_.draw_gradient(
        rect{0.0f, 0.0f, static_cast<float>(width_),
             static_cast<float>(height_)},
        color{0.24f, 0.17f, 0.32f, 1.0f}, color{0.04f, 0.05f, 0.11f, 1.0f});
    app_.render(renderer_, time_seconds);
    renderer_.end_frame();
    ++frames_;
    return capture(path, checksum_out);
  }

  bool capture(const std::string& path, std::uint32_t* checksum_out) {
    std::vector<unsigned char> pixels(static_cast<std::size_t>(width_) *
                                      static_cast<std::size_t>(height_) * 4u);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, width_, height_, GL_RGBA, GL_UNSIGNED_BYTE,
                 pixels.data());
    const int errors = drain_gl_errors();
    gl_error_events_ += errors;
    const image_stats measured = measure(pixels);
    if (checksum_out != nullptr) {
      *checksum_out = measured.checksum;
    }
    const bool ok = errors == 0 && measured.nonblank >= 0.01 &&
                    measured.variance > 1.0;
    if (!ok) {
      ++image_errors_;
      log_line("[test] capture FAILED %s: gl_errors=%d nonblank=%.3f "
               "variance=%.2f",
               path.c_str(), errors, measured.nonblank, measured.variance);
    }
    std::vector<unsigned char> flipped(pixels.size());
    const std::size_t stride = static_cast<std::size_t>(width_) * 4u;
    for (int y = 0; y < height_; ++y) {
      std::memcpy(flipped.data() + static_cast<std::size_t>(y) * stride,
                  pixels.data() +
                      static_cast<std::size_t>(height_ - 1 - y) * stride,
                  stride);
    }
    SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormatFrom(
        flipped.data(), width_, height_, 32, static_cast<int>(stride),
        SDL_PIXELFORMAT_RGBA32);
    if (surface == nullptr) {
      ++image_errors_;
      log_line("[test] SDL_CreateRGBSurfaceWithFormatFrom failed: %s",
               SDL_GetError());
      SDL_GL_SwapWindow(window_);
      return false;
    }
    const int saved = IMG_SavePNG(surface, path.c_str());
    SDL_FreeSurface(surface);
    if (saved != 0) {
      ++image_errors_;
      log_line("[test] IMG_SavePNG(%s) failed: %s", path.c_str(),
               IMG_GetError());
      SDL_GL_SwapWindow(window_);
      return false;
    }
    log_line("[test] capture %s %dx%d mean=%.1f variance=%.1f nonblank=%.3f "
             "checksum=%08x",
             path.c_str(), width_, height_, measured.mean, measured.variance,
             measured.nonblank, measured.checksum);
    SDL_GL_SwapWindow(window_);
    return ok;
  }

  bool run_base_columns() {
    bool ok = true;
    app_.set_columns(base_columns());
    ok = expect("set_columns(base) marks the scene dirty",
                app_.scene_dirty() && !app_.scene_ready()) &&
         ok;
    ok = prepare_scene("base users") && ok;
    ok = expect("base starts on Users category", app_.selected_category() == 0 &&
                                                     current_column_id() == "users") &&
         ok;
    ok = expect("Users has Turn Off, Create New User and one profile row",
                app_.row_count() == 3) &&
         ok;
    ok = expect("base users textures resolve",
                app_.textures_missing() == 0) &&
         ok;
    const std::string res = std::to_string(width_) + "x" + std::to_string(height_);
    ok = render_frame(0.0, options_.out + "/xmb_app_users_" + res + ".png") && ok;

    event_result turnoff = activate();
    ok = expect("Turn Off System reports action turnoff",
                turnoff.has_action && turnoff.action == "turnoff" &&
                    !turnoff.changed && !turnoff.drilled) &&
         ok;

    ok = expect("vertical_next selects Create New User",
                navigate(app_nav::vertical_next) &&
                    selected_title() == "Create New User" && app_.scene_dirty()) &&
         ok;
    ok = prepare_scene("users create row") && ok;
    event_result create = activate();
    ok = expect("Create New User reports new_user_row",
                create.new_user_row && !create.has_action && !create.changed) &&
         ok;

    ok = expect("vertical_next selects the profile row",
                navigate(app_nav::vertical_next) &&
                    selected_title() == "Player One") &&
         ok;
    event_result user = activate();
    ok = expect("profile row reports user_row",
                user.user_row && !user.has_action && !user.changed) &&
         ok;
    ok = expect("vertical_next stops at the last Users row",
                !navigate(app_nav::vertical_next)) &&
         ok;

    ok = expect("category_next moves Users -> Settings",
                navigate(app_nav::category_next) && current_column_id() == "settings") &&
         ok;
    ok = prepare_scene("base settings") && ok;
    ok = expect("Settings column is empty in Step 6 (no Settings tree yet)",
                app_.row_count() == 0) &&
         ok;
    ok = render_frame(0.0, options_.out + "/xmb_app_settings_" + res + ".png") && ok;
    event_result empty = activate();
    ok = expect("activate on an empty column is a no-op",
                !empty.has_action && !empty.changed && !empty.drilled &&
                    !empty.launch_title && !empty.user_row &&
                    !empty.new_user_row) &&
         ok;

    ok = expect("media hidden by default: Settings -> TV/Video Services",
                navigate(app_nav::category_next) &&
                    current_column_id() == "tvvideo") &&
         ok;
    ok = expect("category_next moves TV/Video Services -> Game",
                navigate(app_nav::category_next) &&
                    current_column_id() == "game") &&
         ok;
    ok = prepare_scene("base game") && ok;
    ok = expect("Game column lists installed titles sorted naturally",
                app_.row_count() == 2 && selected_title() == "Alpha Test") &&
         ok;
    const xmb_item* alpha = app_.selected_item();
    ok = expect("title without icon uses the no-icon placeholder",
                alpha != nullptr && alpha->sub.empty() &&
                    alpha->icon.no_icon && alpha->icon.path.empty() &&
                    alpha->application_id == 0x0100000000000001ULL &&
                    app_.textures_missing() == 0) &&
         ok;
    ok = render_frame(0.0, options_.out + "/xmb_app_game_" + res + ".png") && ok;

    ok = expect("vertical_next selects Zelda Test",
                navigate(app_nav::vertical_next) &&
                    selected_title() == "Zelda Test") &&
         ok;
    const xmb_item* zelda = app_.selected_item();
    ok = expect("installed title row carries author and cached icon art",
                zelda != nullptr && zelda->sub == "Nintendo" &&
                    !zelda->icon.no_icon &&
                    zelda->icon.path == "romfs:/covers/cover_0.png" &&
                    zelda->application_id == 0x0100000000000002ULL) &&
         ok;
    ok = prepare_scene("base game row") && ok;
    event_result launch = activate();
    ok = expect("installed title row reports launch_title with its id",
                launch.launch_title &&
                    launch.title_id == 0x0100000000000002ULL &&
                    !launch.changed && !launch.has_action && !launch.drilled &&
                    selected_title() == "Zelda Test") &&
         ok;
    ok = expect("vertical_next stops at the last Game row",
                !navigate(app_nav::vertical_next)) &&
         ok;
    ok = expect("category_next moves Game -> Network",
                navigate(app_nav::category_next) &&
                    current_column_id() == "network" &&
                    selected_title() == "Online Instruction Manuals") &&
         ok;

    app_.set_columns(base_columns(true));
    ok = expect("media_categories flag restores Photo after Settings",
                navigate(app_nav::category_next) &&
                    current_column_id() == "settings" &&
                    navigate(app_nav::category_next) &&
                    current_column_id() == "photo") &&
         ok;
    ok = expect("Photo first row is Search for Media Servers (placeholder)",
                selected_title() == "Search for Media Servers") &&
         ok;
    ok = expect("vertical_next selects Photo Gallery",
                navigate(app_nav::vertical_next) &&
                    selected_title() == "Photo Gallery") &&
         ok;
    ok = prepare_scene("base photo gallery") && ok;
    ok = render_frame(0.0, options_.out + "/xmb_app_photo_" + res + ".png") && ok;
    event_result gallery = activate();
    ok = expect("Photo Gallery reports action photo_gallery",
                gallery.has_action && gallery.action == "photo_gallery" &&
                    !gallery.changed && !gallery.launch_title) &&
         ok;
    return ok;
  }

  bool run_custom_fixture() {
    bool ok = true;
    const std::string res = std::to_string(width_) + "x" + std::to_string(height_);
    app_.set_columns(build_custom_columns());
    ok = expect("set_columns(custom) resets to Users and marks dirty",
                app_.selected_category() == 0 && app_.scene_dirty()) &&
         ok;
    ok = prepare_scene("custom users") && ok;
    ok = expect("custom category_next moves to Game",
                navigate(app_nav::category_next) && current_column_id() == "game") &&
         ok;
    ok = prepare_scene("custom game") && ok;

    ok = expect("Game starts on the Album folder row",
                selected_title() == "Album") &&
         ok;
    event_result drill = activate();
    ok = expect("activate drills into Album: grid level 2",
                drill.drilled && drill.changed && app_.level_count() == 2 &&
                    app_.current_is_grid() && app_.selected_row() == 0 &&
                    app_.scene_dirty()) &&
         ok;
    ok = prepare_scene("custom grid") && ok;
    custom_missing_ = app_.textures_missing();
    ok = expect("custom grid fixture resolves every texture",
                custom_missing_ == 0) &&
         ok;

    std::uint32_t grid_checksum = 0;
    ok = render_frame(0.0, options_.out + "/xmb_app_grid_" + res + ".png",
                      &grid_checksum) &&
         ok;
    std::uint32_t glow_checksum = 0;
    ok = render_frame(1.7, options_.out + "/xmb_app_grid_glow_" + res + ".png",
                      &glow_checksum) &&
         ok;
    ok = expect("grid glow pulse frame differs from grid t=0",
                grid_checksum != glow_checksum) &&
         ok;

    ok = expect("horizontal next moves one grid cell (same category)",
                navigate(app_nav::category_next) && current_column_id() == "game" &&
                    app_.selected_category() == 1 && app_.level_count() == 2 &&
                    app_.selected_row() == 1) &&
         ok;
    ok = prepare_scene("custom grid cell 1") && ok;
    ok = expect("horizontal previous moves back to grid cell 0",
                navigate(app_nav::category_previous) && app_.selected_row() == 0) &&
         ok;

    event_result back = to_event(app_.navigate(app_nav::back));
    ok = expect("back leaves the grid level (level 1, Album selected)",
                back.changed && !back.drilled && app_.level_count() == 1 &&
                    !app_.current_is_grid() && selected_title() == "Album") &&
         ok;
    event_result root_back = to_event(app_.navigate(app_nav::back));
    ok = expect("back at root reports unchanged",
                !root_back.changed && app_.level_count() == 1) &&
         ok;

    ok = expect("vertical_next selects Tools folder",
                navigate(app_nav::vertical_next) && selected_title() == "Tools") &&
         ok;
    event_result tools = activate();
    ok = expect("activate drills into Tools list (level 2, not grid)",
                tools.drilled && tools.changed && app_.level_count() == 2 &&
                    !app_.current_is_grid() && selected_title() == "Tool A" &&
                    app_.row_count() == 3) &&
         ok;
    ok = prepare_scene("custom tools") && ok;
    ok = render_frame(0.0, options_.out + "/xmb_app_drilled_" + res + ".png") && ok;

    event_result tool_a = activate();
    ok = expect("Tool A action row reports photo_gallery without changing state",
                tool_a.has_action && tool_a.action == "photo_gallery" &&
                    !tool_a.changed && !tool_a.drilled) &&
         ok;

    ok = expect("vertical_next selects Tool B placeholder",
                navigate(app_nav::vertical_next) && selected_title() == "Tool B") &&
         ok;
    event_result tool_b = activate();
    ok = expect("placeholder row activate is a no-op",
                !tool_b.has_action && !tool_b.changed && !tool_b.drilled &&
                    !tool_b.user_row && !tool_b.new_user_row) &&
         ok;

    ok = expect("vertical_next selects Inside Folder drill",
                navigate(app_nav::vertical_next) &&
                    selected_title() == "Inside Folder") &&
         ok;
    event_result nested = activate();
    ok = expect("activate drills into nested folder (level 3)",
                nested.drilled && app_.level_count() == 3 &&
                    selected_title() == "Inside Tool") &&
         ok;
    ok = prepare_scene("custom nested folder") && ok;
    event_result inside_tool = activate();
    ok = expect("nested action row reports inet_browser",
                inside_tool.has_action && inside_tool.action == "inet_browser") &&
         ok;

    event_result back1 = to_event(app_.navigate(app_nav::back));
    event_result back2 = to_event(app_.navigate(app_nav::back));
    ok = expect("two backs return to the Game root (level 1, Tools selected)",
                back1.changed && back2.changed && app_.level_count() == 1 &&
                    selected_title() == "Tools") &&
         ok;
    ok = expect("category_previous returns to Users",
                navigate(app_nav::category_previous) &&
                    current_column_id() == "users") &&
         ok;
    ok = prepare_scene("custom users again") && ok;
    return ok;
  }

  bool run_remaining_actions() {
    bool ok = true;
    app_.set_columns(base_columns());
    if (!prepare_scene("base actions start")) {
      return false;
    }
    bool reached = false;
    for (int step = 0; step < 20; ++step) {
      if (current_column_id() == "tvvideo") {
        reached = true;
        break;
      }
      if (!navigate(app_nav::category_next)) {
        break;
      }
    }
    ok = expect("category_next reaches TV/Video Services", reached) && ok;
    if (!reached) {
      return false;
    }
    ok = prepare_scene("base tv/video") && ok;
    log_line("[test] tv/video textures_missing=%d (desktop YouTube art path "
             "is not bundled; expected 1)",
             app_.textures_missing());
    ok = expect("TV/Video adds only the expected missing desktop YouTube art",
                app_.textures_missing() == 1) &&
         ok;
    ok = expect("vertical_next selects YouTube",
                navigate(app_nav::vertical_next) &&
                    selected_title() == "YouTube") &&
         ok;
    ok = prepare_scene("base youtube row") && ok;
    event_result youtube = activate();
    ok = expect("YouTube reports action youtube",
                youtube.has_action && youtube.action == "youtube" &&
                    !youtube.changed) &&
         ok;

    reached = false;
    for (int step = 0; step < 20; ++step) {
      if (current_column_id() == "network") {
        reached = true;
        break;
      }
      if (!navigate(app_nav::category_next)) {
        break;
      }
    }
    ok = expect("category_next reaches Network", reached) && ok;
    if (!reached) {
      return false;
    }
    ok = prepare_scene("base network") && ok;

    bool found_browser = false;
    for (int step = 0; step < 12; ++step) {
      const xmb_item* item = app_.selected_item();
      if (item != nullptr && item->action == "inet_browser") {
        found_browser = true;
        break;
      }
      if (!navigate(app_nav::vertical_next)) {
        break;
      }
    }
    ok = expect("Network rows include Internet Browser", found_browser) && ok;
    if (found_browser) {
      event_result browser = activate();
      ok = expect("Internet Browser reports action inet_browser",
                  browser.has_action && browser.action == "inet_browser") &&
           ok;
      ok = expect("vertical_next selects Internet Search",
                  navigate(app_nav::vertical_next) &&
                      selected_title() == "Internet Search") &&
           ok;
      event_result search = activate();
      ok = expect("Internet Search reports action inet_search",
                  search.has_action && search.action == "inet_search") &&
           ok;
    }
    return ok;
  }

  bool run_resize() {
    bool ok = true;
    app_.set_columns(build_custom_columns());
    if (!prepare_scene("resize start")) {
      return false;
    }
    ok = expect("same-size resize keeps the scene clean",
                !(app_.resize(width_, height_), app_.scene_dirty())) &&
         ok;

    app_.resize(640, 360);
    width_ = 640;
    height_ = 360;
    ok = expect("resize marks the view dirty and drops the prepared scene",
                app_.scene_dirty() && !app_.scene_ready() &&
                    app_.width() == 640 && app_.height() == 360) &&
         ok;
    ok = prepare_scene("resize 640x360") && ok;
    ok = render_frame(0.0, options_.out + "/xmb_app_resize_640x360.png") && ok;

    app_.resize(window_width_, window_height_);
    width_ = window_width_;
    height_ = window_height_;
    ok = expect("resize back marks the view dirty",
                app_.scene_dirty() && !app_.scene_ready()) &&
         ok;
    ok = prepare_scene("resize back") && ok;
    const std::string res = std::to_string(width_) + "x" + std::to_string(height_);
    ok = render_frame(0.0, options_.out + "/xmb_app_resize_" + res + ".png") && ok;
    return ok;
  }

  options options_;
  SDL_Window* window_ = nullptr;
  SDL_GLContext context_ = nullptr;
  bool sdl_ready_ = false;
  int window_width_ = 0;
  int window_height_ = 0;
  int width_ = 0;
  int height_ = 0;
  renderer renderer_;
  xmb_app_screen app_;
  event_result last_;
  int frames_ = 0;
  int image_errors_ = 0;
  int app_failures_ = 0;
  int gl_error_events_ = 0;
  int custom_missing_ = -1;
};

}  // namespace

int main(int argc, char** argv) {
  options opts;
  for (int index = 1; index < argc; ++index) {
    const std::string_view arg(argv[index]);
    auto next = [&]() -> const char* {
      return index + 1 < argc ? argv[++index] : nullptr;
    };
    if (arg == "--width" || arg == "--height") {
      const char* value = next();
      const int parsed = value != nullptr ? std::atoi(value) : 0;
      if (parsed <= 0) {
        std::fprintf(stderr, "[test] invalid %.*s value\n",
                     static_cast<int>(arg.size()), arg.data());
        return 2;
      }
      if (arg == "--width") {
        opts.width = parsed;
      } else {
        opts.height = parsed;
      }
    } else if (arg == "--romfs") {
      const char* value = next();
      if (value == nullptr) return 2;
      opts.romfs = value;
    } else if (arg == "--out") {
      const char* value = next();
      if (value == nullptr) return 2;
      opts.out = value;
    } else if (arg == "--help") {
      std::printf("usage: %s [--width N] [--height N] [--romfs DIR] "
                  "[--out DIR]\n",
                  argv[0]);
      return 0;
    } else {
      std::fprintf(stderr, "[test] unknown argument %.*s\n",
                   static_cast<int>(arg.size()), arg.data());
      return 2;
    }
  }

  harness runner;
  if (!runner.init(opts)) return 1;
  return runner.run() ? 0 : 1;
}
