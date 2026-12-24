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

export module xmb.render;

export namespace xmb::render {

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

// Everything drawn while it is set grows around the top left corner of the
// screen, moves by x and y (pixels) and fades: a part of a menu on its way.
struct motion {
  float scale = 1.0f;
  float x = 0.0f;
  float y = 0.0f;
  float alpha = 1.0f;  // above 1 brightens what is dimmed
};

// Shape and material of the cloth that moves behind the interface. Lengths are
// in NDC (the screen is 2 high), see shaders/silk.vert.
struct wave_look {
  int sheets = 0;          // 0 = only the gradient
  float centre = 0.0f;
  float spread = 0.0f;     // distance between sheets
  float amplitude = 0.0f;
  float width = 0.0f;      // half width of a sheet
  float twist = 0.0f;
  float curl = 0.0f;       // depth of the folds, 1 = as deep as the cloth is wide
  float frequency = 1.0f;
  float folds = 1.0f;      // folds across the cloth
  float flare = 0.0f;      // how much the ends open
  float density = 0.0f;    // light caught by open cloth; folds catch many times more
  float strength = 1.0f;
  float hem = 0.0f;
  float threads = 0.0f;    // > 0: draw this many threads instead of cloth
  int kind = 0;            // 0 cloth, 1 hanging curtain, 2 flat veil
  float soft = 0.0f;       // 0 = crisp edge, 1 = melts away
};

struct background_params {
  float time_seconds = 0.0f;
  float brightness = 1.0f;
  color top{};
  color bottom{};
  color wave{};
  wave_look look{};
  float sparks = 0.0f;     // 0 = none
  bool backdrop = true;    // false = only the cloth, over what is there
};

// Planar YUV 4:2:0, rows tightly packed.
struct video_frame {
  int width = 0;
  int height = 0;
  const std::uint8_t* planes[3] = {};
};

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

// A model of a 3D scene on the graphics side.
class scene_mesh {
 public:
  scene_mesh() = default;
  scene_mesh(const scene_mesh&) = delete;
  scene_mesh& operator=(const scene_mesh&) = delete;
  scene_mesh(scene_mesh&&) noexcept = default;
  scene_mesh& operator=(scene_mesh&&) noexcept = default;
  [[nodiscard]] bool valid() const noexcept { return array_ != 0; }

 private:
  std::uint32_t array_ = 0;
  std::uint32_t buffers_[2] = {};
  int count_ = 0;

  friend class renderer;
};

// In pixels.
struct glass_look {
  float radius = 24.0f;
  float lens = 24.0f;       // width of the edge that bends the light
  float thickness = 20.0f;  // how far it bends it
  float frost = 0.6f;       // 0 = clear, 1 = all blurred
  float shadow = 0.0f;      // width of the shadow around it
  float unit = 1.0f;        // one unit of the layout
};

struct scene_draw {
  const float* model = nullptr;  // 16 numbers, column by column
  color tint{};
  float uv[4] = {0.0f, 0.0f, 1.0f, 1.0f};  // offset, scale
  bool see_through = false;    // the picture's own transparency counts
  bool writes_depth = true;
  bool lit = false;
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
  // A picture as large as the screen: made once and filled again and again, so
  // it does not depend on a large free piece of memory later on.
  bool create_picture(int width, int height, texture& out);
  bool fill_picture(texture& out, const std::uint8_t* rgba);
  bool create_texture(int width, int height, const std::uint8_t* rgba,
                      texture& out);

  // One picture of a moving background: DXT1/3/5 blocks or RGBA8 (format 0).
  // Reuses the texture when the size stays. Without mipmaps.
  bool update_texture(texture& out, int width, int height, int format, const std::uint8_t* data,
                      std::size_t size);
  // The GPU reads DXT pictures.
  [[nodiscard]] bool reads_dxt() const noexcept;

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
  // Gives a target of one sample a depth buffer, for scenes.
  bool add_depth(render_target& target);
  bool create_multisample_target(int width, int height, int samples,
                                 render_target& out);

  // Resolves a multisampled target into a single-sample target of the same
  // size (glBlitFramebuffer resolve). No-op when the source is single-sample.
  void resolve_target(const render_target& source, render_target& destination);
  // A picture drawn strip by strip into a target of its width and a part of its
  // height; `from` counts from below. Between the two calls everything is drawn as if the
  // target were whole. `plain` is a target of the size of the strip.
  void begin_band(render_target& band, int full_height, int from);
  void resolve_band(const render_target& band, render_target& plain, render_target& whole, int from);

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

  // Smooths stair steps of `source` into `destination` (same size).
  void draw_smooth(const render_target& source, render_target& destination);

  // Fullscreen gradient and cloth. Draws into the current target.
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
  // `fill` cuts off what a picture of another shape has too much.
  void draw_rounded_image(const texture& image, const rect& destination,
                          color tint, float corner_radius, bool fill = false);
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

  // Panes of liquid glass show what is behind them: `sharp` and its blurred
  // copy. Set both before draw_glass().
  void set_glass_source(const render_target& sharp, const render_target& blurred);
  bool copy_screen(render_target& into);  // of the same size as the screen
  void draw_glass(const rect& pane, color tint, float amount, const glass_look& look);
  // The alpha of a picture cast in the same glass; `bevel` is the width of its edge.
  void draw_glass_icon(const texture& shape, const rect& place, color tint, float bevel);

  // 3D scenes. Corners are eight numbers: place, normal, place in the picture.
  bool create_scene_mesh(std::span<const float> corners, std::span<const std::uint16_t> indices, scene_mesh& out);
  void destroy_scene_mesh(scene_mesh& value);
  void tile_texture(texture& value);
  void begin_scene(const render_target& target, const float* view, const float* lamp, const float* light);
  void draw_scene_mesh(const scene_mesh& mesh, const texture* image, const scene_draw& how);
  void end_scene();

  // A film: upload a decoded frame, then draw it. `behind` is a second one, the
  // background of the menu; forget_video() frees its textures.
  bool upload_video(const video_frame& frame, bool behind = false);
  void draw_video(const rect& destination, color tint = {}, float corner_radius = 0.0f, bool behind = false);
  void forget_video();

  // Text styles are created once (normally during init). prepare_text()
  // shapes and rasterizes a UTF-8 string into the step 4 glyph atlas and
  // returns a stable line id, or -1 when the cache is full.
  int add_text_style(int pixel_size, bool all_shared);
  int prepare_text(int style, std::string_view utf8);

  // Text cache pressure. When text_cache_full() is true the owner of the line
  // ids forgets them and calls reset_text_cache() between frames.
  [[nodiscard]] bool text_cache_full() const noexcept;
  void reset_text_cache();
  // Once a frame, before its texts.
  void begin_text();
  // Another font for every style, see TextRenderer. True when it changed: then
  // the line ids are to be forgotten as above.
  bool use_font(int choice);

  // Width of a prepared line at its shaped pixel size.
  [[nodiscard]] float text_width(int text_id) const;

  // Draws a prepared line. `scale` scales the shaped size (step 4 uses
  // drawable_height / 720). Shadow and glow are expressed in pixels and
  // are scaled together with the glyphs.
  void draw_text(int text_id, float x, float baseline, color tint,
                 float scale = 1.0f, float shadow_pixels = 2.0f,
                 float glow = 0.0f);

  void set_motion(const motion& way);  // {} puts it back

  // Scissor stack. Rectangles are in framebuffer pixels with a top-left
  // origin. The backend converts to GL's bottom-left convention.
  void push_clip(const rect& bounds);
  void pop_clip();

  // Number of GPU draw submissions in the current frame (diagnostics).
  [[nodiscard]] int draw_calls() const noexcept;

 private:
  struct impl;
  bool arrived(const texture& there, const std::uint8_t* rgba);
  std::unique_ptr<impl> impl_;
};

}  // namespace xmb::render
