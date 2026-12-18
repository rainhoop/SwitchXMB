// MaXMB XMB view (Switch port): renderer-backed drawing of the XMB view
// model's display list.
//
// xmb_view_model.{hpp,cpp} turn the navigator state into icon / text draws
// with pixel geometry; this class owns the renderer side of that list:
//   - the seven text styles (1080p pixel sizes; the draw scale is
//     height / 1080), created once in initialize();
//   - a persistent texture cache (resource path -> loaded texture), so an icon
//     is decoded once and a missing picture is logged once per session;
//   - a persistent shaped-text cache ((style, string) -> text id). The
//     renderer's TextRenderer has a fixed kMaxLines budget without eviction;
//     caching by string keeps repeated frames and revisited rows from burning
//     line slots. Once the budget is exhausted new strings fail (counted in
//     text_prepare_failures()) while every earlier line keeps drawing;
//   - a prepared scene: resolved texture pointers, final text positions, the
//     panel band / border mesh and the selected grid frame. set_scene() does
//     all allocation, texture loading and text shaping; render() only walks
//     the prepared vectors (no allocation).
//
// The renderer is a C++23 module (openxmb.switch_render), so the view is a
// module too (openxmb.switch_maxmb_view), implemented in xmb_view_render.cpp.
//
// Scope of this step: the display list of xmb_view_model (category row, flat
// rows, anchors and arrows, ghosts, picture grid, content-information panel).
// Transitions / easing, the dwell reveal of the panel, marquee, liquid-glass
// and in-view status bar/audio stay with later steps. Step 6 presents the view
// through openxmb.switch_maxmb_app (xmb_app_screen) inside main.cpp.

module;

#include "maxmb/xmb_view_model.hpp"

#include <memory>
#include <string_view>

export module openxmb.switch_maxmb_view;

import openxmb.switch_render;

export namespace maxmb {

class xmb_view {
 public:
  xmb_view();
  ~xmb_view();

  xmb_view(const xmb_view&) = delete;
  xmb_view& operator=(const xmb_view&) = delete;

  // Creates the text styles for an already initialized renderer. `width` and
  // `height` are the framebuffer pixels the view lays out for. Clears all
  // caches. Needs a current GLES context; returns false on failure.
  bool initialize(openxmb::render::renderer& renderer, int width, int height);

  // Destroys cached GPU textures and clears all caches. Call before the
  // renderer / GL context goes away. Safe to call more than once.
  void shutdown(openxmb::render::renderer& renderer);

  // Viewport change: updates the text scale and drops the prepared scene
  // until the next set_scene(). Does not touch the text or texture caches.
  void resize(int width, int height) noexcept;

  // Rebuilds the cached display list from the navigator, loads / caches the
  // icon textures, shapes new texts and resolves the draws. Allocates and
  // must be called outside the render loop.
  bool set_scene(openxmb::render::renderer& renderer,
                 const xmb_navigator& navigator,
                 const view_options& options = {});

  // Draws the prepared scene for this frame. No allocation: walks only the
  // cached vectors. `time_seconds` drives the selected grid frame's 3.4 s
  // glow.
  void render(openxmb::render::renderer& renderer,
              double time_seconds) const;

  [[nodiscard]] bool initialized() const noexcept;
  [[nodiscard]] bool scene_ready() const noexcept;
  [[nodiscard]] int width() const noexcept;
  [[nodiscard]] int height() const noexcept;
  // The model scene prepared by the last set_scene().
  [[nodiscard]] const xmb_view_scene& scene() const noexcept;

  // Diagnostics for tests and logs.
  [[nodiscard]] int prepared_icon_count() const noexcept;
  [[nodiscard]] int prepared_arrow_count() const noexcept;
  [[nodiscard]] int prepared_grid_frame_count() const noexcept;
  [[nodiscard]] int prepared_text_count() const noexcept;
  [[nodiscard]] int textures_loaded() const noexcept;
  [[nodiscard]] int textures_missing() const noexcept;
  [[nodiscard]] int text_cache_size() const noexcept;
  [[nodiscard]] int text_prepare_failures() const noexcept;

 private:
  struct impl;
  std::unique_ptr<impl> impl_;
};

}  // namespace maxmb
