// Headless render check for the MaXMB XMB view (xmb_view + xmb_view_model).
//
// Standalone harness (not the legacy xmb_headless): it opens its own hidden
// SDL/GLES 3.2 window under Xvfb, initializes the renderer and xmb_view, and
// captures a handful of MaXMB view fixtures to PNG:
//   root      game column with a selected game, rows, folders, avatar, labels
//   drilled   photo column drilled into a folder: anchor, back arrow, ghosts
//   grid      photo folder shown as the picture grid (selected frame + label)
//   grid_glow the same grid at t = 1.7 s (grid highlight pulse at its peak)
//   panel     Network column with the content-information panel open
//
// Usage: maxmb_view_headless [--width N] [--height N] [--romfs DIR] [--out DIR]
//
// Under Xvfb this renders with Mesa llvmpipe (software rendering), not with
// Switch hardware. All animation times are fixed so runs are reproducible.

#include <SDL2/SDL.h>
#include <SDL2/SDL_image.h>
#include <GLES3/gl3.h>

#include "log.hpp"
#include "maxmb/xmb_view_model.hpp"

#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

import openxmb.switch_render;
import openxmb.switch_maxmb_view;

namespace {

using maxmb::icon_ref;
using maxmb::item_kind;
using maxmb::view_options;
using maxmb::xmb_column;
using maxmb::xmb_item;
using maxmb::xmb_item_kind;
using maxmb::xmb_navigator;
using maxmb::xmb_view;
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

icon_ref folder_icon(item_kind folder) {
  icon_ref icon;
  icon.type = icon_ref::kind::folder;
  icon.folder = folder;
  return icon;
}

icon_ref avatar_icon(std::string path = {}) {
  icon_ref icon;
  icon.type = icon_ref::kind::avatar;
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

xmb_column make_column(std::string id, std::string label, icon_ref icon,
                       std::vector<xmb_item> items = {}) {
  xmb_column column;
  column.id = std::move(id);
  column.label = std::move(label);
  column.icon = std::move(icon);
  column.items = std::move(items);
  return column;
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

void add_photo_album(std::vector<xmb_item>& photos) {
  for (int i = 0; i < 30; ++i) {
    xmb_item photo = make_item(
        xmb_item_kind::photo, "Photo " + std::to_string(i + 1),
        art_icon("romfs:/covers/cover_" + std::to_string(i % 8) + ".png"));
    photo.sub = "2024-01-01\n10:00";
    photos.push_back(std::move(photo));
  }
}

std::vector<xmb_column> build_columns() {
  std::vector<xmb_column> columns;

  {
    std::vector<xmb_item> items;
    items.push_back(make_item(xmb_item_kind::action, "Turn Off System",
                                     sys_icon("tex_user.png")));
    columns.push_back(make_column(
        "users", "Users", sys_icon("tex_user.png"), std::move(items)));
  }
  {
    std::vector<xmb_item> items;
    xmb_item game0 = make_item(
        xmb_item_kind::game, "The Legend of XMB",
        art_icon("romfs:/covers/cover_0.png"));
    game0.pre = "PS3";
    game0.sub = "Version 1.00\nAction Adventure";
    items.push_back(std::move(game0));
    items.push_back(make_item(xmb_item_kind::game, "Second Game",
                                     art_icon("romfs:/covers/cover_1.png")));
    items.push_back(make_item(xmb_item_kind::game, "No Cover Game",
                                     art_icon("")));
    xmb_item section_game = make_item(
        xmb_item_kind::game, "Homebrew Tool",
        art_icon("romfs:/covers/cover_2.png"));
    section_game.section_item = true;
    items.push_back(std::move(section_game));
    {
      xmb_item folder = make_item(xmb_item_kind::drill, "Soundtracks",
                                         folder_icon(item_kind::music));
      folder.sub = "24 Tracks";
      items.push_back(std::move(folder));
    }
    {
      xmb_item folder = make_item(xmb_item_kind::drill, "Screenshots",
                                         folder_icon(item_kind::photo));
      folder.sub = "12 Images";
      items.push_back(std::move(folder));
    }
    {
      xmb_item video = make_item(xmb_item_kind::video, "Opening",
                                        art_icon("romfs:/covers/cover_3.png"));
      video.sub = "0:45";
      items.push_back(std::move(video));
    }
    items.push_back(
        make_item(xmb_item_kind::user, "Player One", avatar_icon()));
    items.push_back(make_item(xmb_item_kind::photo, "Avatar Photo",
                                     art_icon("romfs:/covers/cover_4.png")));
    items.push_back(make_item(xmb_item_kind::music, "Theme Song",
                                     art_icon("romfs:/covers/cover_5.png")));
    {
      xmb_item youtube = make_item(xmb_item_kind::action, "YouTube",
                                          art_icon("romfs:/covers/cover_6.png"));
      youtube.icon.game_art = true;
      youtube.icon.art_class = "yt-art";
      items.push_back(std::move(youtube));
    }
    items.push_back(make_item(xmb_item_kind::action, "Nothing", {}));
    columns.push_back(make_column(
        "game", "Game", sys_icon("tex_game.png"), std::move(items)));
  }
  {
    std::vector<xmb_item> items;
    items.push_back(make_item(xmb_item_kind::action, "Media Servers",
                                     sys_icon("icon_mediaserver_search.png")));
    {
      std::vector<xmb_item> photos;
      add_photo_album(photos);
      items.push_back(make_item(xmb_item_kind::drill, "Album",
                                       folder_icon(item_kind::photo),
                                       std::move(photos)));
    }
    {
      std::vector<xmb_item> tools;
      tools.push_back(make_item(xmb_item_kind::action, "Tool A",
                                       sys_icon("tex_game.png")));
      tools.push_back(make_item(xmb_item_kind::action, "Tool B", {}));
      std::vector<xmb_item> inside;
      inside.push_back(make_item(xmb_item_kind::action, "Inside Tool",
                                        sys_icon("tex_photo.png")));
      tools.push_back(make_item(xmb_item_kind::drill, "Tool Folder",
                                       folder_icon(item_kind::photo),
                                       std::move(inside)));
      items.push_back(make_item(xmb_item_kind::drill, "Tools",
                                       folder_icon(item_kind::game),
                                       std::move(tools)));
    }
    {
      xmb_item gallery = make_item(xmb_item_kind::action,
                                          "Photo Gallery",
                                          sys_icon("photo_gallery.png"));
      gallery.sub =
          "Create a space to enjoy and enhance your photos.\nTurn the photos "
          "on your system into great albums in minutes.";
      gallery.background = "bg.png";
      items.push_back(std::move(gallery));
    }
    columns.push_back(make_column(
        "photo", "Photo", sys_icon("tex_photo.png"), std::move(items)));
  }
  {
    std::vector<xmb_item> items;
    items.push_back(make_item(xmb_item_kind::action, "Playlists",
                                     sys_icon("icon_playlist.png")));
    {
      xmb_item folder = make_item(xmb_item_kind::drill, "Albums",
                                         folder_icon(item_kind::music));
      folder.sub = "6 Albums";
      items.push_back(std::move(folder));
    }
    columns.push_back(make_column(
        "music", "Music", sys_icon("icon_music.png"), std::move(items)));
  }
  {
    std::vector<xmb_item> items;
    {
      xmb_item folder = make_item(xmb_item_kind::drill, "Clips",
                                         folder_icon(item_kind::video));
      folder.sub = "3 Videos";
      items.push_back(std::move(folder));
    }
    columns.push_back(make_column(
        "video", "Video", sys_icon("icon_video.png"), std::move(items)));
  }
  {
    std::vector<xmb_item> items;
    {
      xmb_item store = make_item(xmb_item_kind::action,
                                        "PlayStation Store",
                                        sys_icon("store.png"));
      store.sub =
          "Download games, add-ons and more.\nBrowse the latest releases and "
          "special offers.\n\nEnjoy demos, themes and avatars.";
      store.background = "bg.png";
      items.push_back(std::move(store));
    }
    items.push_back(make_item(xmb_item_kind::action, "Internet Browser",
                                     sys_icon("icon_browser.png")));
    columns.push_back(make_column(
        "network", "Network", sys_icon("tex_psn.png"), std::move(items)));
  }
  {
    std::vector<xmb_item> items;
    items.push_back(make_item(xmb_item_kind::action, "Display Settings",
                                     sys_icon("tex_sysconf.png")));
    columns.push_back(make_column(
        "settings", "Settings", sys_icon("tex_sysconf.png"), std::move(items)));
  }
  return columns;
}

xmb_navigator root_navigator() {
  xmb_navigator navigator(build_columns());
  navigator.goto_category(1);
  return navigator;
}

xmb_navigator drilled_navigator() {
  xmb_navigator navigator(build_columns());
  navigator.goto_category(2);
  navigator.move_vertical(1);  // Album
  navigator.move_vertical(1);  // Tools
  navigator.drill_selected();
  return navigator;
}

xmb_navigator grid_navigator() {
  xmb_navigator navigator(build_columns());
  navigator.goto_category(2);
  navigator.move_vertical(1);  // Album
  navigator.drill_selected();
  return navigator;
}

xmb_navigator panel_navigator() {
  xmb_navigator navigator(build_columns());
  navigator.goto_category(5);
  return navigator;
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

    window_ = SDL_CreateWindow("MaXMB view headless", 0, 0, options_.width,
                               options_.height,
                               SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    if (window_ == nullptr) {
      SDL_GL_SetAttribute(SDL_GL_CONTEXT_EGL, 0);
      window_ = SDL_CreateWindow("MaXMB view headless", 0, 0, options_.width,
                                 options_.height,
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
    SDL_GL_GetDrawableSize(window_, &width_, &height_);
    if (width_ <= 0 || height_ <= 0) {
      width_ = options_.width;
      height_ = options_.height;
    }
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
    if (!view_.initialize(renderer_, width_, height_)) {
      log_line("[test] xmb_view initialize failed");
      return false;
    }
    log_line("[test] xmb_view initialized %dx%d styles ok", width_, height_);
    return true;
  }

  bool run() {
    xmb_navigator root = root_navigator();
    xmb_navigator drilled = drilled_navigator();
    xmb_navigator grid = grid_navigator();
    xmb_navigator panel = panel_navigator();

    const bool ok_root = run_scene("root", root, 0.0, false);
    const bool ok_drilled = run_scene("drilled", drilled, 0.0, false);
    const bool ok_grid = run_scene("grid", grid, 0.0, true);
    const bool ok_panel = run_scene("panel", panel, 0.0, false);

    // Resize smoke: resize drops the prepared scene, set_scene rebuilds it
    // for the new viewport and the frame renders without GL errors.
    view_.resize(width_, height_);
    const bool dropped = !view_.scene_ready();
    const bool ok_after_resize = view_.set_scene(renderer_, root, scene_options());
    log_line("[test] resize: scene dropped=%d rebuilt=%d", dropped ? 1 : 0,
             ok_after_resize ? 1 : 0);
    bool ok_resize = dropped && ok_after_resize;
    if (ok_after_resize) {
      render_frame(0.0);
      const int errors = drain_gl_errors();
      gl_error_events_ += errors;
      if (errors != 0) {
        log_line("[test] resize frame produced %d GL errors", errors);
        ok_resize = false;
      }
    }

    const bool textures_ok = view_.textures_missing() == 0;
    const bool text_ok = view_.text_prepare_failures() == 0;
    log_line("[test] summary: textures_loaded=%d textures_missing=%d "
             "text_cache=%d text_failures=%d prepared_icons=%d "
             "prepared_texts=%d",
             view_.textures_loaded(), view_.textures_missing(),
             view_.text_cache_size(), view_.text_prepare_failures(),
             view_.prepared_icon_count(), view_.prepared_text_count());
    const bool ok = ok_root && ok_drilled && ok_grid && ok_panel && ok_resize &&
                    textures_ok && text_ok && image_errors_ == 0 &&
                    gl_error_events_ == 0 && scene_failures_ == 0;
    log_line("[test] exit after %d frames, gl errors: %d", frames_,
             gl_error_events_);
    log_line("[test] result: %s (image_errors=%d scene_failures=%d)",
             ok ? "PASS" : "FAIL", image_errors_, scene_failures_);
    return ok;
  }

  ~harness() {
    view_.shutdown(renderer_);
    renderer_.shutdown();
    if (context_ != nullptr) SDL_GL_DeleteContext(context_);
    if (window_ != nullptr) SDL_DestroyWindow(window_);
    IMG_Quit();
    if (sdl_ready_) SDL_Quit();
  }

 private:
  view_options scene_options() const {
    view_options options;
    options.width = width_;
    options.height = height_;
    options.pixel_ratio = 1.0;
    // No art_size callback: xmb_view answers the picture-grid fit from its
    // own texture cache.
    return options;
  }

  void render_frame(double time_seconds) {
    (void)drain_gl_errors();
    renderer_.begin_frame(width_, height_, true, color{0.0f, 0.0f, 0.0f, 1.0f});
    renderer_.draw_gradient(
        rect{0.0f, 0.0f, static_cast<float>(width_),
             static_cast<float>(height_)},
        color{0.24f, 0.17f, 0.32f, 1.0f}, color{0.04f, 0.05f, 0.11f, 1.0f});
    view_.render(renderer_, time_seconds);
    renderer_.end_frame();
    ++frames_;
  }

  bool capture(const std::string& path) {
    std::vector<unsigned char> pixels(static_cast<std::size_t>(width_) *
                                      static_cast<std::size_t>(height_) * 4u);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, width_, height_, GL_RGBA, GL_UNSIGNED_BYTE,
                 pixels.data());
    const int errors = drain_gl_errors();
    gl_error_events_ += errors;
    const image_stats measured = measure(pixels);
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

  bool run_scene(const char* name, const xmb_navigator& navigator,
                 double time_seconds, bool capture_glow) {
    const bool prepared =
        view_.set_scene(renderer_, navigator, scene_options());
    log_line("[test] scene %s: prepared=%d icons=%d arrows=%d grid_frames=%d "
             "texts=%d textures=%d/%d text_cache=%d failures=%d panel=%d grid=%d",
             name, prepared ? 1 : 0, view_.prepared_icon_count(),
             view_.prepared_arrow_count(), view_.prepared_grid_frame_count(),
             view_.prepared_text_count(), view_.textures_loaded(),
             view_.textures_missing(), view_.text_cache_size(),
             view_.text_prepare_failures(), view_.scene().panel ? 1 : 0,
             view_.scene().grid ? 1 : 0);
    if (!prepared) {
      ++scene_failures_;
      return false;
    }
    if (view_.prepared_text_count() == 0 || view_.prepared_icon_count() == 0) {
      log_line("[test] scene %s: empty display list", name);
      ++scene_failures_;
      return false;
    }
    const std::string resolution =
        std::to_string(width_) + "x" + std::to_string(height_);
    bool ok = true;
    render_frame(time_seconds);
    ok = capture(options_.out + "/xmb_" + name + "_" + resolution + ".png") &&
         ok;
    if (capture_glow) {
      render_frame(1.7);
      ok = capture(options_.out + "/xmb_" + name + "_glow_" + resolution +
                   ".png") &&
           ok;
    }
    return ok;
  }

  options options_;
  SDL_Window* window_ = nullptr;
  SDL_GLContext context_ = nullptr;
  bool sdl_ready_ = false;
  int width_ = 0;
  int height_ = 0;
  renderer renderer_;
  xmb_view view_;
  int frames_ = 0;
  int image_errors_ = 0;
  int scene_failures_ = 0;
  int gl_error_events_ = 0;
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
