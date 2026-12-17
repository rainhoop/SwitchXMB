module;

#include "log.hpp"
#include "maxmb/xmb_view_model.hpp"

#include <array>
#include <cmath>
#include <cstddef>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

module openxmb.switch_maxmb_view;

import openxmb.switch_render;

namespace maxmb {
namespace {

constexpr double kGridGlowPeriod = 3.4;  // seconds (.grid-hl animation)
constexpr float kTextShadowPixels = 2.0f;
constexpr float kPanelBandAlpha = 0.2f;
constexpr float kPanelLineAlpha = 0.36f;
constexpr float kPanelLineThickness = 2.0f;
constexpr float kGridFrameBorder = 1.0f;
constexpr float kBackdropAlpha = 0.17f;

using openxmb::render::vertex;

// Horizontal fade of the content-information rectangle: transparent 0%,
// opaque 8.5% .. 88%, transparent 100% (CSS mask-image linear-gradient).
constexpr std::array<float, 4> kFadeStop{{0.0f, 0.085f, 0.88f, 1.0f}};
constexpr std::array<float, 4> kFadeMask{{0.0f, 1.0f, 1.0f, 0.0f}};

[[nodiscard]] vertex fade_vertex(float x, float y, float alpha) noexcept {
  vertex out;
  out.x = x;
  out.y = y;
  out.u = 0.0f;
  out.v = 0.0f;
  out.r = 1.0f;
  out.g = 1.0f;
  out.b = 1.0f;
  out.a = alpha;
  return out;
}

// One rectangle with the horizontal fade mask, six vertices per span between
// the four fade stops (18 vertices).
[[nodiscard]] std::array<vertex, 18> make_faded_rect(float left, float top,
                                                     float width,
                                                     float height,
                                                     float alpha) {
  std::array<vertex, 18> out{};
  std::size_t at = 0;
  const float bottom = top + height;
  for (std::size_t span = 0; span < 3; ++span) {
    const float xa = left + width * kFadeStop[span];
    const float xb = left + width * kFadeStop[span + 1];
    const float aa = alpha * kFadeMask[span];
    const float ab = alpha * kFadeMask[span + 1];
    out[at++] = fade_vertex(xa, top, aa);
    out[at++] = fade_vertex(xa, bottom, aa);
    out[at++] = fade_vertex(xb, top, ab);
    out[at++] = fade_vertex(xb, top, ab);
    out[at++] = fade_vertex(xa, bottom, aa);
    out[at++] = fade_vertex(xb, bottom, ab);
  }
  return out;
}

[[nodiscard]] int style_for_role(view_text_role role) noexcept {
  // Style indices in xmb_view::impl::style_ids.
  switch (role) {
    case view_text_role::category: return 0;     // 22 px
    case view_text_role::item_title: return 1;   // 32 px
    case view_text_role::item_pre: return 2;     // 20 px
    case view_text_role::item_sub: return 2;     // 20 px
    case view_text_role::grid_title: return 3;   // 24 px
    case view_text_role::grid_sub: return 4;     // 19 px
    case view_text_role::panel_title: return 5;  // 42 px
    case view_text_role::panel_body: return 6;   // 24 px
  }
  return 2;
}

}  // namespace

struct xmb_view::impl {
  static constexpr int kStyleCount = 7;

  struct texture_entry {
    openxmb::render::texture texture;
    bool attempted = false;
    bool loaded = false;
  };

  struct prepared_icon {
    const openxmb::render::texture* texture = nullptr;
    float center_x = 0.0f;
    float center_y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    float alpha = 1.0f;
    float corner_radius = 0.0f;
    bool frame_backdrop = false;
  };

  struct prepared_arrow {
    const openxmb::render::texture* texture = nullptr;
    float center_x = 0.0f;
    float center_y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    float alpha = 1.0f;
  };

  struct prepared_grid_frame {
    float center_x = 0.0f;
    float center_y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    float corner_radius = 0.0f;
  };

  struct prepared_text {
    int id = -1;
    float x = 0.0f;
    float baseline = 0.0f;
    float alpha = 1.0f;
    float max_width = 0.0f;
    float natural_width = 0.0f;
    bool glow = false;
  };

  bool ready = false;
  bool scene_ready = false;
  int width = 0;
  int height = 0;
  float scale = 1.0f;
  std::array<int, kStyleCount> style_ids{{-1, -1, -1, -1, -1, -1, -1}};

  std::map<std::string, texture_entry> textures;
  int textures_loaded = 0;
  int textures_missing = 0;

  std::map<std::pair<int, std::string>, int> text_ids;
  int text_failures = 0;

  xmb_view_scene scene;
  std::vector<prepared_icon> icons;
  std::vector<prepared_arrow> arrows;
  std::vector<prepared_grid_frame> grid_frames;
  std::vector<prepared_text> texts;
  bool has_panel = false;
  std::array<vertex, 18> panel_band{};
  std::array<vertex, 18> panel_top_line{};
  std::array<vertex, 18> panel_bottom_line{};

  void clear_prepared() noexcept {
    icons.clear();
    arrows.clear();
    grid_frames.clear();
    texts.clear();
    has_panel = false;
    scene = xmb_view_scene{};
    scene_ready = false;
  }

  void shutdown(openxmb::render::renderer& renderer) {
    for (auto& item : textures) {
      if (item.second.texture.valid()) {
        renderer.destroy_texture(item.second.texture);
      }
    }
    textures.clear();
    textures_loaded = 0;
    textures_missing = 0;
    text_ids.clear();
    text_failures = 0;
    icons.clear();
    arrows.clear();
    grid_frames.clear();
    texts.clear();
    has_panel = false;
    scene = xmb_view_scene{};
    scene_ready = false;
    style_ids.fill(-1);
    ready = false;
  }

  // Loads a resource once per session. Missing files are logged and counted
  // once; later calls are answered from the cache.
  const openxmb::render::texture* acquire_texture(
      openxmb::render::renderer& renderer, const std::string& resource) {
    if (resource.empty()) return nullptr;
    const auto found = textures.find(resource);
    if (found != textures.end()) {
      return found->second.loaded ? &found->second.texture : nullptr;
    }
    texture_entry entry;
    entry.attempted = true;
    if (renderer.load_texture(resource.c_str(), entry.texture) &&
        entry.texture.valid()) {
      entry.loaded = true;
      ++textures_loaded;
    } else {
      entry.loaded = false;
      ++textures_missing;
      log_line("[MaXMB] view: texture missing %s", resource.c_str());
    }
    const auto inserted = textures.emplace(resource, std::move(entry));
    return inserted.second && inserted.first->second.loaded
               ? &inserted.first->second.texture
               : nullptr;
  }

  // Shapes a (style, string) pair once; the renderer keeps every line id for
  // the lifetime of the text atlas, so the mapping stays valid for all later
  // scenes.
  int text_id_for(openxmb::render::renderer& renderer, int style_index,
                  const std::string& text) {
    if (text.empty() || style_index < 0 || style_index >= kStyleCount) {
      return -1;
    }
    const std::pair<int, std::string> key{style_index, text};
    const auto found = text_ids.find(key);
    if (found != text_ids.end()) return found->second;
    int id = -1;
    if (style_ids[static_cast<std::size_t>(style_index)] >= 0) {
      id = renderer.prepare_text(style_ids[static_cast<std::size_t>(style_index)],
                                 text);
    }
    if (id < 0) {
      ++text_failures;
      log_line("[MaXMB] view: prepare_text failed (text line budget or empty "
               "style) style=%d text=\"%s\"",
               style_ids[static_cast<std::size_t>(style_index)], text.c_str());
    }
    text_ids.emplace(key, id);
    return id;
  }
};

xmb_view::xmb_view() : impl_(std::make_unique<impl>()) {}
xmb_view::~xmb_view() = default;

bool xmb_view::initialize(openxmb::render::renderer& renderer, int width,
                          int height) {
  if (!impl_ || !renderer.valid() || width <= 0 || height <= 0) return false;
  if (impl_->ready) impl_->shutdown(renderer);
  impl_->clear_prepared();
  impl_->width = width;
  impl_->height = height;
  impl_->scale = static_cast<float>(height) / 1080.0f;

  // 1080p pixel sizes; render() scales by height / 1080. Every style takes
  // all fonts so CJK fallbacks can shape a line.
  constexpr std::array<int, impl::kStyleCount> kStyleSizes{{
      22,  // category label (2.04vh)
      32,  // item title (2.95vh)
      20,  // item pre / sub / resting body (1.86vh)
      24,  // selected grid cell title (2.2vh)
      19,  // selected grid cell sub line (1.75vh)
      42,  // panel title (3.88vh)
      24,  // panel body (2.25vh)
  }};
  for (int i = 0; i < impl::kStyleCount; ++i) {
    impl_->style_ids[static_cast<std::size_t>(i)] =
        renderer.add_text_style(kStyleSizes[static_cast<std::size_t>(i)], true);
    if (impl_->style_ids[static_cast<std::size_t>(i)] < 0) {
      log_line("[MaXMB] view: add_text_style(%d) failed",
               kStyleSizes[static_cast<std::size_t>(i)]);
      impl_->shutdown(renderer);
      return false;
    }
  }
  impl_->ready = true;
  return true;
}

void xmb_view::shutdown(openxmb::render::renderer& renderer) {
  if (impl_) impl_->shutdown(renderer);
}

void xmb_view::resize(int width, int height) noexcept {
  if (!impl_ || width <= 0 || height <= 0) return;
  impl_->width = width;
  impl_->height = height;
  impl_->scale = static_cast<float>(height) / 1080.0f;
  // The prepared geometry was computed for the old viewport; drop it until
  // the caller rebuilds the scene. Text / texture caches remain valid.
  impl_->icons.clear();
  impl_->arrows.clear();
  impl_->grid_frames.clear();
  impl_->texts.clear();
  impl_->has_panel = false;
  impl_->scene_ready = false;
}

bool xmb_view::set_scene(openxmb::render::renderer& renderer,
                         const xmb_navigator& navigator,
                         const view_options& options) {
  if (!impl_ || !impl_->ready || !renderer.valid()) return false;
  impl& d = *impl_;
  if (d.width <= 0 || d.height <= 0) return false;

  d.icons.clear();
  d.arrows.clear();
  d.grid_frames.clear();
  d.texts.clear();
  d.has_panel = false;
  d.scene_ready = false;

  view_options build = options;
  build.width = d.width;
  build.height = d.height;
  if (!build.art_size_of) {
    // Without a caller-provided size provider, the view's own texture cache
    // answers the picture-grid fit (loading outside the render loop is fine:
    // set_scene already decodes icons and shapes text).
    build.art_size_of = [&d, &renderer](const view_icon& icon) -> art_size {
      const openxmb::render::texture* texture =
          d.acquire_texture(renderer, icon.resource);
      if (texture == nullptr) return {};
      return art_size{static_cast<double>(texture->width()),
                      static_cast<double>(texture->height())};
    };
  }

  d.scene = build_view_scene(navigator, build);
  const xmb_view_scene& scene = d.scene;

  d.icons.reserve(scene.icons.size());
  for (const view_icon_draw& draw : scene.icons) {
    impl::prepared_icon prepared;
    prepared.frame_backdrop = draw.frame_backdrop;
    if (!draw.frame_backdrop && !draw.draw_texture) continue;
    if (draw.draw_texture) {
      const openxmb::render::texture* texture =
          d.acquire_texture(renderer, draw.icon.resource);
      if (texture == nullptr && !draw.frame_backdrop) continue;
      prepared.texture = texture;
    }
    prepared.center_x = static_cast<float>(draw.center_x);
    prepared.center_y = static_cast<float>(draw.center_y);
    prepared.width = static_cast<float>(draw.width);
    prepared.height = static_cast<float>(draw.height);
    prepared.alpha = static_cast<float>(draw.alpha);
    prepared.corner_radius = static_cast<float>(draw.corner_radius);
    d.icons.push_back(prepared);
  }

  if (!scene.arrows.empty()) {
    const std::string arrow_resource(back_arrow_resource());
    const openxmb::render::texture* arrow_texture =
        d.acquire_texture(renderer, arrow_resource);
    if (arrow_texture != nullptr) {
      d.arrows.reserve(scene.arrows.size());
      const float aspect = arrow_texture->height() > 0
                               ? static_cast<float>(arrow_texture->width()) /
                                     static_cast<float>(arrow_texture->height())
                               : 1.0f;
      for (const view_arrow_draw& arrow : scene.arrows) {
        impl::prepared_arrow prepared;
        prepared.texture = arrow_texture;
        prepared.center_x = static_cast<float>(arrow.center_x);
        prepared.center_y = static_cast<float>(arrow.center_y);
        prepared.height = static_cast<float>(arrow.height);
        prepared.width = prepared.height * aspect;
        prepared.alpha = static_cast<float>(arrow.alpha);
        d.arrows.push_back(prepared);
      }
    }
  }

  d.grid_frames.reserve(scene.grid_frames.size());
  for (const view_grid_frame_draw& frame : scene.grid_frames) {
    impl::prepared_grid_frame prepared;
    prepared.center_x = static_cast<float>(frame.center_x);
    prepared.center_y = static_cast<float>(frame.center_y);
    prepared.width = static_cast<float>(frame.width);
    prepared.height = static_cast<float>(frame.height);
    prepared.corner_radius = static_cast<float>(frame.corner_radius);
    d.grid_frames.push_back(prepared);
  }

  if (scene.panel && scene.panel_geometry.width > 0.0 &&
      scene.panel_geometry.height > 0.0) {
    const view_panel_geometry& panel = scene.panel_geometry;
    const float left = static_cast<float>(panel.left);
    const float top = static_cast<float>(panel.top);
    const float width = static_cast<float>(panel.width);
    const float height = static_cast<float>(panel.height);
    d.panel_band = make_faded_rect(left, top, width, height, kPanelBandAlpha);
    d.panel_top_line =
        make_faded_rect(left, top, width, kPanelLineThickness, kPanelLineAlpha);
    d.panel_bottom_line = make_faded_rect(left, top + height - kPanelLineThickness,
                                          width, kPanelLineThickness,
                                          kPanelLineAlpha);
    d.has_panel = true;
  }

  d.texts.reserve(scene.texts.size());
  for (const view_text_draw& draw : scene.texts) {
    if (draw.text.empty() || draw.alpha <= 0.0) continue;
    const int style_index = style_for_role(draw.role);
    const int id = d.text_id_for(renderer, style_index, draw.text);
    if (id < 0) continue;
    impl::prepared_text prepared;
    prepared.id = id;
    prepared.natural_width = renderer.text_width(id) * d.scale;
    prepared.x = static_cast<float>(draw.x);
    if (draw.centered) prepared.x -= prepared.natural_width * 0.5f;
    prepared.baseline = static_cast<float>(draw.baseline);
    prepared.alpha = static_cast<float>(draw.alpha);
    prepared.max_width =
        draw.max_width > 0.0 ? static_cast<float>(draw.max_width) : 0.0f;
    prepared.glow = draw.glow;
    d.texts.push_back(prepared);
  }

  d.scene_ready = true;
  return true;
}

void xmb_view::render(openxmb::render::renderer& renderer,
                      double time_seconds) const {
  if (!impl_ || !impl_->ready || !impl_->scene_ready) return;
  const impl& d = *impl_;
  using openxmb::render::blend_mode;
  using openxmb::render::color;
  using openxmb::render::rect;
  using openxmb::render::rounded_rect_style;

  // 1. Icons in display-list order: categories, drilled anchors, ghosts, then
  //    non-selected rows / cells and the selected one last.
  for (const impl::prepared_icon& icon : d.icons) {
    const rect destination{icon.center_x - icon.width * 0.5f,
                           icon.center_y - icon.height * 0.5f, icon.width,
                           icon.height};
    if (icon.frame_backdrop) {
      renderer.draw_rect(destination,
                         color{1.0f, 1.0f, 1.0f, kBackdropAlpha * icon.alpha});
    }
    if (icon.texture != nullptr) {
      const color tint{1.0f, 1.0f, 1.0f, icon.alpha};
      if (icon.corner_radius > 0.0f) {
        renderer.draw_rounded_image_centered(*icon.texture, destination, tint,
                                             icon.corner_radius);
      } else {
        renderer.draw_image_centered(*icon.texture, destination, tint);
      }
    }
  }

  // 2. Back arrows beside the drilled anchors.
  for (const impl::prepared_arrow& arrow : d.arrows) {
    if (arrow.texture == nullptr) continue;
    const rect destination{arrow.center_x - arrow.width * 0.5f,
                           arrow.center_y - arrow.height * 0.5f, arrow.width,
                           arrow.height};
    renderer.draw_image_centered(*arrow.texture, destination,
                                 color{1.0f, 1.0f, 1.0f, arrow.alpha});
  }

  // 3. Selected grid picture frame: glowing in step with the 3.4 s title glow.
  const float pulse = static_cast<float>(
      0.5 - 0.5 * std::cos(2.0 * 3.14159265358979323846 * time_seconds /
                           kGridGlowPeriod));
  for (const impl::prepared_grid_frame& frame : d.grid_frames) {
    rounded_rect_style style;
    style.corner_radius = frame.corner_radius;
    style.border_width = kGridFrameBorder;
    style.border_color = color{1.0f, 1.0f, 1.0f, 0.55f + 0.40f * pulse};
    const rect destination{frame.center_x - frame.width * 0.5f,
                           frame.center_y - frame.height * 0.5f, frame.width,
                           frame.height};
    renderer.draw_rounded_rect(
        destination, color{1.0f, 1.0f, 1.0f, 0.12f + 0.12f * pulse}, style);
  }

  // 4. Content-information panel band and its top / bottom border lines.
  if (d.has_panel) {
    renderer.draw_mesh(d.panel_band, blend_mode::alpha);
    renderer.draw_mesh(d.panel_top_line, blend_mode::alpha);
    renderer.draw_mesh(d.panel_bottom_line, blend_mode::alpha);
  }

  // 5. Labels and panel texts in display-list order.
  const float scale = d.scale;
  const float frame_height = static_cast<float>(d.height);
  for (const impl::prepared_text& text : d.texts) {
    const bool clip =
        text.max_width > 0.0f && text.natural_width > text.max_width;
    if (clip) {
      renderer.push_clip(rect{text.x, 0.0f, text.max_width, frame_height});
    }
    renderer.draw_text(text.id, text.x, text.baseline,
                       color{1.0f, 1.0f, 1.0f, text.alpha}, scale,
                       kTextShadowPixels, text.glow ? 1.0f : 0.0f);
    if (clip) renderer.pop_clip();
  }
}

bool xmb_view::initialized() const noexcept {
  return impl_ && impl_->ready;
}

bool xmb_view::scene_ready() const noexcept {
  return impl_ && impl_->scene_ready;
}

int xmb_view::width() const noexcept { return impl_ ? impl_->width : 0; }

int xmb_view::height() const noexcept { return impl_ ? impl_->height : 0; }

const xmb_view_scene& xmb_view::scene() const noexcept {
  return impl_->scene;
}

int xmb_view::prepared_icon_count() const noexcept {
  return impl_ ? static_cast<int>(impl_->icons.size()) : 0;
}

int xmb_view::prepared_arrow_count() const noexcept {
  return impl_ ? static_cast<int>(impl_->arrows.size()) : 0;
}

int xmb_view::prepared_grid_frame_count() const noexcept {
  return impl_ ? static_cast<int>(impl_->grid_frames.size()) : 0;
}

int xmb_view::prepared_text_count() const noexcept {
  return impl_ ? static_cast<int>(impl_->texts.size()) : 0;
}

int xmb_view::textures_loaded() const noexcept {
  return impl_ ? impl_->textures_loaded : 0;
}

int xmb_view::textures_missing() const noexcept {
  return impl_ ? impl_->textures_missing : 0;
}

int xmb_view::text_cache_size() const noexcept {
  return impl_ ? static_cast<int>(impl_->text_ids.size()) : 0;
}

int xmb_view::text_prepare_failures() const noexcept {
  return impl_ ? impl_->text_failures : 0;
}

}  // namespace maxmb
