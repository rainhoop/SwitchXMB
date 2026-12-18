// Backend-neutral 2D renderer for the OpenXMB Switch port.
//
// Public types contain no Vulkan or OpenGL names. The GLES backend lives in
// render_gles.cpp; a future deko3d/Vulkan backend only has to provide another
// implementation of this module.
//
// Coordinates are in framebuffer pixels with the origin at the top-left,
// matching SDL and the row order of decoded PNG pixels. Text uses a baseline
// anchor and a pixel size, matching the desktop xmb_canvas convention.

module;

#include <cstdint>
#include <memory>
#include <span>
#include <string_view>

export module openxmb.switch_render;

export namespace openxmb::render {

struct color {
  float r = 1.0f;
  float g = 1.0f;
  float b = 1.0f;
  float a = 1.0f;
};

struct rect {
  float x = 0.0f;
  float y = 0.0f;
  float width = 0.0f;
  float height = 0.0f;

  [[nodiscard]] constexpr bool empty() const noexcept {
    return width <= 0.0f || height <= 0.0f;
  }
};

struct uv_rect {
  float u0 = 0.0f;
  float v0 = 0.0f;
  float u1 = 1.0f;
  float v1 = 1.0f;
};

// Blend state for one batched quad. `alpha` is the normal straight-alpha
// "src * src.a + dst * (1 - src.a)" path; `additive` adds
// "src * src.a" to the destination for glows and highlights. The renderer
// always restores the requested function before each batch, so an additive
// draw cannot leak into later alpha draws.
enum class blend_mode {
  alpha,
  additive,
  // `src + dst` with no alpha multiply: for a texture whose rgb already
  // carries the intensity (premultiplied glows such as the wave bloom).
  additive_premultiplied,
};

// One textured quad. Rotation is clockwise around the quad centre.
struct quad {
  rect destination{};
  uv_rect uv{};
  color tint{};
  float rotation_radians = 0.0f;
  blend_mode blend = blend_mode::alpha;
};

// Signed-distance rounded rectangle style. Corner radius and border width are
// in framebuffer pixels, like rect, so callers transform logical XMB units
// before drawing. The border is drawn inside the shape.
struct rounded_rect_style {
  float corner_radius = 0.0f;
  float border_width = 0.0f;
  color border_color{};
};

class texture;

// Interleaved position / UV / colour vertex for arbitrary triangle meshes.
// The layout matches the GLES vertex shader used by the quad batch.
struct vertex {
  float x = 0.0f;
  float y = 0.0f;
  float u = 0.0f;
  float v = 0.0f;
  float r = 1.0f;
  float g = 1.0f;
  float b = 1.0f;
  float a = 1.0f;
};

// One projected theme/UI triangle list. `distance` is the average camera-space
// depth calculated by the theme importer: larger means farther away, matching
// desktop raf_runtime.cpp's stable far-to-near order. Switch root XMB remains
// 2D; this is the no-depth-buffer approximation for future theme geometry.
//
// The caller owns `vertices` and `image` for the duration of the call. The
// renderer uses a fixed pointer array and stable insertion sort, so submitting
// these draws does not allocate in the render loop.
struct triangle_draw {
  std::span<const vertex> vertices{};
  const texture* image = nullptr;
  float distance = 0.0f;
  bool depth = true;
  blend_mode blend = blend_mode::alpha;
};

enum class background_mode {
  wave,
  original,
  captured_wave,
  monthly,
  // Stage V5: a user-supplied full-screen image (per-game or global). The
  // renderer covers the frame, preserving the image aspect ratio.
  image,
};

struct background_params {
  background_mode mode = background_mode::wave;
  float time_seconds = 0.0f;
  float brightness = 1.0f;
  // Wave/ribbon tint. In original mode this is the desktop effect colour
  // (bottom * 1.6 clamped, 35 % towards white), not the raw theme anchor.
  color theme{0.807f, 0.276f, 0.268f, 1.0f};
  // Original/monthly gradient. `direct_span` > 0 selects the manual diagonal
  // ramp (resolve_manual_background_gradient); 0 selects the month envelope.
  color top{0.807f, 0.276f, 0.268f, 1.0f};
  color bottom{0.807f, 0.276f, 0.268f, 1.0f};
  float night = 0.0f;
  float direct_span = 0.0f;
  // Simple Waves animation controls (V10.2). `wave_rise` is the 0..1 startup
  // reveal, `wave_pulse_seconds` is the time since a category change (>= 0.62
  // disables the swell), `wave_layers` is 2..4 and `wave_amplitude` scales the
  // crest height from config.txt.
  float wave_rise = 1.0f;
  float wave_pulse_seconds = 99.0f;
  int wave_layers = 4;
  float wave_amplitude = 1.0f;
  // Desktop procedural_wave_renderer switches (config theme.waves /
  // theme.particles). Original mode keeps the desktop defaults on.
  bool waves_enabled = true;
  bool particles_enabled = true;
  // Set only by background_mode::image. Owned by the caller; draw_background
  // never destroys or modifies it.
  const texture* image = nullptr;
  // Desktop config particleColor; white when the theme does not override it.
  color particle_color{1.0f, 1.0f, 1.0f, 1.0f};
};

// The desktop Original background is a composition, not one shader:
//   1. MonthlyBackgroundRenderer draws the opaque month gradient.
//   2. ProceduralWaveRenderer draws the 100 x 100 ribbon grid with
//      src-alpha/one-minus-src-alpha.
//   3. The same renderer draws additive instanced sparkles.
// `background_mode::original` performs exactly that sequence in the GLES
// backend. `background_mode::monthly` remains the standalone gradient.

// Opaque GPU texture handle. Creation and destruction go through renderer.
class texture {
 public:
  texture() = default;
  texture(const texture&) = delete;
  texture& operator=(const texture&) = delete;
  texture(texture&&) noexcept = default;
  texture& operator=(texture&&) noexcept = default;

  [[nodiscard]] bool valid() const noexcept { return id_ != 0; }
  [[nodiscard]] int width() const noexcept { return width_; }
  [[nodiscard]] int height() const noexcept { return height_; }

 private:
  std::uint32_t id_ = 0;
  int width_ = 0;
  int height_ = 0;

  friend class renderer;
};

// Opaque offscreen colour target (RGBA8). A single-sample target owns a
// texture (so it can be sampled by the glass/blur passes); a multisample
// target owns a renderbuffer instead and must be resolved into a single-sample
// target before it can be sampled or displayed.
class render_target {
 public:
  render_target() = default;
  render_target(const render_target&) = delete;
  render_target& operator=(const render_target&) = delete;
  render_target(render_target&&) noexcept = default;
  render_target& operator=(render_target&&) noexcept = default;

  [[nodiscard]] bool valid() const noexcept { return framebuffer_ != 0; }
  [[nodiscard]] int width() const noexcept { return width_; }
  [[nodiscard]] int height() const noexcept { return height_; }
  [[nodiscard]] int samples() const noexcept { return samples_; }

 private:
  std::uint32_t framebuffer_ = 0;
  std::uint32_t texture_ = 0;
  std::uint32_t renderbuffer_ = 0;
  int width_ = 0;
  int height_ = 0;
  int samples_ = 1;

  friend class renderer;
};

class renderer {
 public:
  renderer();
  ~renderer();

  renderer(const renderer&) = delete;
  renderer& operator=(const renderer&) = delete;

  // Creates the shared programs, the quad batch, the white fallback texture
  // and the text atlas. Must be called with a current GLES context.
  bool initialize();

  // Releases every GPU resource. Safe to call more than once.
  void shutdown();

  [[nodiscard]] bool valid() const noexcept;

  // Texture creation from raw RGBA8 pixels. The pixels are copied by the
  // driver, so the caller may release them immediately.
  bool create_texture(int width, int height, const std::uint8_t* rgba,
                      texture& out);

  // PNG loading through SDL2_image (the same decoder used by step 4).
  bool load_texture(const char* path, texture& out);

  void destroy_texture(texture& value);

  bool create_render_target(int width, int height, render_target& out);

  // Highest multisample count the driver reports (>= 1). Queried at initialize()
  // from GL_MAX_SAMPLES; the desktop defaults to 4x anti-aliasing.
  [[nodiscard]] int max_samples() const noexcept;

  // Multisampled colour target (colour renderbuffer). `samples <= 1` falls
  // back to create_render_target(); a count above the driver maximum is
  // clamped. Returns false when the multisampled FBO is incomplete.
  bool create_multisample_target(int width, int height, int samples,
                                 render_target& out);

  // Resolves a multisampled target into a single-sample target of the same
  // size (glBlitFramebuffer resolve). No-op when the source is single-sample.
  void resolve_target(const render_target& source, render_target& destination);

  // Draws an offscreen target as a fullscreen textured quad into the current
  // target. Used to seed the overlay MSAA target with the composited
  // background before UI geometry is drawn. Offscreen texture V is flipped so
  // the result is upright.
  void draw_target(const render_target& source, const rect& destination,
                   blend_mode blend = blend_mode::alpha, float alpha = 1.0f);

  void destroy_render_target(render_target& value);

  // nullptr selects the default framebuffer. begin_frame() binds the current
  // target and sets its viewport; end_frame() flushes pending geometry.
  void set_target(render_target* target);
  void set_default_target();
  void begin_frame(int width, int height, bool clear, color clear_color = {});
  void end_frame();

  // Copies the offscreen target to the default framebuffer using linear
  // filtering. Used by the render-scale path from step 4.
  void blit_target_to_default(const render_target& target,
                              int destination_width, int destination_height);

  // One separable Gaussian pass into `destination` (stage B1). `axis` is 0 for
  // horizontal and 1 for vertical, `radius` is in destination pixels. The
  // pass samples the whole source target with clamp-to-edge UVs; both size
  // changes (downsample/upsample scratch targets) and the final pass are
  // handled by the caller. No allocation happens here.
  void draw_blur(const render_target& source, render_target& destination,
                 int axis, int radius);

  // Fullscreen gradient/wave pass. Draws into the current target.
  void draw_background(const background_params& params);

  // Textured quads are batched by texture and blend mode; the batch is
  // flushed when either changes or end_frame() is reached.
  void draw_image(const texture& image, const rect& destination,
                  color tint = {},
                  blend_mode blend = blend_mode::alpha);
  void draw_image(const texture& image, const quad& description);

  // Keeps the source aspect ratio inside the destination rectangle (the
  // desktop draw_image_a behaviour).
  void draw_image_centered(const texture& image, const rect& destination,
                           color tint = {});

  // Solid rectangle and vertical gradient. Both use the same vertex layout as
  // draw_mesh() and a white fallback texture.
  void draw_rect(const rect& destination, color tint,
                 blend_mode blend = blend_mode::alpha);
  void draw_gradient(const rect& destination, color top, color bottom,
                     blend_mode blend = blend_mode::alpha);

  // One-quad rounded rectangle evaluated in the fragment shader. Supports a
  // solid fill and an inside border; radius/border are in framebuffer pixels.
  // A border-only frame uses a transparent fill and a non-zero border width.
  void draw_rounded_rect(const rect& destination, color fill,
                         const rounded_rect_style& style = {});

  // Textured quad clipped to a rounded rectangle. The centred variant keeps
  // the source aspect ratio inside the destination, like draw_image_centered().
  void draw_rounded_image(const texture& image, const rect& destination,
                          color tint, float corner_radius);
  void draw_rounded_image_centered(const texture& image,
                                   const rect& destination, color tint,
                                   float corner_radius);

  // Arbitrary triangle list with per-vertex UV and colour.
  void draw_mesh(std::span<const vertex> vertices,
                 blend_mode blend = blend_mode::alpha);

  // Stable painter submission for projected theme triangles. Depth-enabled
  // alpha layers are sorted far-to-near by `distance`; additive and
  // depth-disabled layers are submitted afterward in input order. This is an
  // intentional approximation, not a substitute for a D32 depth attachment:
  // intersecting translucent triangles cannot be solved by painter ordering.
  void draw_textured_triangles(std::span<const triangle_draw> draws);

  // Glass icon background: the offscreen target whose pixels are refracted by
  // the glass shader (the desktop calls this the composited glass background).
  // Must be set after the background pass and before draw_glass_image().
  void set_glass_background(const render_target& target);
  // Optional environment material (icon_amb.png / texenv.png). Bound for
  // parity with the desktop; the pinned AuroreEngine glass shader declares
  // these samplers but does not sample them, so they do not change pixels.
  void set_glass_environment(const texture& ambient, const texture& environment);

  // True when the glass program compiled and a background target is set.
  [[nodiscard]] bool glass_ready() const noexcept;

  // Draws a prebaked liquid-glass material (the RGBA images from
  // assets/shell/normalmaps) over the current glass background.
  void draw_glass_image(const texture& material, const rect& destination,
                        color tint);

  // Status-bar frame from the desktop frame() path: a rounded border with an
  // outer glow. Refracts the current glass background when one is set (the
  // desktop behaviour) and degrades to a plain border otherwise.
  void draw_glass_frame(const rect& destination, color tint);

  // Text styles are created once (normally during init). prepare_text()
  // shapes and rasterizes a UTF-8 string into the step 4 glyph atlas and
  // returns a stable line id, or -1 when the cache is full.
  int add_text_style(int pixel_size, bool all_shared);
  int prepare_text(int style, std::string_view utf8);

  // Text cache pressure. When text_cache_full() is true the owner of the line
  // ids forgets them and calls reset_text_cache() between frames.
  [[nodiscard]] bool text_cache_full() const noexcept;
  void reset_text_cache();

  // Width of a prepared line at its shaped pixel size.
  [[nodiscard]] float text_width(int text_id) const;

  // Draws a prepared line. `scale` scales the shaped size (step 4 uses
  // drawable_height / 720). Shadow and glow are expressed in pixels and
  // are scaled together with the glyphs.
  void draw_text(int text_id, float x, float baseline, color tint,
                 float scale = 1.0f, float shadow_pixels = 2.0f,
                 float glow = 0.0f);

  // Scissor stack. Rectangles are in framebuffer pixels with a top-left
  // origin. The backend converts to GL's bottom-left convention.
  void push_clip(const rect& bounds);
  void pop_clip();

  // Number of GPU draw submissions in the current frame (diagnostics).
  [[nodiscard]] int draw_calls() const noexcept;

 private:
  struct impl;
  std::unique_ptr<impl> impl_;
};

}  // namespace openxmb::render
