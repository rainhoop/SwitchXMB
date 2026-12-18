// Deterministic Linux render harness for the Switch XMB port.
//
// This is not a second application: it drives the same renderer, XMB screen
// and status-bar modules that the .nro uses, with the libnx services replaced
// by the XMB_HEADLESS branches.  SDL2 opens a hidden GLES window under Xvfb;
// Mesa llvmpipe renders it in software and glReadPixels writes PNGs.
//
// Frames are produced in the same pass order as switch/src/main.cpp:
//   background -> effects (offscreen when needed) -> blit -> rounded -> ui.
// All animation times are fixed, so repeated runs are byte-comparable apart
// from driver rounding.

#include <SDL2/SDL.h>
#include <SDL2/SDL_image.h>
#include <GLES3/gl3.h>

#include "app_config.hpp"
#include "log.hpp"

#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include "title_media.hpp"

import openxmb.switch_boot;
import openxmb.switch_render;
import openxmb.switch_scene;
import openxmb.switch_status_bar;
import openxmb.switch_theme;
import openxmb.switch_xmb_screen;

namespace {

using openxmb::render::background_mode;
using openxmb::render::background_params;
using openxmb::render::color;
using openxmb::render::render_target;
using openxmb::render::renderer;
using openxmb::render::triangle_draw;
using openxmb::render::vertex;
using openxmb::switch_port::boot_overlay;
using openxmb::switch_port::action_option_count;
using openxmb::switch_port::item_action;
using openxmb::switch_port::item_action_has_value;
using openxmb::switch_port::kItemActionCount;
using openxmb::switch_port::status_bar;
using openxmb::switch_port::theme_gradient;
using openxmb::switch_port::xmb_background;
using openxmb::switch_port::xmb_effect;
using openxmb::switch_port::xmb_nav;
using openxmb::switch_port::xmb_render_stage;
using openxmb::switch_port::xmb_screen;

constexpr int kWidth = 1280;
constexpr int kHeight = 720;
constexpr float kDefaultBrightness = 1.0f;
// Desktop procedural ribbon phase scale; the simple Waves shader uses real
// seconds directly, so only Original keeps its starter clock.

struct options {
  int width = kWidth;
  int height = kHeight;
  const char* output = "docs/screenshots/switch";
  const char* romfs = "switch/romfs";
  const char* only = nullptr;
  // Deterministic palette input: 18 November 2026, 15:25 (matches the
  // status-bar clock in XMB_HEADLESS). Month is zero-based.
  int month = 10;
  float hour = 15.0F + 25.0F / 60.0F;
  // Fake installed-title count for the Games rail. The default exercises the
  // 500-title cap; --titles 0/1/5/50 capture the other harness cases.
  int titles = 500;
  // Stage V6: deterministic fake Music rows for the SD-card rail. Zero keeps
  // the real console behavior when the music folder is empty.
  int music_tracks = 0;
  // Bottom button hints are off by default (stage A6); --hints turns them on
  // for the dedicated capture.
  bool hints = false;
  // Quality used whenever a scene enables the blur effect (stage B1).
  // --blur=off|simplified|full overrides it.
  blur_quality blur = blur_quality::simplified;
  // Desktop Day/Night mode used for the gradient in every scene. `auto` uses
  // the fixed harness hour above; --daynight pins one of the desktop modes.
  day_night_choice day_night = day_night_choice::automatic;
  // --time SECONDS overrides the elapsed time every scene passes to
  // render_frame(). Used to sweep the ribbon phase for comparison with
  // docs/reference_frames/motion_ribbon_5fps. Negative keeps the scene value.
  double time_override = -1.0;
  // --time-base SECONDS shifts the start of the 5 fps ribbon sweep. 0 covers
  // the boot emergence; ~20 covers the steady state the desktop reference
  // recording shows.
  double time_base = 0.0;
  // --no-particles / --no-waves isolate the two Original layers. Rendering the
  // same frame twice and diffing the images measures the sparkle footprint
  // exactly, without trying to separate it from the ribbon glow in video.
  bool particles = true;
  bool waves = true;
  // Multisample anti-aliasing. 0 = auto (prefer 4x, the desktop default),
  // 1 = off, 2/4 = explicit count clamped to GL_MAX_SAMPLES. --aa overrides.
  int aa_samples = 0;
  // UI string table. The console picks this from the system language (stage
  // V3); the harness defaults to English so screenshot slugs stay ASCII.
  openxmb::switch_port::ui_language language =
      openxmb::switch_port::ui_language::english;
  // Populate the scene with synthetic "real" rows instead of the fake board.
  // This exercises the V4 catalogue/application-id plumbing without libnx.
  int real_titles = 0;
  // Stage V5: exercise the user-supplied per-game background path. The file is
  // loaded once at startup and used for every capture in the run.
  const char* background_image = nullptr;
  // Application id whose per-title media paths are resolved and logged.
  unsigned long long media_probe = 0;
  // Stage V7: write/read config.txt and assert the SteamGridDB key survives a
  // save/load round trip. Runs before the first frame, like the console.
  bool config_probe = false;
};

struct effect_set {
  bool rounded = true;
  bool additive = true;
  bool glass = false;
  bool status = true;
  bool blur = false;
};

struct stats {
  double mean = 0.0;
  double variance = 0.0;
  double nonblank = 0.0;
  std::uint32_t checksum = 0;
};

class harness {
 public:
  bool init(const options& opts) {
    options_ = opts;
    open_log();

    if (options_.config_probe) {
      mkdir("sdmc:/switch/OpenXMB", 0777);
      FILE* file = std::fopen("sdmc:/switch/OpenXMB/config.txt", "w");
      if (file == nullptr) {
        log_line("[test] config probe: cannot write config.txt");
      } else {
        std::fputs("blur=full\nmedia_categories=on\nsteamgriddb_key=test-key-123\n",
                   file);
        std::fclose(file);
        app_config probe{};
        load_app_config(probe);
        log_line("[test] config probe: key=\"%s\" blur=%s media=%s",
                 probe.steamgriddb_key, blur_quality_name(probe.blur),
                 probe.media_categories ? "on" : "off");
        save_app_config(probe);
        app_config reloaded{};
        load_app_config(reloaded);
        log_line("[test] config reload: key=\"%s\" blur=%s media=%s",
                 reloaded.steamgriddb_key,
                 blur_quality_name(reloaded.blur),
                 reloaded.media_categories ? "on" : "off");
      }
    }

    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
      log_line("[test] SDL_Init failed: %s", SDL_GetError());
      return false;
    }
    sdl_ready_ = true;

    const int flags = IMG_Init(IMG_INIT_PNG);
    image_ready_ = (flags & IMG_INIT_PNG) != 0;

    SDL_GL_SetAttribute(SDL_GL_CONTEXT_EGL, 1);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK,
                        SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 0);

    window_ = SDL_CreateWindow("OpenXMB headless", 0, 0, options_.width,
                               options_.height,
                               SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    if (window_ == nullptr) {
      // Some SDL builds only select EGL when it is the only option.
      SDL_GL_SetAttribute(SDL_GL_CONTEXT_EGL, 0);
      window_ = SDL_CreateWindow("OpenXMB headless", 0, 0, options_.width,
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
    log_line("[test] GL_VENDOR=%s", gl_string(GL_VENDOR));
    log_line("[test] GL_RENDERER=%s", gl_string(GL_RENDERER));
    log_line("[test] GL_VERSION=%s", gl_string(GL_VERSION));
    log_line("[test] GL_SHADING_LANGUAGE_VERSION=%s",
             gl_string(GL_SHADING_LANGUAGE_VERSION));

    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);

    if (!renderer_.initialize()) {
      log_line("[test] renderer initialize failed");
      return false;
    }

    // Mirror main.cpp: the desktop defaults to 4x MSAA, so the harness
    // captures also use it unless --aa off is requested.
    const int requested_samples =
        options_.aa_samples == 0 ? 4 : options_.aa_samples;
    aa_samples_ = std::clamp(requested_samples, 1, renderer_.max_samples());
    log_line("[test] aa: %dx MSAA (requested=%d, GL_MAX_SAMPLES=%d)",
             aa_samples_, requested_samples, renderer_.max_samples());

    // Stage V3: pick the string table before the screen shapes every label
    // (same order as main.cpp, which reads the console system language).
    openxmb::switch_port::set_ui_language(options_.language);
    const std::string_view category_label = openxmb::switch_port::translate(
        openxmb::switch_port::kCategories[1].label);
    const std::string_view item_label =
        openxmb::switch_port::translate(openxmb::switch_port::category_item(
            openxmb::switch_port::kSettingsCategoryIndex, 0)
                                            .label);
    log_line("[test] language=%s, category[1]=\"%.*s\", item[1]=\"%.*s\"",
             options_.language == openxmb::switch_port::ui_language::russian
                 ? "ru"
                 : "en",
             static_cast<int>(category_label.size()), category_label.data(),
             static_cast<int>(item_label.size()), item_label.data());

    // Set the catalogue before the screen shapes every label. The default is
    // the deterministic fake board; --real-titles exercises the V4 path.
    if (options_.real_titles > 0) {
      openxmb::switch_port::begin_installed_titles();
      for (int index = 0; index < options_.real_titles; ++index) {
        char name[64] = {};
        char author[64] = {};
        std::snprintf(name, sizeof(name), "Real Title %d", index + 1);
        std::snprintf(author, sizeof(author), "Publisher %d", index + 1);
        const unsigned icon = static_cast<unsigned>(index) % 8u;
        char icon_path[64] = {};
        std::snprintf(icon_path, sizeof(icon_path),
                      "romfs:/icons/homebrew/icon_homebrew_%u.png", icon);
        const openxmb::switch_port::installed_title_input title{
            .name = name,
            .author = author,
            .icon_path = icon_path,
            .application_id =
                0x0100000000000000ull + static_cast<unsigned long long>(index) +
                1ull,
        };
        (void)openxmb::switch_port::add_installed_title(title);
      }
      log_line("[test] real titles: %zu, first id=%016llx action=%d",
               openxmb::switch_port::installed_title_count(),
               static_cast<unsigned long long>(
                   openxmb::switch_port::category_item_application_id(
                       openxmb::switch_port::kGamesCategoryIndex, 0)),
               static_cast<int>(openxmb::switch_port::category_item_action(
                   openxmb::switch_port::kGamesCategoryIndex, 0)));
    } else {
      openxmb::switch_port::set_fake_title_count(
          static_cast<std::size_t>(std::max(0, options_.titles)));
      log_line("[test] fake installed titles: %zu",
               openxmb::switch_port::installed_title_count());
    }

    openxmb::switch_port::set_fake_music_track_count(
        static_cast<std::size_t>(std::max(0, options_.music_tracks)));
    log_line("[test] fake music tracks: %zu, first action=%d",
             openxmb::switch_port::category_item_count(
                 openxmb::switch_port::kMusicCategoryIndex),
             static_cast<int>(openxmb::switch_port::category_item_action(
                 openxmb::switch_port::kMusicCategoryIndex, 0)));
    const std::string_view art = openxmb::switch_port::category_item_art_path(
        openxmb::switch_port::kGamesCategoryIndex, 0);
    log_line("[test] automatic art: game[0]=%.*s",
             static_cast<int>(art.size()), art.data());

    // Stage V2 audit: every published category must have real item actions.
    // Count them so the suite can assert the menu is not a set of stubs.
    {
      std::size_t actions = 0;
      std::size_t exits = 0;
      for (std::size_t category = 0;
           category < openxmb::switch_port::kCategories.size(); ++category) {
        const std::size_t total =
            openxmb::switch_port::category_item_count(category);
        for (std::size_t item = 0; item < total; ++item) {
          const auto action =
              openxmb::switch_port::category_item_action(category, item);
          if (action != openxmb::switch_port::item_action::none) {
            ++actions;
          }
          if (action == openxmb::switch_port::item_action::exit_app) {
            ++exits;
          }
        }
      }
      log_line("[test] catalogue audit: categories=%zu actions=%zu exits=%zu",
               openxmb::switch_port::kCategories.size(), actions, exits);
    }

    if (!xmb_.initialize(renderer_, width_, height_)) {
      log_line("[test] xmb initialize failed");
      return false;
    }
    const theme_gradient gradient = gradient_for_options();
    xmb_.set_icon_tint(openxmb::switch_port::icon_colour(gradient.top));
    // V10.8: seed the inline row values. The harness has no saved config, so
    // every value action starts at option 0 (the desktop defaults).
    for (std::size_t action = 0; action < kItemActionCount; ++action) {
      const auto typed = static_cast<item_action>(action);
      if (item_action_has_value(typed)) {
        xmb_.set_action_option_index(typed, 0);
      }
    }
    log_line("[test] icon tint=rgb(%.3f, %.3f, %.3f)",
             xmb_.icon_tint()[0], xmb_.icon_tint()[1], xmb_.icon_tint()[2]);
    status_.set_enabled(true);
    if (!status_.initialize(renderer_, width_, height_)) {
      log_line("[test] status bar initialize failed");
      return false;
    }
    status_.set_hints_enabled(options_.hints);

    if (!boot_.initialize(renderer_, width_, height_)) {
      log_line("[test] boot overlay initialize failed");
      return false;
    }

    // Services are deterministic in XMB_HEADLESS; update once to seed the
    // clock/battery strings before the first screenshot.
    status_.update();

    // Stage V5: probe the user-media layout and optionally load a background
    // image for the captures.
    if (options_.media_probe != 0) {
      char title_background[256] = {};
      char title_music[256] = {};
      char global_background[256] = {};
      char global_music[256] = {};
      const bool has_title_background =
          openxmb::switch_port::resolve_title_background(
              options_.media_probe, title_background,
              sizeof(title_background));
      const bool has_title_music = openxmb::switch_port::resolve_title_music(
          options_.media_probe, title_music, sizeof(title_music));
      const bool has_global_background =
          openxmb::switch_port::resolve_title_background(
              0, global_background, sizeof(global_background));
      const bool has_global_music = openxmb::switch_port::resolve_title_music(
          0, global_music, sizeof(global_music));
      log_line("[test] media probe %016llx: background=%s music=%s",
               options_.media_probe,
               has_title_background ? title_background : "-",
               has_title_music ? title_music : "-");
      log_line("[test] media fallback: background=%s music=%s",
               has_global_background ? global_background : "-",
               has_global_music ? global_music : "-");
      char steamgriddb_art[256] = {};
      const bool has_steamgriddb_art =
          openxmb::switch_port::resolve_steamgriddb_art(
              options_.media_probe, steamgriddb_art,
              sizeof(steamgriddb_art));
      const bool steamgriddb_miss = openxmb::switch_port::steamgriddb_cache_miss(
          options_.media_probe);
      log_line("[test] steamgriddb cache: art=%s miss=%s",
               has_steamgriddb_art ? steamgriddb_art : "-",
               steamgriddb_miss ? "yes" : "no");
    }

    if (options_.background_image != nullptr) {
      if (renderer_.load_texture(options_.background_image,
                                 media_background_)) {
        log_line("[test] media background: %s (%dx%d)",
                 options_.background_image, media_background_.width(),
                 media_background_.height());
      } else {
        log_line("[test] media background failed: %s",
                 options_.background_image);
      }
    }
    return true;
  }

  void run_scenarios(const std::string& output_dir) {
    mkdir(output_dir.c_str(), 0777);
    capture_categories(output_dir);
    capture_effects(output_dir);
    capture_backgrounds(output_dir);
    capture_ribbon_motion(output_dir);
    capture_painter_triangles(output_dir);
    capture_scale(output_dir);
    capture_debug(output_dir);
    capture_hints(output_dir);
    capture_day_night(output_dir);
    capture_context_panel(output_dir);
    capture_theme_month(output_dir);
    capture_theme_swap(output_dir);
    capture_status_styles(output_dir);
    capture_boot(output_dir);
  }

  [[nodiscard]] bool passed() const noexcept {
    return gl_errors_ == 0 && fbo_errors_ == 0 && image_errors_ == 0;
  }

  void run_resize_test(const std::string& output_dir) {
    mkdir(output_dir.c_str(), 0777);
    apply_effects({true, true, false, true});
    sync_target();
    navigate_to(0, 0);
    settle();
    render_frame(background_mode::original, 3.0);
    capture(output_dir + "/resize_before_" + resolution() + ".png");

    const int old_width = width_;
    const int old_height = height_;
    SDL_SetWindowSize(window_, 1920, 1080);
    SDL_GL_GetDrawableSize(window_, &width_, &height_);
    log_line("[test] resize: %dx%d -> %dx%d", old_width, old_height, width_,
             height_);
    if (width_ != 1920 || height_ != 1080) {
      log_line("[test] resize test skipped: hidden window drawable %dx%d",
               width_, height_);
      return;
    }
    sync_target();
    xmb_.resize(width_, height_);
    status_.resize(width_, height_);
    boot_.resize(width_, height_);
    settle();
    render_frame(background_mode::original, 3.0);
    capture(output_dir + "/resize_after_" + resolution() + ".png");

    // Restore for any later scenario.
    SDL_SetWindowSize(window_, options_.width, options_.height);
    SDL_GL_GetDrawableSize(window_, &width_, &height_);
    sync_target();
    xmb_.resize(width_, height_);
    status_.resize(width_, height_);
    boot_.resize(width_, height_);
  }

  void shutdown() {
    status_.shutdown(renderer_);
    xmb_.shutdown(renderer_);
    renderer_.destroy_render_target(target_);
    renderer_.destroy_render_target(blur_a_);
    renderer_.destroy_render_target(blur_b_);
    renderer_.destroy_render_target(msaa_bg_);
    renderer_.destroy_render_target(msaa_ui_);
    renderer_.destroy_render_target(ui_resolve_);
    renderer_.destroy_texture(media_background_);
    renderer_.shutdown();
    if (image_ready_) {
      IMG_Quit();
    }
    if (context_ != nullptr) {
      SDL_GL_DeleteContext(context_);
      context_ = nullptr;
    }
    if (window_ != nullptr) {
      SDL_DestroyWindow(window_);
      window_ = nullptr;
    }
    if (sdl_ready_) {
      SDL_Quit();
    }
    log_line("[test] exit after %llu frames, gl errors: %llu",
             static_cast<unsigned long long>(frames_),
             static_cast<unsigned long long>(gl_errors_));
    close_log();
  }

 private:
  static const char* gl_string(GLenum name) {
    const GLubyte* value = glGetString(name);
    return value != nullptr ? reinterpret_cast<const char*>(value) : "(null)";
  }

  std::string resolution() const {
    return std::to_string(width_) + "x" + std::to_string(height_);
  }

  // Desktop utils::xmb_effective_day_night_hour(): auto keeps the fixed
  // harness hour, pinned modes sample the desktop values.
  theme_gradient gradient_for_options() const {
    return openxmb::switch_port::month_gradient(
        options_.month,
        effective_day_night_hour(options_.day_night, options_.hour));
  }

  bool selected(const std::string& name) const {
    return options_.only == nullptr ||
           std::string_view(name).find(options_.only) != std::string_view::npos;
  }

  static const char* effect_mode(const effect_set& fx) {
    if (!fx.rounded && !fx.additive && !fx.glass && !fx.status && !fx.blur) {
      return "none";
    }
    if (fx.rounded && fx.additive && fx.glass && fx.status && fx.blur) {
      return "all";
    }
    if (fx.rounded && !fx.additive && !fx.glass && !fx.status && !fx.blur) {
      return "rounded";
    }
    if (!fx.rounded && fx.additive && !fx.glass && !fx.status && !fx.blur) {
      return "additive";
    }
    if (!fx.rounded && !fx.additive && fx.glass && !fx.status && !fx.blur) {
      return "glass";
    }
    if (!fx.rounded && !fx.additive && !fx.glass && fx.status && !fx.blur) {
      return "status";
    }
    if (!fx.rounded && !fx.additive && !fx.glass && !fx.status && fx.blur) {
      return "blur";
    }
    return "combo";
  }

  void apply_effects(const effect_set& fx) {
    xmb_.set_effect(xmb_effect::rounded, fx.rounded);
    xmb_.set_effect(xmb_effect::additive, fx.additive);
    xmb_.set_effect(xmb_effect::glass, fx.glass);
    xmb_.set_effect(xmb_effect::status_bar, fx.status);
    xmb_.set_effect(xmb_effect::blur, fx.blur);
    status_.set_enabled(fx.status);
    // Production logs the FX line at init and on every hotkey toggle
    // (main.cpp); the harness changes effects directly, so log the state here
    // to keep the FX coverage test honest.
    log_line("[OpenXMB] xmb: %.*s",
             static_cast<int>(xmb_.fx_state_name().size()),
             xmb_.fx_state_name().data());
    sync_target();
    if (fx.glass) {
      xmb_.prepare_glass(renderer_);
    }
    if (fx.blur && options_.blur != blur_quality::off) {
      log_line("[test] blur: %s pipeline, %s",
               blur_quality_name(options_.blur),
               options_.blur == blur_quality::full ? "full-res 2 passes"
                                                   : "half-res 2 passes + upscale");
    }
  }

  int scaled(int base) const {
    const int value = static_cast<int>(std::lround(base * scale_));
    return value > 0 ? value : 1;
  }

  void sync_target() {
    const bool want = scale_ != 1.0f ||
                      xmb_.effect_enabled(xmb_effect::glass) ||
                      xmb_.effect_enabled(xmb_effect::blur);
    if (!want) {
      if (target_.valid()) {
        renderer_.destroy_render_target(target_);
        log_line("[test] offscreen FBO released");
      }
      sync_msaa();
      sync_blur_targets();
      return;
    }
    const int desired_width = scaled(width_);
    const int desired_height = scaled(height_);
    if (target_.valid() && target_.width() == desired_width &&
        target_.height() == desired_height) {
      sync_msaa();
      sync_blur_targets();
      return;
    }
    if (renderer_.create_render_target(desired_width, desired_height,
                                       target_)) {
      renderer_.set_glass_background(target_);
      log_line("[test] offscreen FBO %dx%d ready (scale=%.2f, glass=%s, "
               "blur=%s)",
               target_.width(), target_.height(), scale_,
               xmb_.effect_enabled(xmb_effect::glass) ? "on" : "off",
               blur_quality_name(options_.blur));
    } else {
      log_line("[test] offscreen FBO creation failed");
    }
    sync_msaa();
    sync_blur_targets();
  }

  // Mirrors main.cpp's sync_msaa_targets(): the overlay target is drawable
  // sized, the background target follows the render scale, and a single-sample
  // resolve target receives the multisampled overlay before the final blit.
  void sync_msaa() {
    if (aa_samples_ <= 1) {
      renderer_.destroy_render_target(msaa_bg_);
      renderer_.destroy_render_target(msaa_ui_);
      renderer_.destroy_render_target(ui_resolve_);
      return;
    }

    const bool ui_matches =
        msaa_ui_.valid() && ui_resolve_.valid() &&
        msaa_ui_.width() == width_ && msaa_ui_.height() == height_ &&
        msaa_ui_.samples() == aa_samples_ && ui_resolve_.width() == width_ &&
        ui_resolve_.height() == height_;
    if (!ui_matches) {
      renderer_.destroy_render_target(msaa_ui_);
      renderer_.destroy_render_target(ui_resolve_);
      if (!renderer_.create_multisample_target(width_, height_, aa_samples_,
                                               msaa_ui_) ||
          !renderer_.create_render_target(width_, height_, ui_resolve_)) {
        log_line("[test] aa: overlay target creation failed; disabling MSAA");
        renderer_.destroy_render_target(msaa_ui_);
        renderer_.destroy_render_target(ui_resolve_);
        aa_samples_ = 1;
        renderer_.destroy_render_target(msaa_bg_);
        return;
      }
    }

    if (!target_.valid()) {
      renderer_.destroy_render_target(msaa_bg_);
      return;
    }
    const bool bg_matches = msaa_bg_.valid() &&
                            msaa_bg_.width() == target_.width() &&
                            msaa_bg_.height() == target_.height() &&
                            msaa_bg_.samples() == aa_samples_;
    if (bg_matches) {
      return;
    }
    renderer_.destroy_render_target(msaa_bg_);
    if (!renderer_.create_multisample_target(target_.width(), target_.height(),
                                             aa_samples_, msaa_bg_)) {
      log_line("[test] aa: background target creation failed; disabling MSAA");
      renderer_.destroy_render_target(msaa_ui_);
      renderer_.destroy_render_target(ui_resolve_);
      aa_samples_ = 1;
    }
  }

  // Mirrors main.cpp's sync_blur_targets(): full = one full-size scratch,
  // simplified = two half-size scratches; allocation only outside frames.
  void sync_blur_targets() {
    const bool enabled =
        target_.valid() && xmb_.effect_enabled(xmb_effect::blur) &&
        options_.blur != blur_quality::off;
    if (!enabled) {
      const bool had_targets = blur_a_.valid() || blur_b_.valid();
      renderer_.destroy_render_target(blur_a_);
      renderer_.destroy_render_target(blur_b_);
      if (had_targets) {
        log_line("[test] blur scratch targets released");
      }
      return;
    }
    const bool full = options_.blur == blur_quality::full;
    const int desired_width = full ? target_.width() : (target_.width() + 1) / 2;
    const int desired_height =
        full ? target_.height() : (target_.height() + 1) / 2;
    const bool needs_b = !full;
    const bool a_matches = blur_a_.valid() &&
                           blur_a_.width() == desired_width &&
                           blur_a_.height() == desired_height;
    const bool b_matches = !needs_b || (blur_b_.valid() &&
                                        blur_b_.width() == desired_width &&
                                        blur_b_.height() == desired_height);
    if (a_matches && b_matches) {
      return;
    }
    renderer_.destroy_render_target(blur_a_);
    renderer_.destroy_render_target(blur_b_);
    if (!renderer_.create_render_target(desired_width, desired_height,
                                        blur_a_)) {
      log_line("[test] blur scratch target creation failed");
      return;
    }
    if (needs_b && !renderer_.create_render_target(desired_width, desired_height,
                                                   blur_b_)) {
      log_line("[test] second blur scratch target creation failed");
      renderer_.destroy_render_target(blur_a_);
      return;
    }
    log_line("[test] blur %s scratch %dx%d%s", blur_quality_name(options_.blur),
             desired_width, desired_height,
             needs_b ? " x2" : " (full resolution)");
  }

  void navigate_to(std::size_t category, std::size_t item) {
    // Keep the scene clock monotonic: captures run in sequence and a rewind
    // would restart the previous category transition mid-flight.
    double t = now_;
    // Navigation clamps at both ends (the desktop root_scene does the same),
    // so each loop only moves in the direction that can actually change state.
    // The Games rail can hold 500 titles, so the guard is larger than one page.
    int safety = 2000;
    while (xmb_.active_category_index() > category && safety-- > 0) {
      xmb_.set_time(t);
      xmb_.navigate(xmb_nav::category_previous);
      t += 0.30;
    }
    while (xmb_.active_category_index() < category && safety-- > 0) {
      xmb_.set_time(t);
      xmb_.navigate(xmb_nav::category_next);
      t += 0.30;
    }
    while (xmb_.selected_item_index() > item && safety-- > 0) {
      xmb_.set_time(t);
      xmb_.navigate(xmb_nav::item_previous);
      t += 0.25;
    }
    while (xmb_.selected_item_index() < item && safety-- > 0) {
      xmb_.set_time(t);
      xmb_.navigate(xmb_nav::item_next);
      t += 0.25;
    }
    if (safety <= 0) {
      log_line("[test] navigate_to(%zu, %zu) gave up at category=%zu item=%zu",
               category, item, xmb_.active_category_index(),
               xmb_.selected_item_index());
    }
    now_ = t + 1.0;
    xmb_.set_time(now_);
  }

  void settle() {
    // Category/item transitions are 0.25/0.20 s; 0.6 s is safely complete.
    now_ += 0.6;
    xmb_.set_time(now_);
  }

  // Desktop multiplies the menu by startup ui_reveal; the harness hides the UI
  // and its halos while the intro sample has not finished revealing.
  [[nodiscard]] bool boot_ui_hidden() const {
    return boot_seconds_ >= 0.0 &&
           openxmb::switch_port::sample_boot(boot_seconds_).ui_reveal < 1.0;
  }

  void render_frame(background_mode mode, double wave_time) {
    if (options_.time_override >= 0.0) {
      wave_time = options_.time_override;
    }
    const bool offscreen = target_.valid();
    const int render_width = offscreen ? target_.width() : width_;
    const int render_height = offscreen ? target_.height() : height_;
    const theme_gradient gradient = gradient_for_options();

    background_params background;
    background.mode = mode;
    // Desktop shell.cpp: Original takes the phase from
    // startup_wave_time(elapsed); the classic RetroArch wave keeps its own
    // slower clock. Captured wave and monthly use the elapsed seconds directly.
    if (mode == background_mode::original) {
      background.time_seconds = static_cast<float>(
          openxmb::switch_port::startup_wave_time(wave_time));
    } else {
      background.time_seconds = static_cast<float>(wave_time);
    }
    background.brightness = kDefaultBrightness;
    background.waves_enabled = options_.waves;
    background.particles_enabled = options_.particles;
    if (mode == background_mode::original ||
        mode == background_mode::captured_wave) {
      const auto effect = openxmb::switch_port::effect_colour(gradient.bottom);
      background.theme = {effect[0], effect[1], effect[2], 1.0f};
    } else {
      background.theme = {gradient.top[0], gradient.top[1], gradient.top[2],
                          1.0f};
    }
    background.top = {gradient.top[0], gradient.top[1], gradient.top[2], 1.0f};
    background.bottom = {gradient.bottom[0], gradient.bottom[1],
                         gradient.bottom[2], 1.0f};
    background.night = gradient.night_day_blend;
    background.direct_span = gradient.direct_gradient_span;
    if (media_background_.valid()) {
      // Stage V5: user background takes over the frame for this run.
      background.mode = background_mode::image;
      background.image = &media_background_;
    }
    const color clear_color =
        mode == background_mode::wave
            ? color{0.01f, 0.02f, 0.06f, 1.0f}
            : color{gradient.top[0] * 0.18f, gradient.top[1] * 0.18f,
                    gradient.top[2] * 0.18f, 1.0f};

    if (offscreen) {
      render_target* scene_target = msaa_bg_.valid() ? &msaa_bg_ : &target_;
      renderer_.set_target(scene_target);
      renderer_.begin_frame(render_width, render_height, true, clear_color);
      check_target("background");
      renderer_.draw_background(background);
      xmb_.resize(render_width, render_height);
      if (!boot_ui_hidden()) {
        xmb_.render(xmb_render_stage::effects, renderer_);
      }
      renderer_.end_frame();
      if (msaa_bg_.valid()) {
        renderer_.resolve_target(msaa_bg_, target_);
      }

      // Stage B1: separable Gaussian over the composited background, then the
      // blurred target is blitted (and, for simplified, upscaled) to the
      // drawable. The frame order matches main.cpp.
      const int blur_radius =
          options_.blur == blur_quality::off
              ? 0
              : std::clamp(
                    static_cast<int>(std::lround(20.0 * render_height / 1080.0)),
                    0, 64);
      const bool full_blur = options_.blur == blur_quality::full;
      const bool blur_this_frame =
          xmb_.effect_enabled(xmb_effect::blur) && blur_radius > 0 &&
          blur_a_.valid() && (full_blur || blur_b_.valid());
      const render_target* display_target = &target_;
      if (blur_this_frame) {
        if (full_blur) {
          renderer_.draw_blur(target_, blur_a_, 0, blur_radius);
          renderer_.draw_blur(blur_a_, target_, 1, blur_radius);
        } else {
          const int half_radius = std::max(1, (blur_radius + 1) / 2);
          renderer_.draw_blur(target_, blur_a_, 0, half_radius);
          renderer_.draw_blur(blur_a_, blur_b_, 1, half_radius);
          display_target = &blur_b_;
        }
      }

      renderer_.set_glass_background(*display_target);
      if (msaa_ui_.valid() && ui_resolve_.valid()) {
        renderer_.set_target(&msaa_ui_);
        renderer_.begin_frame(width_, height_, true, clear_color);
        renderer_.draw_target(*display_target,
                              {0.0f, 0.0f, static_cast<float>(width_),
                               static_cast<float>(height_)});
        renderer_.push_clip({0.0f, 0.0f, static_cast<float>(width_),
                             static_cast<float>(height_)});
        draw_overlay();
        renderer_.pop_clip();
        renderer_.end_frame();
        renderer_.resolve_target(msaa_ui_, ui_resolve_);
        renderer_.blit_target_to_default(ui_resolve_, width_, height_);
      } else {
        renderer_.set_default_target();
        renderer_.blit_target_to_default(*display_target, width_, height_);
        renderer_.begin_frame(width_, height_, false);
        renderer_.push_clip({0.0f, 0.0f, static_cast<float>(width_),
                             static_cast<float>(height_)});
        draw_overlay();
        renderer_.pop_clip();
        renderer_.end_frame();
      }
    } else {
      if (msaa_ui_.valid() && ui_resolve_.valid()) {
        renderer_.set_target(&msaa_ui_);
        renderer_.begin_frame(width_, height_, true, clear_color);
        renderer_.draw_background(background);
        xmb_.resize(render_width, render_height);
        if (!boot_ui_hidden()) {
          xmb_.render(xmb_render_stage::effects, renderer_);
        }
        renderer_.push_clip({0.0f, 0.0f, static_cast<float>(width_),
                             static_cast<float>(height_)});
        draw_overlay();
        renderer_.pop_clip();
        renderer_.end_frame();
        renderer_.resolve_target(msaa_ui_, ui_resolve_);
        renderer_.blit_target_to_default(ui_resolve_, width_, height_);
      } else {
        renderer_.set_default_target();
        renderer_.begin_frame(width_, height_, true, clear_color);
        renderer_.draw_background(background);
        xmb_.resize(render_width, render_height);
        if (!boot_ui_hidden()) {
          xmb_.render(xmb_render_stage::effects, renderer_);
        }
        renderer_.push_clip({0.0f, 0.0f, static_cast<float>(width_),
                             static_cast<float>(height_)});
        draw_overlay();
        renderer_.pop_clip();
        renderer_.end_frame();
      }
    }

    xmb_.resize(width_, height_);
    ++frames_;
    GLenum error = GL_NO_ERROR;
    while ((error = glGetError()) != GL_NO_ERROR) {
      ++gl_errors_;
      log_line("[test] glGetError in frame %llu: 0x%04x",
               static_cast<unsigned long long>(frames_), error);
    }
  }

  void draw_overlay() {
    const bool ui_hidden = boot_ui_hidden();
    // Match main.cpp: the status-bar layer is hidden while the Options column
    // is open, like the PS3 reference.
    const bool menu_open = xmb_.context_menu_open();
    status_.set_context_hint(
        action_option_count(xmb_.selected_item_action()) > 0);
    if (!ui_hidden) {
      if (!menu_open) {
        status_.render_frame(renderer_);
      }
      xmb_.render(xmb_render_stage::rounded, renderer_);
      xmb_.render(xmb_render_stage::ui, renderer_);
      if (!menu_open) {
        status_.render_content(renderer_);
      }
    }
    if (boot_seconds_ >= 0.0) {
      boot_.render(renderer_, boot_seconds_);
    }
  }

  void check_target(const char* label) {
    const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
      log_line("[test] FBO incomplete in %s: 0x%04x", label, status);
      ++fbo_errors_;
    }
  }

  bool capture(const std::string& path) {
    std::vector<unsigned char> pixels(static_cast<std::size_t>(width_) *
                                      static_cast<std::size_t>(height_) * 4u);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, width_, height_, GL_RGBA, GL_UNSIGNED_BYTE,
                 pixels.data());

    const stats measured = measure(pixels);
    const GLenum error = glGetError();
    const bool ok = error == GL_NO_ERROR && measured.nonblank >= 0.01 &&
                    measured.variance > 1.0;
    if (!ok) {
      ++image_errors_;
      log_line("[test] capture FAILED %s: error=0x%04x nonblank=%.3f "
               "variance=%.2f",
               path.c_str(), error, measured.nonblank, measured.variance);
    }

    std::vector<unsigned char> flipped(pixels.size());
    const std::size_t stride = static_cast<std::size_t>(width_) * 4u;
    for (int y = 0; y < height_; ++y) {
      std::memcpy(flipped.data() + static_cast<std::size_t>(y) * stride,
                  pixels.data() + static_cast<std::size_t>(height_ - 1 - y) *
                                      stride,
                  stride);
    }
    SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormatFrom(
        flipped.data(), width_, height_, 32, static_cast<int>(stride),
        SDL_PIXELFORMAT_RGBA32);
    if (surface == nullptr) {
      ++image_errors_;
      log_line("[test] SDL_CreateRGBSurfaceWithFormatFrom failed: %s",
               SDL_GetError());
      return false;
    }
    const int saved = IMG_SavePNG(surface, path.c_str());
    SDL_FreeSurface(surface);
    if (saved != 0) {
      ++image_errors_;
      log_line("[test] IMG_SavePNG(%s) failed: %s", path.c_str(),
               IMG_GetError());
      return false;
    }
    log_line("[test] %s mean=%.1f variance=%.1f nonblank=%.3f", path.c_str(),
             measured.mean, measured.variance, measured.nonblank);
    // Capture must happen before the swap: after SDL_GL_SwapWindow the back
    // buffer contents are undefined and glReadPixels could return a stale frame.
    SDL_GL_SwapWindow(window_);
    return ok;
  }

  static stats measure(const std::vector<unsigned char>& pixels) {
    stats out;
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
                             static_cast<unsigned>(b) * 29u) >> 8;
      sum += luma;
      sum_sq += static_cast<std::uint64_t>(luma) * luma;
      if (a != 0 && (r != 0 || g != 0 || b != 0)) {
        ++nonblank;
      }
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

  void capture_categories(const std::string& output_dir) {
    apply_effects({true, true, true, true});
    for (std::size_t category = 0; category < xmb_.category_count();
         ++category) {
      // Enter the category first: item_count() is per active category, so
      // computing "last" before navigating would use the previous category.
      navigate_to(category, 0);
      const std::size_t item_total = xmb_.item_count();
      for (int last = 0; last < 2; ++last) {
        if (last == 1 && item_total <= 1) {
          continue;
        }
        const std::size_t item = last == 0 ? 0 : item_total - 1;
        navigate_to(category, item);
        settle();
        const std::string label = std::string(xmb_.active_category_label());
        std::string base = "root_" + slug(label);
        if (category == openxmb::switch_port::kGamesCategoryIndex &&
            options_.titles != 500) {
          base += "_" + std::to_string(options_.titles);
        }
        const char* state = item_total == 0
                                ? "_empty_"
                                : (last == 0 ? "_first_" : "_last_");
        const std::string name =
            base + state + "all_" + resolution();
        if (!selected(name)) {
          continue;
        }
        render_frame(background_mode::original, 3.0);
        capture(output_dir + "/" + name + ".png");
      }
    }
  }

  void capture_effects(const std::string& output_dir) {
    navigate_to(0, 0);
    settle();
    const effect_set modes[] = {
        {false, false, false, false, false},
        {true, false, false, false, false},
        {false, true, false, false, false},
        {true, true, false, false, false},
        {false, false, true, false, false},
        {false, false, false, true, false},
        {false, false, false, false, true},
        {true, true, true, true, true},
    };
    for (const effect_set& mode : modes) {
      apply_effects(mode);
      const std::string name =
          "fx_" + std::string(effect_mode(mode)) + "_" + resolution();
      if (!selected(name)) {
        continue;
      }
      render_frame(background_mode::original, 3.0);
      capture(output_dir + "/" + name + ".png");
    }
  }

  void capture_backgrounds(const std::string& output_dir) {
    apply_effects({true, true, false, true});
    navigate_to(0, 0);
    settle();
    // Stage B3/V10: every background pass is captured from the real shader.
    // Original and Waves are the two user-facing modes; captured wave and
    // monthly stay as internal parity captures for the shader tests.
    const background_mode modes[] = {
        background_mode::wave, background_mode::original,
        background_mode::captured_wave, background_mode::monthly};
    const char* names[] = {"wave", "original", "captured_wave", "monthly"};
    for (std::size_t index = 0; index < 4; ++index) {
      const std::string name =
          "bg_" + std::string(names[index]) + "_" + resolution();
      if (!selected(name)) {
        continue;
      }
      render_frame(modes[index], modes[index] == background_mode::original
                                      ? 20.0
                                      : 3.0);
      capture(output_dir + "/" + name + ".png");
    }
  }

  // 40 frames at 5 fps, the cadence of docs/reference_frames/
  // motion_ribbon_5fps. The desktop reference is a 5 fps recording of a 60 fps
  // renderer, and the sampler's temporal low-pass depends on the update rate:
  // sampling it at 5 fps would feed 0.2 s deltas and nearly disable the
  // smoothing. So advance the sampler at 60 fps and save every twelfth frame.
  // Elapsed seconds go through the same startup_wave_time() conversion as
  // Original mode in the .nro. --time-base 0 shows the boot emergence, ~20 the
  // steady state the desktop recording shows.
  void capture_ribbon_motion(const std::string& output_dir) {
    // Opt-in only: 80 extra PNGs would bloat every default run. Use
    //   --only ribbon_motion
    // to produce the 5 fps sweep used by docs/screenshots/REPORT.md.
    if (options_.only == nullptr || !selected("ribbon_motion")) {
      return;
    }
    constexpr int kSubFrames = 12;  // 60 fps / 5 fps
    constexpr double kFrameStep = 1.0 / 60.0;
    apply_effects({true, true, false, true});
    navigate_to(0, 0);
    settle();
    double seconds = options_.time_base;
    for (int frame = 1; frame <= 40; ++frame) {
      for (int sub = 0; sub < kSubFrames; ++sub) {
        render_frame(background_mode::original, seconds);
        seconds += kFrameStep;
      }
      char name[64];
      std::snprintf(name, sizeof(name), "ribbon_m%03d_%s", frame,
                    resolution().c_str());
      capture(output_dir + "/" + name + ".png");
    }
  }

  void capture_painter_triangles(const std::string& output_dir) {
    const std::string name = "painter_triangles_" + resolution();
    if (!selected(name)) {
      return;
    }

    // Deliberately submit near before far. The B4 painter path must reverse
    // the two depth-enabled alpha draws (far-to-near), leaving blue visible at
    // the centre; the additive white highlight is submitted after both.
    const float left = static_cast<float>(width_) * 0.24f;
    const float right = static_cast<float>(width_) * 0.76f;
    const float top = static_cast<float>(height_) * 0.18f;
    const float bottom = static_cast<float>(height_) * 0.82f;
    const std::array<vertex, 3> near_blue{{
        {left, bottom, 0.0f, 1.0f, 0.06f, 0.22f, 0.95f, 1.0f},
        {(left + right) * 0.5f, top, 0.5f, 0.0f, 0.06f, 0.22f, 0.95f, 1.0f},
        {right, bottom, 1.0f, 1.0f, 0.06f, 0.22f, 0.95f, 1.0f},
    }};
    const std::array<vertex, 3> far_red{{
        {left, top, 0.0f, 0.0f, 0.93f, 0.10f, 0.12f, 1.0f},
        {right, top, 1.0f, 0.0f, 0.93f, 0.10f, 0.12f, 1.0f},
        {(left + right) * 0.5f, bottom, 0.5f, 1.0f, 0.93f, 0.10f, 0.12f, 1.0f},
    }};
    const std::array<vertex, 3> highlight{{
        {(left + right) * 0.5f - 24.0f, bottom * 0.62f, 0.0f, 0.0f,
         0.9f, 0.95f, 1.0f, 0.32f},
        {(left + right) * 0.5f + 24.0f, bottom * 0.62f, 1.0f, 0.0f,
         0.9f, 0.95f, 1.0f, 0.32f},
        {(left + right) * 0.5f, bottom * 0.31f, 0.5f, 1.0f,
         0.9f, 0.95f, 1.0f, 0.32f},
    }};
    const std::array<triangle_draw, 3> draws{{
        {near_blue, nullptr, 2.0f, true, openxmb::render::blend_mode::alpha},
        {far_red, nullptr, 10.0f, true, openxmb::render::blend_mode::alpha},
        {highlight, nullptr, 0.0f, false,
         openxmb::render::blend_mode::additive},
    }};

    renderer_.set_default_target();
    renderer_.begin_frame(width_, height_, true, {0.015f, 0.02f, 0.04f, 1.0f});
    renderer_.draw_textured_triangles(draws);
    renderer_.end_frame();
    ++frames_;

    std::array<unsigned char, 4> centre{};
    glReadPixels(width_ / 2, height_ / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE,
                 centre.data());
    if (centre[2] <= centre[0]) {
      ++image_errors_;
      log_line("[test] painter ordering FAILED: centre rgb(%u,%u,%u)",
               centre[0], centre[1], centre[2]);
    } else {
      log_line("[test] painter ordering: far-to-near stable sort verified "
               "(centre rgb(%u,%u,%u))",
               centre[0], centre[1], centre[2]);
    }
    capture(output_dir + "/" + name + ".png");
  }

  void capture_day_night(const std::string& output_dir) {
    apply_effects({true, true, false, true});
    navigate_to(0, 0);
    settle();
    const day_night_choice modes[] = {
        day_night_choice::day, day_night_choice::morning,
        day_night_choice::dusk, day_night_choice::evening,
        day_night_choice::night};
    const char* names[] = {"day", "morning", "dusk", "evening", "night"};
    const day_night_choice saved = options_.day_night;
    for (std::size_t index = 0; index < 5; ++index) {
      options_.day_night = modes[index];
      const std::string name =
          "day_night_" + std::string(names[index]) + "_" + resolution();
      if (!selected(name)) {
        continue;
      }
      log_line("[test] day/night %s: effective hour=%.3f night=%.3f",
               names[index],
               effective_day_night_hour(options_.day_night, options_.hour),
               gradient_for_options().night_day_blend);
      render_frame(background_mode::original, 3.0);
      capture(output_dir + "/" + name + ".png");
    }
    options_.day_night = saved;
  }

  void capture_context_panel(const std::string& output_dir) {
    const std::string name = "context_panel_" + resolution();
    if (!selected(name)) {
      return;
    }
    // Default look: rounded + glass + status bar, glow off (V8).
    apply_effects({true, false, true, true});
    // capture_debug() leaves the scene in wave mode; pin Original so the
    // Theme rail rows match the rendered background and the header below.
    xmb_.set_background_mode(xmb_background::original);
    // Theme Settings/Background: the reference options column with the
    // current value ("Original"/"Исходный") as its header.
    navigate_to(openxmb::switch_port::kThemeCategoryIndex, 1);
    settle();
    xmb_.set_context_menu(true, 0);
    log_line("[test] context menu opened for category %zu",
             openxmb::switch_port::kThemeCategoryIndex);
    render_frame(background_mode::original, 3.0);
    capture(output_dir + "/" + name + ".png");
    xmb_.set_context_menu(false, 0);
  }

  void capture_theme_month(const std::string& output_dir) {
    const std::string name = "theme_month_" + resolution();
    if (!selected(name)) {
      return;
    }
    apply_effects({true, false, true, true});
    xmb_.set_background_mode(xmb_background::original);
    // Theme Settings rail, row 0 is Colour (month palette).
    navigate_to(openxmb::switch_port::kThemeCategoryIndex, 0);
    settle();
    xmb_.set_context_menu(true, 0);
    render_frame(background_mode::original, 3.0);
    capture(output_dir + "/" + name + ".png");
    xmb_.set_context_menu(false, 0);
  }

  void capture_theme_swap(const std::string& output_dir) {
    // Background-specific rows must swap: Original shows ribbon/sparkles/glow/
    // speed, Waves shows wave speed/amplitude/layers/motion.
    apply_effects({true, false, true, true});
    xmb_.set_background_mode(xmb_background::original);
    navigate_to(openxmb::switch_port::kThemeCategoryIndex, 0);
    settle();
    const std::string original_name =
        "theme_original_rail_" + resolution();
    if (selected(original_name)) {
      render_frame(background_mode::original, 3.0);
      capture(output_dir + "/" + original_name + ".png");
    }
    log_line("[test] theme original rows=%zu", xmb_.item_count());

    xmb_.set_background_mode(xmb_background::wave);
    const std::size_t waves_rows = xmb_.item_count();
    navigate_to(openxmb::switch_port::kThemeCategoryIndex,
                waves_rows == 0 ? 0 : waves_rows - 1);
    settle();
    const std::string waves_name = "theme_waves_rail_" + resolution();
    if (selected(waves_name)) {
      render_frame(background_mode::wave, 3.0);
      capture(output_dir + "/" + waves_name + ".png");
    }
    log_line("[test] theme waves rows=%zu", waves_rows);
    xmb_.set_background_mode(xmb_background::original);
  }

  void capture_status_styles(const std::string& output_dir) {
    apply_effects({true, false, true, true});
    xmb_.set_background_mode(xmb_background::original);
    navigate_to(0, 0);
    settle();
    const char* names[] = {"classic", "plain", "panel", "weekday", "icons"};
    for (int style = 0; style < 5; ++style) {
      status_.set_style(style);
      const std::string name =
          "status_" + std::string(names[style]) + "_" + resolution();
      if (!selected(name)) {
        continue;
      }
      render_frame(background_mode::original, 3.0);
      capture(output_dir + "/" + name + ".png");
    }
    status_.set_style(0);
  }

  void capture_boot(const std::string& output_dir) {
    if (!selected("boot_")) {
      return;
    }
    apply_effects({true, true, false, true});
    navigate_to(0, 0);
    settle();
    struct boot_case {
      double seconds;
      const char* name;
    };
    const boot_case cases[] = {
        {3.5, "boot_identity"}, {9.0, "boot_warning"},
        {17.0, "boot_reveal"}};
    for (const boot_case& scene : cases) {
      const std::string name = std::string(scene.name) + "_" + resolution();
      if (!selected(name)) {
        continue;
      }
      boot_seconds_ = scene.seconds;
      log_line("[test] boot sample %.2f s (%s)", scene.seconds, scene.name);
      render_frame(background_mode::original, scene.seconds);
      capture(output_dir + "/" + name + ".png");
    }
    boot_seconds_ = -1.0;
  }

  void capture_scale(const std::string& output_dir) {
    apply_effects({true, true, false, true});
    navigate_to(0, 0);
    settle();
    const float scales[] = {1.0f, 0.75f, 0.5f};
    for (const float scale : scales) {
      scale_ = scale;
      sync_target();
      const std::string name =
          "scale_" + trim_scale(scale) + "_" + resolution();
      if (selected(name)) {
        render_frame(background_mode::original, 3.0);
        capture(output_dir + "/" + name + ".png");
      }
    }
    scale_ = 1.0f;
    sync_target();
  }

  static std::string trim_scale(float value) {
    char buffer[16] = {};
    std::snprintf(buffer, sizeof(buffer), "%.2f", static_cast<double>(value));
    std::string text(buffer);
    while (!text.empty() && text.back() == '0') {
      text.pop_back();
    }
    if (!text.empty() && text.back() == '.') {
      text.pop_back();
    }
    return text;
  }

  void capture_debug(const std::string& output_dir) {
    // The FX debug overlay is hidden by default (stage A3). These captures
    // turn it on explicitly; they are the only images that show the FX line
    // and the Cyrillic/CJK sample.
    apply_effects({true, true, true, true, true});
    xmb_.set_debug_overlay(true);
    navigate_to(0, 0);
    settle();

    xmb_.set_background_mode(xmb_background::original);
    const std::string overlay = "fx_debug_overlay_" + resolution();
    if (selected(overlay)) {
      render_frame(background_mode::original, 3.0);
      capture(output_dir + "/" + overlay + ".png");
    }

    struct debug_background {
      xmb_background mode;
      background_mode render;
      const char* name;
    };
    // Stage B3: captured wave and monthly have real passes, so the overlay
    // label and the rendered background agree.
    const debug_background backgrounds[] = {
        {xmb_background::wave, background_mode::wave, "wave"},
        {xmb_background::original, background_mode::original, "original"},
        {xmb_background::captured_wave, background_mode::captured_wave,
         "captured_wave"},
        {xmb_background::monthly, background_mode::monthly, "monthly"},
    };
    for (const debug_background& entry : backgrounds) {
      const std::string name =
          "debug_bg_" + std::string(entry.name) + "_" + resolution();
      if (!selected(name)) {
        continue;
      }
      xmb_.set_background_mode(entry.mode);
      render_frame(entry.render, 3.0);
      capture(output_dir + "/" + name + ".png");
    }

    xmb_.set_background_mode(xmb_background::wave);
    xmb_.set_debug_overlay(false);
  }

  void capture_hints(const std::string& output_dir) {
    // The only capture that shows the bottom glyph hints (stage A6). The
    // normal scenes stay clean; --hints can also start the session with them.
    const bool previous = status_.hints_enabled();
    status_.set_hints_enabled(true);
    apply_effects({true, true, true, true});
    navigate_to(0, 0);
    settle();
    const std::string name = "hints_on_" + resolution();
    if (selected(name)) {
      render_frame(background_mode::original, 3.0);
      capture(output_dir + "/" + name + ".png");
    }
    status_.set_hints_enabled(previous);
  }

  static std::string slug(std::string_view value) {
    std::string out;
    for (char ch : value) {
      if (ch >= 'A' && ch <= 'Z') {
        ch = static_cast<char>(ch - 'A' + 'a');
      }
      if ((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9')) {
        out.push_back(ch);
      } else if (!out.empty() && out.back() != '_') {
        out.push_back('_');
      }
    }
    while (!out.empty() && out.back() == '_') {
      out.pop_back();
    }
    return out;
  }

  options options_{};
  SDL_Window* window_ = nullptr;
  SDL_GLContext context_ = nullptr;
  renderer renderer_{};
  xmb_screen xmb_{};
  status_bar status_{};
  boot_overlay boot_{};
  render_target target_{};
  render_target blur_a_{};
  render_target blur_b_{};
  render_target msaa_bg_{};
  render_target msaa_ui_{};
  render_target ui_resolve_{};
  openxmb::render::texture media_background_{};
  int aa_samples_ = 1;
  int width_ = 0;
  int height_ = 0;
  float scale_ = 1.0f;
  double now_ = 10.0;
  // < 0: no boot overlay. Otherwise the boot timeline sample drawn on top.
  double boot_seconds_ = -1.0;
  std::uint64_t frames_ = 0;
  std::uint64_t gl_errors_ = 0;
  std::uint64_t fbo_errors_ = 0;
  std::uint64_t image_errors_ = 0;
  bool sdl_ready_ = false;
  bool image_ready_ = false;
};

}  // namespace

int main(int argc, char** argv) {
  options opts;
  bool resize_test = false;
  for (int index = 1; index < argc; ++index) {
    const std::string_view arg(argv[index]);
    auto next = [&]() -> const char* {
      return index + 1 < argc ? argv[++index] : nullptr;
    };
    if (arg == "--width") {
      const char* value = next();
      if (value != nullptr) {
        opts.width = std::atoi(value);
      }
    } else if (arg == "--height") {
      const char* value = next();
      if (value != nullptr) {
        opts.height = std::atoi(value);
      }
    } else if (arg == "--out") {
      const char* value = next();
      if (value != nullptr) {
        opts.output = value;
      }
    } else if (arg == "--romfs") {
      const char* value = next();
      if (value != nullptr) {
        opts.romfs = value;
      }
    } else if (arg == "--only") {
      const char* value = next();
      if (value != nullptr) {
        opts.only = value;
      }
    } else if (arg == "--month") {
      const char* value = next();
      if (value != nullptr) {
        opts.month = std::atoi(value) - 1;
      }
    } else if (arg == "--hour") {
      const char* value = next();
      if (value != nullptr) {
        opts.hour = static_cast<float>(std::atof(value));
      }
    } else if (arg == "--titles") {
      const char* value = next();
      if (value != nullptr) {
        opts.titles = std::atoi(value);
      }
    } else if (arg == "--music-tracks") {
      const char* value = next();
      if (value != nullptr) {
        opts.music_tracks = std::atoi(value);
      }
    } else if (arg == "--hints") {
      opts.hints = true;
    } else if (arg == "--blur") {
      const char* value = next();
      if (value != nullptr && !parse_blur_quality(value, opts.blur)) {
        std::fprintf(stderr, "[test] invalid --blur value: %s\n", value);
        return 2;
      }
    } else if (arg == "--daynight") {
      const char* value = next();
      if (value != nullptr && !parse_day_night_choice(value, opts.day_night)) {
        std::fprintf(stderr, "[test] invalid --daynight value: %s\n", value);
        return 2;
      }
    } else if (arg == "--time") {
      const char* value = next();
      if (value != nullptr) {
        opts.time_override = std::atof(value);
      }
    } else if (arg == "--time-base") {
      const char* value = next();
      if (value != nullptr) {
        opts.time_base = std::atof(value);
      }
    } else if (arg == "--no-particles") {
      opts.particles = false;
    } else if (arg == "--no-waves") {
      opts.waves = false;
    } else if (arg == "--aa") {
      const char* value = next();
      if (value != nullptr) {
        if (std::strcmp(value, "auto") == 0) {
          opts.aa_samples = 0;
        } else if (std::strcmp(value, "off") == 0) {
          opts.aa_samples = 1;
        } else if (std::strcmp(value, "2") == 0) {
          opts.aa_samples = 2;
        } else if (std::strcmp(value, "4") == 0) {
          opts.aa_samples = 4;
        } else {
          std::fprintf(stderr, "[test] invalid --aa value: %s\n", value);
          return 2;
        }
      }
    } else if (arg == "--real-titles") {
      const char* value = next();
      if (value != nullptr) {
        opts.real_titles = std::atoi(value);
      }
    } else if (arg == "--background-image") {
      opts.background_image = next();
    } else if (arg == "--media-probe") {
      const char* value = next();
      if (value != nullptr) {
        opts.media_probe = std::strtoull(value, nullptr, 16);
      }
    } else if (arg == "--config-probe") {
      opts.config_probe = true;
    } else if (arg == "--lang") {
      const char* value = next();
      if (value != nullptr && std::strcmp(value, "ru") == 0) {
        opts.language = openxmb::switch_port::ui_language::russian;
      } else if (value != nullptr && std::strcmp(value, "en") == 0) {
        opts.language = openxmb::switch_port::ui_language::english;
      } else {
        std::fprintf(stderr, "[test] invalid --lang value: %s\n", value);
        return 2;
      }
    } else if (arg == "--resize-test") {
      resize_test = true;
    } else if (arg == "--help") {
      std::printf("usage: %s [--width N] [--height N] [--out DIR] "
                  "[--romfs DIR] [--only NAME] [--month 1-12] [--hour H] "
                  "[--titles N] [--music-tracks N] [--hints] "
                  "[--blur off|simplified|full] "
                  "[--daynight auto|day|morning|dusk|evening|night] "
                  "[--time SECONDS] [--time-base SECONDS] "
                  "[--no-particles] [--no-waves] [--aa auto|off|2|4] "
                  "[--lang en|ru] [--real-titles N] [--background-image FILE] "
                  "[--media-probe HEXID] [--config-probe] [--resize-test]\n",
                  argv[0]);
      return 0;
    }
  }

  // libnx paths are fixed strings in production. Keep harness output in the
  // plainly named, ignored sdmc-fake/ directory; the ephemeral `sdmc:` link
  // preserves production path spelling without a second resource layer.
  mkdir("sdmc-fake", 0777);
  unlink("sdmc:");
  rmdir("sdmc:");
  if (symlink("sdmc-fake", "sdmc:") != 0) {
    std::fprintf(stderr, "[test] symlink(sdmc-fake, sdmc:) failed: %s\n",
                 std::strerror(errno));
    return 2;
  }
  unlink("romfs:");
  rmdir("romfs:");
  if (symlink(opts.romfs, "romfs:") != 0) {
    std::fprintf(stderr, "[test] symlink(%s, romfs:) failed: %s\n", opts.romfs,
                 std::strerror(errno));
    return 2;
  }

  harness app;
  if (!app.init(opts)) {
    app.shutdown();
    return 1;
  }
  if (resize_test) {
    app.run_resize_test(opts.output);
  } else {
    app.run_scenarios(opts.output);
  }
  const bool ok = app.passed();
  app.shutdown();
  return ok ? 0 : 1;
}
