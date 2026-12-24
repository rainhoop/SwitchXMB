// GLES 3.x implementation of xmb.render.
//
// This is the step 4 rendering code moved behind the backend-neutral module:
// one dynamic quad VBO, the FreeType/HarfBuzz glyph atlas, the fullscreen
// wave/original background programs and an optional RGBA8 offscreen target.

module;

#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>

#include "image_texture.hpp"
#include "lasting.hpp"
#include "log.hpp"
#include "xmb_shaders.hpp"
#include "quad_batch.hpp"
#include "text_renderer.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

module xmb.render;

namespace xmb::render {
namespace {

constexpr int kQuadCapacity = 2048;
constexpr int kMeshVertexCapacity = 8192;
constexpr int kTriangleDrawCapacity = 256;
constexpr int kClipStackCapacity = 16;

struct OverlayProgram {
  GLuint program = 0;
  GLint viewport_location = -1;
  GLint texture_location = -1;
};

constexpr int kSilkColumns = 160;
constexpr int kSilkRows = 48;
constexpr int kSparks = 260;

GLuint compile_shader(GLenum type, const char* source, const char* label) {
  const GLuint shader = glCreateShader(type);
  glShaderSource(shader, 1, &source, nullptr);
  glCompileShader(shader);

  GLint compiled = GL_FALSE;
  glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);

  GLint log_length = 0;
  glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &log_length);
  char info_log[4096] = {};
  GLsizei written = 0;
  if (log_length > 0) {
    glGetShaderInfoLog(shader, sizeof(info_log), &written, info_log);
  }

  if (compiled != GL_TRUE) {
    log_line("[gfx] %s does not compile: %s", label,
             written > 0 ? info_log : "(empty)");
    glDeleteShader(shader);
    return 0;
  }
  return shader;
}

GLuint link_program(GLuint vertex_shader, GLuint fragment_shader,
                    const char* label) {
  const GLuint program = glCreateProgram();
  glAttachShader(program, vertex_shader);
  glAttachShader(program, fragment_shader);
  glLinkProgram(program);

  GLint linked = GL_FALSE;
  glGetProgramiv(program, GL_LINK_STATUS, &linked);

  GLint log_length = 0;
  glGetProgramiv(program, GL_INFO_LOG_LENGTH, &log_length);
  char info_log[4096] = {};
  GLsizei written = 0;
  if (log_length > 0) {
    glGetProgramInfoLog(program, sizeof(info_log), &written, info_log);
  }

  if (linked != GL_TRUE) {
    log_line("[gfx] %s does not link: %s", label,
             written > 0 ? info_log : "(empty)");
  }

  glDetachShader(program, vertex_shader);
  glDetachShader(program, fragment_shader);

  if (linked != GL_TRUE) {
    glDeleteProgram(program);
    return 0;
  }
  return program;
}

// Compiles one vertex/fragment pair.
GLuint build_program(const char* vertex_source, const char* fragment_source,
                     const char* label) {
  const GLuint vertex_shader = compile_shader(GL_VERTEX_SHADER, vertex_source, label);
  if (vertex_shader == 0) return 0;
  const GLuint fragment_shader = compile_shader(GL_FRAGMENT_SHADER, fragment_source, label);
  const GLuint program =
      fragment_shader == 0 ? 0 : link_program(vertex_shader, fragment_shader, label);
  glDeleteShader(vertex_shader);
  if (fragment_shader != 0) glDeleteShader(fragment_shader);
  return program;
}

bool create_overlay_program(GLuint vertex_shader, const char* fragment_source,
                            const char* fragment_label,
                            const char* program_label, OverlayProgram& out) {
  const GLuint fragment_shader =
      compile_shader(GL_FRAGMENT_SHADER, fragment_source, fragment_label);
  if (fragment_shader == 0) {
    return false;
  }

  out.program = link_program(vertex_shader, fragment_shader, program_label);
  glDeleteShader(fragment_shader);
  if (out.program == 0) {
    return false;
  }

  out.viewport_location = glGetUniformLocation(out.program, "u_viewport");
  out.texture_location = glGetUniformLocation(out.program, "u_texture");
  if (out.viewport_location < 0 || out.texture_location < 0) {
    log_line("[gfx] %s required uniform missing", program_label);
    glDeleteProgram(out.program);
    out = {};
    return false;
  }
  return true;
}

[[nodiscard]] vertex make_vertex(float x, float y, float u, float v,
                                 color tint) {
  return vertex{x, y, u, v, tint.r, tint.g, tint.b, tint.a};
}

constexpr int kRoundedQuadCapacity = 512;
constexpr int kRoundedVertexCapacity = kRoundedQuadCapacity * 6;

// The rounded-rectangle program needs the SDF parameters and the border colour
// in addition to the regular vertex fields. It uses its own preallocated VBO
// so the step 4/5 quad vertex layout stays untouched.
struct ShapeVertex {
  float x;
  float y;
  float u;
  float v;
  float r;
  float g;
  float b;
  float a;
  float border_r;
  float border_g;
  float border_b;
  float border_a;
  float half_width;
  float half_height;
  float radius;
  float border_width;
};

class ShapeBatch {
 public:
  ShapeBatch() = default;
  ~ShapeBatch() { shutdown(); }

  ShapeBatch(const ShapeBatch&) = delete;
  ShapeBatch& operator=(const ShapeBatch&) = delete;

  bool init() {
    shutdown();

    glGenVertexArrays(1, &vao_);
    glGenBuffers(1, &vbo_);
    if (vao_ == 0 || vbo_ == 0) {
      log_line("[gfx] shape batch: glGenVertexArrays/glGenBuffers failed");
      shutdown();
      return false;
    }

    glBindVertexArray(vao_);
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(sizeof(ShapeVertex) *
                                         kRoundedVertexCapacity),
                 nullptr, GL_DYNAMIC_DRAW);

    const auto attribute = [](GLuint index, GLint components,
                              std::size_t offset) {
      glEnableVertexAttribArray(index);
      glVertexAttribPointer(index, components, GL_FLOAT, GL_FALSE,
                            sizeof(ShapeVertex),
                            reinterpret_cast<const void*>(offset));
    };
    attribute(0, 2, offsetof(ShapeVertex, x));
    attribute(1, 2, offsetof(ShapeVertex, u));
    attribute(2, 4, offsetof(ShapeVertex, r));
    attribute(3, 4, offsetof(ShapeVertex, border_r));
    attribute(4, 4, offsetof(ShapeVertex, half_width));

    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);

    const GLenum error = glGetError();
    if (error != GL_NO_ERROR) {
      log_line("[gfx] shape batch: glGetError after init: 0x%04x", error);
      shutdown();
      return false;
    }

    return true;
  }

  void shutdown() {
    if (vbo_ != 0) {
      glDeleteBuffers(1, &vbo_);
      vbo_ = 0;
    }
    if (vao_ != 0) {
      glDeleteVertexArrays(1, &vao_);
      vao_ = 0;
    }
    vertex_count_ = 0;
  }

  void begin() { vertex_count_ = 0; }

  bool add_quad(float x, float y, float width, float height, float u0,
                float v0, float u1, float v1, color fill, color border,
                float radius, float border_width) {
    if (vertex_count_ + 6 > kRoundedVertexCapacity) {
      if (!overflow_logged_) {
        log_line("[gfx] shape batch overflow: capacity %d vertices, "
                 "dropping quad",
                 kRoundedVertexCapacity);
        overflow_logged_ = true;
      }
      return false;
    }

    const float half_width = width * 0.5f;
    const float half_height = height * 0.5f;
    const auto make = [&](float px, float py, float u, float v) {
      return ShapeVertex{
          px,          py,          u,
          v,           fill.r,      fill.g,
          fill.b,      fill.a,      border.r,
          border.g,    border.b,    border.a,
          half_width,  half_height, radius,
          border_width,
      };
    };

    const float x1 = x + width;
    const float y1 = y + height;
    ShapeVertex* vertices =
        &vertices_[static_cast<std::size_t>(vertex_count_)];
    vertices[0] = make(x, y, u0, v0);
    vertices[1] = make(x1, y, u1, v0);
    vertices[2] = make(x, y1, u0, v1);
    vertices[3] = make(x1, y, u1, v0);
    vertices[4] = make(x1, y1, u1, v1);
    vertices[5] = make(x, y1, u0, v1);

    vertex_count_ += 6;
    return true;
  }

  void flush() {
    if (vertex_count_ == 0 || vao_ == 0 || vbo_ == 0) {
      return;
    }

    glBindVertexArray(vao_);
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glBufferSubData(GL_ARRAY_BUFFER, 0,
                    static_cast<GLsizeiptr>(vertex_count_ *
                                            sizeof(ShapeVertex)),
                    vertices_.data());
    glDrawArrays(GL_TRIANGLES, 0, vertex_count_);
    glBindVertexArray(0);
    vertex_count_ = 0;
  }

  [[nodiscard]] int pending_vertices() const { return vertex_count_; }

 private:
  GLuint vao_ = 0;
  GLuint vbo_ = 0;
  std::array<ShapeVertex, kRoundedVertexCapacity> vertices_{};
  int vertex_count_ = 0;
  bool overflow_logged_ = false;
};

}  // namespace

struct renderer::impl {
  QuadBatch batch{};
  ShapeBatch shapes{};
  TextRenderer text{};

  OverlayProgram quad_program{};
  OverlayProgram text_program{};
  OverlayProgram rounded_program{};
  GLuint gradient_program = 0;
  GLuint silk_program = 0;
  GLuint blur_program = 0;
  GLuint smooth_program = 0;
  GLuint glass_program = 0;
  GLuint glass_icon_program = 0;
  GLuint scene_program = 0;
  GLuint video_program = 0;
  GLuint silk_vao = 0;
  GLuint silk_indices = 0;
  GLsizei silk_index_count = 0;
  GLuint glass_texture = 0;  // blurred
  GLuint glass_sharp = 0;  // blurred scene shown through the panes
  struct video_textures {
    std::array<GLuint, 3> planes{};
    int width = 0;
    int height = 0;
  };
  std::array<video_textures, 2> videos;  // the film of a game, the one behind the menu

  GLuint white_texture = 0;
  GLuint fullscreen_vao = 0;
  GLuint mesh_vao = 0;
  GLuint mesh_vbo = 0;

  std::array<vertex, kMeshVertexCapacity> mesh_vertices{};
  std::array<const triangle_draw*, kTriangleDrawCapacity> triangle_draws{};
  std::array<rect, kClipStackCapacity> clip_stack{};

  GLuint current_texture = 0;
  GLuint current_shape_texture = 0;
  GLuint current_framebuffer = 0;
  blend_mode current_quad_blend = blend_mode::alpha;
  int frame_width = 0;
  int frame_height = 0;
  int clip_depth = 0;
  int draw_calls = 0;
  // GL_MAX_SAMPLES from the current context (1 when MSAA is unavailable).
  int max_samples = 1;
  bool ready = false;
  bool dxt = false;  // reads the PS3's compressed pictures
  bool overflow_logged = false;
  bool triangle_overflow_logged = false;

  motion way{};
  bool moving = false;

  [[nodiscard]] rect moved(const rect& r) const {
    if (!moving) return r;
    return {r.x * way.scale + way.x, r.y * way.scale + way.y, r.width * way.scale, r.height * way.scale};
  }
  [[nodiscard]] color moved(color c) const {
    if (moving) c.a = std::min(1.0f, c.a * way.alpha);
    return c;
  }
  [[nodiscard]] float grown(float length) const { return moving ? length * way.scale : length; }

  bool flush_batch() {
    if (batch.pending_vertices() == 0) {
      return true;
    }
    if (quad_program.program == 0 || frame_width <= 0 || frame_height <= 0) {
      return false;
    }

    glUseProgram(quad_program.program);
    glUniform2f(quad_program.viewport_location,
                static_cast<float>(frame_width),
                static_cast<float>(frame_height));
    glUniform1i(quad_program.texture_location, 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D,
                  current_texture != 0 ? current_texture : white_texture);
    apply_blend(current_quad_blend);
    batch.flush();
    ++draw_calls;
    return true;
  }

  // Changes the blend function of the deferred quad batch. Everything queued
  // so far is flushed with its own mode first, so one additive glow cannot
  // change the appearance of earlier additive/alpha quads.
  void set_quad_blend(blend_mode mode) {
    if (mode == current_quad_blend) {
      return;
    }
    flush_batch();
    current_quad_blend = mode;
  }

  static GLint at(GLuint program, const char* name) {
    return glGetUniformLocation(program, name);
  }

  // One quad with its own program; restores nothing but the batch cache.
  void draw_custom_quad(const rect& r, color tint) {
    const float x1 = r.x + r.width;
    const float y1 = r.y + r.height;
    const std::array<vertex, 6> quad{
        make_vertex(r.x, r.y, 0.0f, 0.0f, tint), make_vertex(r.x, y1, 0.0f, 1.0f, tint),
        make_vertex(x1, r.y, 1.0f, 0.0f, tint),  make_vertex(x1, r.y, 1.0f, 0.0f, tint),
        make_vertex(r.x, y1, 0.0f, 1.0f, tint),  make_vertex(x1, y1, 1.0f, 1.0f, tint)};
    apply_blend(blend_mode::alpha);
    glBindVertexArray(mesh_vao);
    glBindBuffer(GL_ARRAY_BUFFER, mesh_vbo);
    glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(quad), quad.data());
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    current_texture = 0;
    ++draw_calls;
  }

  bool initialize_silk() {
    std::vector<std::uint16_t> indices;
    indices.reserve(static_cast<std::size_t>(kSilkColumns - 1) * (kSilkRows - 1) * 6);
    for (int row = 0; row + 1 < kSilkRows; ++row) {
      for (int column = 0; column + 1 < kSilkColumns; ++column) {
        const auto a = static_cast<std::uint16_t>(row * kSilkColumns + column);
        const auto b = static_cast<std::uint16_t>(a + kSilkColumns);
        for (const int index : {a + 0, b + 0, a + 1, a + 1, b + 0, b + 1}) {
          indices.push_back(static_cast<std::uint16_t>(index));
        }
      }
    }
    silk_index_count = static_cast<GLsizei>(indices.size());
    glGenVertexArrays(1, &silk_vao);
    glGenBuffers(1, &silk_indices);
    glBindVertexArray(silk_vao);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, silk_indices);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(indices.size() * sizeof(std::uint16_t)), indices.data(),
                 GL_STATIC_DRAW);
    glBindVertexArray(0);
    return silk_vao != 0 && silk_indices != 0;
  }

  void draw_waves(const background_params& params) {
    if (params.backdrop) draw_gradient(params);
    draw_cloth(params);
  }

  void draw_gradient(const background_params& params) {
    glDisable(GL_BLEND);
    glUseProgram(gradient_program);
    glUniform3f(at(gradient_program, "u_top"), params.top.r, params.top.g, params.top.b);
    glUniform3f(at(gradient_program, "u_bottom"), params.bottom.r, params.bottom.g,
                params.bottom.b);
    glUniform1f(at(gradient_program, "u_time"), params.time_seconds);
    glBindVertexArray(fullscreen_vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
    ++draw_calls;
  }

  void draw_cloth(const background_params& params) {
    const wave_look& look = params.look;
    if (look.sheets <= 0 || params.brightness <= 0.0f) return;
    const GLuint p = silk_program;
    glUseProgram(p);
    glUniform1f(at(p, "u_time"), params.time_seconds);
    glUniform1f(at(p, "u_aspect"), static_cast<float>(frame_width) / static_cast<float>(frame_height));
    glUniform4f(at(p, "u_shape"), look.centre, look.spread, look.amplitude, look.width);
    glUniform4f(at(p, "u_motion"), look.twist, look.curl, look.frequency, look.folds);
    glUniform3f(at(p, "u_form"), look.flare, static_cast<float>(look.kind), look.soft);
    glUniform3f(at(p, "u_grid"), static_cast<float>(kSilkColumns), static_cast<float>(kSilkRows),
                static_cast<float>(look.sheets));
    glUniform3f(at(p, "u_light"), params.wave.r, params.wave.g, params.wave.b);
    glUniform4f(at(p, "u_material"), look.density, look.strength, look.hem, look.threads);
    glUniform1f(at(p, "u_gain"), params.brightness);
    glUniform2f(at(p, "u_spark"), 0.0f, 0.0f);
    glBindVertexArray(silk_vao);
    glEnable(GL_BLEND);
    // Premultiplied: the cloth adds its light and takes some of what is behind
    // it, so shaded sides are darker and crossing folds keep their shape.
    // The flat veil is light alone: it brightens what is there and never darkens.
    glBlendFuncSeparate(GL_ONE, look.kind == 2 ? GL_ONE_MINUS_SRC_COLOR : GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE);
    glDrawElementsInstanced(GL_TRIANGLES, silk_index_count, GL_UNSIGNED_SHORT, nullptr, look.sheets);
    ++draw_calls;
    if (params.sparks > 0.0f) {
      glUniform2f(at(p, "u_spark"), 1.0f, 0.0030f);
      glUniform1f(at(p, "u_gain"), params.brightness * params.sparks);
      glDrawArraysInstanced(GL_TRIANGLES, 0, 6, kSparks);
      ++draw_calls;
    }
    glBindVertexArray(0);
    blend_over();
  }

  // What is opaque stays opaque: with one formula for colour and alpha every
  // half-transparent shape left a hole in the picture it was drawn into.
  static void blend_over() {
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  }

  static void apply_blend(blend_mode mode) {
    glEnable(GL_BLEND);
    if (mode == blend_mode::additive) {
      // Straight-alpha source, additive destination: white glow texels add
      // their tint * alpha without dimming what is already on screen.
      glBlendFunc(GL_SRC_ALPHA, GL_ONE);
    } else if (mode == blend_mode::additive_premultiplied) {
      glBlendFunc(GL_ONE, GL_ONE);
    } else {
      blend_over();
    }
  }

  bool draw_mesh_vertices(std::span<const vertex> vertices, GLuint texture_id,
                          blend_mode blend) {
    if (vertices.empty() || vertices.size() > mesh_vertices.size()) {
      return false;
    }
    flush_shapes();
    flush_batch();
    std::memcpy(mesh_vertices.data(), vertices.data(), vertices.size_bytes());
    if (moving) {
      for (std::size_t i = 0; i < vertices.size(); ++i) {
        vertex& one = mesh_vertices[i];
        one.x = one.x * way.scale + way.x;
        one.y = one.y * way.scale + way.y;
        one.a = std::min(1.0f, one.a * way.alpha);
      }
    }

    glUseProgram(quad_program.program);
    glUniform2f(quad_program.viewport_location, static_cast<float>(frame_width),
                static_cast<float>(frame_height));
    glUniform1i(quad_program.texture_location, 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D,
                  texture_id != 0 ? texture_id : white_texture);
    apply_blend(blend);

    glBindVertexArray(mesh_vao);
    glBindBuffer(GL_ARRAY_BUFFER, mesh_vbo);
    glBufferSubData(GL_ARRAY_BUFFER, 0,
                    static_cast<GLsizeiptr>(vertices.size_bytes()),
                    mesh_vertices.data());
    glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(vertices.size()));
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    ++draw_calls;
    return true;
  }

  bool flush_shapes() {
    if (shapes.pending_vertices() == 0) {
      return true;
    }
    if (rounded_program.program == 0 || frame_width <= 0 ||
        frame_height <= 0) {
      return false;
    }

    glUseProgram(rounded_program.program);
    glUniform2f(rounded_program.viewport_location,
                static_cast<float>(frame_width),
                static_cast<float>(frame_height));
    glUniform1i(rounded_program.texture_location, 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D,
                  current_shape_texture != 0 ? current_shape_texture
                                             : white_texture);
    apply_blend(blend_mode::alpha);
    shapes.flush();
    ++draw_calls;
    return true;
  }

  void bind_texture(GLuint id) {
    if (id == current_texture) {
      return;
    }
    flush_batch();
    current_texture = id;
  }

  void bind_shape_texture(GLuint id) {
    if (id == current_shape_texture) {
      return;
    }
    flush_shapes();
    current_shape_texture = id;
  }

  void apply_clip() {
    if (clip_depth <= 0) {
      glDisable(GL_SCISSOR_TEST);
      return;
    }
    const rect& clip = clip_stack[static_cast<std::size_t>(clip_depth - 1)];
    const int x = static_cast<int>(std::lround(clip.x));
    const int y = static_cast<int>(std::lround(clip.y));
    const int width = static_cast<int>(std::lround(clip.width));
    const int height = static_cast<int>(std::lround(clip.height));
    // GL scissor uses a bottom-left origin.
    const int gl_y = frame_height - y - height;
    glEnable(GL_SCISSOR_TEST);
    glScissor(x, gl_y, std::max(0, width), std::max(0, height));
  }

  bool initialize_programs() {
    const GLuint quad_vertex_shader = compile_shader(
        GL_VERTEX_SHADER, shader::kQuadVert,
        "quad.vert");
    if (quad_vertex_shader == 0) {
      return false;
    }

    const bool texture_ok = create_overlay_program(
        quad_vertex_shader, shader::kTextureFrag,
        "texture.frag", "texture program", quad_program);
    const bool text_ok =
        texture_ok &&
        create_overlay_program(quad_vertex_shader,
                               shader::kTextFrag,
                               "text.frag", "text program", text_program);
    glDeleteShader(quad_vertex_shader);
    if (!text_ok) {
      return false;
    }

    const GLuint rounded_vertex_shader = compile_shader(
        GL_VERTEX_SHADER, shader::kRoundedRectVert,
        "rounded_rect.vert");
    if (rounded_vertex_shader == 0) {
      return false;
    }
    const bool rounded_ok = create_overlay_program(
        rounded_vertex_shader,
        shader::kRoundedRectFrag,
        "rounded_rect.frag", "rounded rect program", rounded_program);
    glDeleteShader(rounded_vertex_shader);
    if (!rounded_ok) {
      return false;
    }

    GLint extensions = 0;
    glGetIntegerv(GL_NUM_EXTENSIONS, &extensions);
    for (GLint i = 0; i < extensions; ++i) {
      const auto* name = reinterpret_cast<const char*>(glGetStringi(GL_EXTENSIONS, static_cast<GLuint>(i)));
      if (name != nullptr && std::strcmp(name, "GL_EXT_texture_compression_s3tc") == 0) dxt = true;
    }

    gradient_program = build_program(shader::kFullscreenVert, shader::kGradientFrag, "gradient");
    silk_program = build_program(shader::kSilkVert, shader::kSilkFrag, "silk");
    blur_program = build_program(shader::kFullscreenVert, shader::kBlurFrag, "blur");
    smooth_program = build_program(shader::kFullscreenVert, shader::kSmoothFrag, "smooth");
    glass_program = build_program(shader::kQuadVert, shader::kGlassFrag, "glass");
    glass_icon_program = build_program(shader::kQuadVert, shader::kGlassIconFrag, "glass icon");
    video_program = build_program(shader::kQuadVert, shader::kVideoFrag, "video");
    scene_program = build_program(shader::kSceneVert, shader::kSceneFrag, "scene");
    return gradient_program != 0 && silk_program != 0 && blur_program != 0 &&
           smooth_program != 0 && glass_program != 0 && glass_icon_program != 0 && video_program != 0 && scene_program != 0;
  }

  bool initialize_buffers() {
    if (!batch.init(kQuadCapacity)) {
      log_line("[gfx] overlay quad batch unavailable");
      return false;
    }
    if (!shapes.init()) {
      log_line("[gfx] rounded shape batch unavailable");
      return false;
    }

    glGenTextures(1, &white_texture);
    glBindTexture(GL_TEXTURE_2D, white_texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    const std::uint8_t white_pixel[4] = {255, 255, 255, 255};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA,
                 GL_UNSIGNED_BYTE, white_pixel);
    glBindTexture(GL_TEXTURE_2D, 0);

    glGenVertexArrays(1, &fullscreen_vao);

    glGenVertexArrays(1, &mesh_vao);
    glGenBuffers(1, &mesh_vbo);
    if (mesh_vao == 0 || mesh_vbo == 0) {
      log_line("[gfx] mesh buffers unavailable");
      return false;
    }
    glBindVertexArray(mesh_vao);
    glBindBuffer(GL_ARRAY_BUFFER, mesh_vbo);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(sizeof(vertex) * kMeshVertexCapacity),
                 nullptr, GL_DYNAMIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(vertex),
                          reinterpret_cast<const void*>(
                              offsetof(vertex, x)));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(vertex),
                          reinterpret_cast<const void*>(
                              offsetof(vertex, u)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(vertex),
                          reinterpret_cast<const void*>(
                              offsetof(vertex, r)));
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);

    if (white_texture == 0 || fullscreen_vao == 0) {
      log_line("[gfx] white texture or fullscreen VAO unavailable");
      return false;
    }
    return initialize_silk();
  }

  bool initialize_text() {
    if (!text.init(batch, text_program.program,
                   text_program.viewport_location,
                   text_program.texture_location)) {
      log_line("[gfx] text renderer unavailable");
      return false;
    }
    return true;
  }

  void release() {
    text.shutdown();
    shapes.shutdown();
    batch.shutdown();

    if (mesh_vbo != 0) {
      glDeleteBuffers(1, &mesh_vbo);
      mesh_vbo = 0;
    }
    if (mesh_vao != 0) {
      glDeleteVertexArrays(1, &mesh_vao);
      mesh_vao = 0;
    }
    if (fullscreen_vao != 0) {
      glDeleteVertexArrays(1, &fullscreen_vao);
      fullscreen_vao = 0;
    }
    if (white_texture != 0) {
      glDeleteTextures(1, &white_texture);
      white_texture = 0;
    }
    for (const GLuint program :
         {gradient_program, silk_program, blur_program, smooth_program, glass_program, glass_icon_program, video_program,
          scene_program}) {
      if (program != 0) glDeleteProgram(program);
    }
    gradient_program = silk_program = blur_program = smooth_program = 0;
    glass_program = glass_icon_program = video_program = scene_program = 0;
    if (silk_vao != 0) glDeleteVertexArrays(1, &silk_vao);
    if (silk_indices != 0) glDeleteBuffers(1, &silk_indices);
    silk_vao = silk_indices = 0;
    for (video_textures& one : videos) {
      if (one.planes[0] != 0) glDeleteTextures(3, one.planes.data());
      one = {};
    }
    for (OverlayProgram* program :
         {&quad_program, &text_program, &rounded_program}) {
      if (program->program != 0) {
        glDeleteProgram(program->program);
        *program = {};
      }
    }
    glass_texture = glass_sharp = 0;
    ready = false;
  }
};

renderer::renderer() : impl_(std::make_unique<impl>()) {}

renderer::~renderer() { shutdown(); }

bool renderer::initialize() {
  if (!impl_) {
    return false;
  }
  if (impl_->ready) {
    return true;
  }
  const auto began = std::chrono::steady_clock::now();
  const auto passed = [began] {
    return static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count());
  };
  if (!impl_->initialize_programs()) {
    return false;
  }
  log_line("[gfx] start: %d ms, shaders", passed());
  if (!impl_->initialize_buffers()) {
    return false;
  }
  if (!impl_->initialize_text()) {
    // Step 4 kept the icon path usable when text was unavailable; do the same
    // instead of failing the whole renderer.
    log_line("[gfx] renderer: continuing without text");
  }

  // The desktop renderer defaults to 4x MSAA (config.cppm sampleCount = e4).
  // GLES 3.0 guarantees at least 4x colour renderbuffers; query the real
  // maximum so an exotic driver can be clamped instead of failing an FBO.
  GLint max_samples = 1;
  glGetIntegerv(GL_MAX_SAMPLES, &max_samples);
  impl_->max_samples = max_samples > 0 ? static_cast<int>(max_samples) : 1;

  const GLenum error = glGetError();
  if (error != GL_NO_ERROR) {
    log_line("[gfx] renderer: glGetError after init: 0x%04x", error);
  }

  impl_->ready = true;
  return true;
}

void renderer::shutdown() {
  if (impl_) {
    impl_->release();
  }
}

bool renderer::valid() const noexcept {
  return impl_ && impl_->ready;
}

namespace {

// Into the bound texture, in bands: the driver needs a copy of what it is given
// until the picture is drawn, and small pieces of memory are always there.
void upload_bands(int width, int height, const std::uint8_t* rgba) {
  const int band = std::max(16, (256 << 10) / (width * 4));
  const std::size_t row = static_cast<std::size_t>(width) * 4u;
  for (int y = 0; y < height; y += band) {
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, y, width, std::min(band, height - y), GL_RGBA, GL_UNSIGNED_BYTE,
                    rgba + static_cast<std::size_t>(y) * row);
  }
}

}  // namespace

bool renderer::create_picture(int width, int height, texture& out) {
  destroy_texture(out);
  if (!impl_ || width <= 0 || height <= 0) return false;
  GLuint id = 0;
  glGenTextures(1, &id);
  if (id == 0) return false;
  glBindTexture(GL_TEXTURE_2D, id);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
  glBindTexture(GL_TEXTURE_2D, 0);
  impl_->current_texture = 0;
  if (const GLenum error = glGetError(); error != GL_NO_ERROR) {
    log_line("[gfx] renderer: no place for a picture %dx%d: 0x%04x", width, height, error);
    glDeleteTextures(1, &id);
    return false;
  }
  out.id_ = id;
  out.width_ = width;
  out.height_ = height;
  return true;
}

bool renderer::fill_picture(texture& out, const std::uint8_t* rgba) {
  if (!impl_ || !out.valid() || rgba == nullptr) return false;
  impl_->flush_shapes();
  impl_->flush_batch();
  glBindTexture(GL_TEXTURE_2D, out.id_);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  upload_bands(out.width_, out.height_, rgba);
  glBindTexture(GL_TEXTURE_2D, 0);
  impl_->current_texture = 0;
  const GLenum error = glGetError();
  if (error != GL_NO_ERROR) {
    log_line("[gfx] renderer: picture not filled: 0x%04x", error);
    return false;
  }
  return arrived(out, rgba);
}

// A picture goes into the texture of an earlier one, band by band. Should the
// driver lose a band without a word, that part would still show the other theme:
// one column is read back and compared.
bool renderer::arrived(const texture& there, const std::uint8_t* rgba) {
  const int width = there.width_, height = there.height_, x = width / 2;
  std::vector<std::uint8_t> column(static_cast<std::size_t>(height) * 4u);
  GLuint framebuffer = 0;
  glGenFramebuffers(1, &framebuffer);
  glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
  glBindTexture(GL_TEXTURE_2D, there.id_);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, there.id_, 0);
  const bool readable = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
  if (readable) glReadPixels(x, 0, 1, height, GL_RGBA, GL_UNSIGNED_BYTE, column.data());
  glBindTexture(GL_TEXTURE_2D, 0);
  glBindFramebuffer(GL_FRAMEBUFFER, impl_->current_framebuffer);
  glDeleteFramebuffers(1, &framebuffer);
  impl_->current_texture = 0;
  if (glGetError() != GL_NO_ERROR || !readable) return true;  // no answer is no reason to go without a background
  for (int y = 0; y < height; ++y) {
    const std::size_t at = (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)) * 4u;
    if (std::memcmp(rgba + at, column.data() + static_cast<std::size_t>(y) * 4u, 3) == 0) continue;
    log_line("[gfx] renderer: a part of a picture %dx%d did not arrive, from row %d", width, height, y);
    return false;
  }
  return true;
}

bool renderer::create_texture(int width, int height, const std::uint8_t* rgba,
                              texture& out) {
  destroy_texture(out);
  if (!impl_ || width <= 0 || height <= 0 || rgba == nullptr) {
    return false;
  }

  GLuint id = 0;
  glGenTextures(1, &id);
  if (id == 0) {
    return false;
  }
  glBindTexture(GL_TEXTURE_2D, id);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER,
                  GL_LINEAR_MIPMAP_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA,
               GL_UNSIGNED_BYTE, nullptr);
  upload_bands(width, height, rgba);
  glGenerateMipmap(GL_TEXTURE_2D);
  glBindTexture(GL_TEXTURE_2D, 0);

  const GLenum error = glGetError();
  if (error != GL_NO_ERROR) {
    log_line("[gfx] renderer: texture upload %dx%d failed: 0x%04x", width,
             height, error);
    glDeleteTextures(1, &id);
    return false;
  }

  out.id_ = id;
  out.width_ = width;
  out.height_ = height;
  return true;
}

bool renderer::reads_dxt() const noexcept { return impl_ && impl_->dxt; }

bool renderer::update_texture(texture& out, int width, int height, int format,
                              const std::uint8_t* data, std::size_t size) {
  if (!impl_ || !impl_->ready || data == nullptr || (format != 0 && !impl_->dxt)) return false;
  impl_->flush_shapes();
  impl_->flush_batch();
  const GLenum kind = format == 1   ? GL_COMPRESSED_RGB_S3TC_DXT1_EXT
                      : format == 3 ? GL_COMPRESSED_RGBA_S3TC_DXT3_EXT
                                    : GL_COMPRESSED_RGBA_S3TC_DXT5_EXT;
  const bool fresh = out.id_ == 0 || out.width_ != width || out.height_ != height;
  while (glGetError() != GL_NO_ERROR) {  // of somebody else
  }
  if (fresh) {
    destroy_texture(out);
    GLuint id = 0;
    glGenTextures(1, &id);
    out.id_ = id;
    out.width_ = width;
    out.height_ = height;
  }
  glBindTexture(GL_TEXTURE_2D, out.id_);
  if (fresh) {
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  }
  if (format != 0) {
    const auto bytes = static_cast<GLsizei>(size);
    if (fresh) {
      glCompressedTexImage2D(GL_TEXTURE_2D, 0, kind, width, height, 0, bytes, data);
    } else {
      glCompressedTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, kind, bytes, data);
    }
  } else if (fresh) {
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, data);
  } else {
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, data);
  }
  glBindTexture(GL_TEXTURE_2D, 0);
  impl_->current_texture = 0;
  const GLenum error = glGetError();
  if (error == GL_NO_ERROR) return true;
  log_line("[gfx] renderer: picture %dx%d format %d refused: 0x%04x", width, height, format, error);
  if (fresh) destroy_texture(out);  // else it holds what it held, perhaps of another theme
  return false;
}

bool renderer::load_texture(const char* path, texture& out) {
  ImagePixels pixels;
  if (!load_image_pixels(path, pixels)) {
    return false;
  }
  return create_texture(pixels.width, pixels.height, pixels.rgba.data(), out);
}

void renderer::destroy_texture(texture& value) {
  if (value.id_ != 0) {
    const GLuint id = value.id_;
    glDeleteTextures(1, &id);
  }
  value = {};
}

bool renderer::create_render_target(int width, int height,
                                    render_target& out) {
  const LastingMemory lasting;
  destroy_render_target(out);
  if (width <= 0 || height <= 0) {
    return false;
  }

  GLuint texture_id = 0;
  glGenTextures(1, &texture_id);
  glBindTexture(GL_TEXTURE_2D, texture_id);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  while (glGetError() != GL_NO_ERROR) {
  }
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA,
               GL_UNSIGNED_BYTE, nullptr);
  // Without memory behind it Mesa falls over in glFramebufferTexture2D.
  if (const GLenum error = glGetError(); error != GL_NO_ERROR) {
    log_line("[gfx] renderer: no memory for an offscreen FBO %dx%d: 0x%04x", width, height, error);
    glBindTexture(GL_TEXTURE_2D, impl_ ? impl_->current_texture : 0);
    glDeleteTextures(1, &texture_id);
    return false;
  }

  GLuint framebuffer = 0;
  glGenFramebuffers(1, &framebuffer);
  glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                         texture_id, 0);
  const GLenum color_attachment = GL_COLOR_ATTACHMENT0;
  glDrawBuffers(1, &color_attachment);
  glReadBuffer(GL_COLOR_ATTACHMENT0);

  const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);

  if (status != GL_FRAMEBUFFER_COMPLETE) {
    log_line("[gfx] renderer: offscreen FBO incomplete: 0x%04x (%dx%d)",
             status, width, height);
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteTextures(1, &texture_id);
    return false;
  }

  out.framebuffer_ = framebuffer;
  out.texture_ = texture_id;
  out.renderbuffer_ = 0;
  out.width_ = width;
  out.height_ = height;
  out.samples_ = 1;

  return true;
}

int renderer::max_samples() const noexcept {
  return impl_ != nullptr ? impl_->max_samples : 1;
}

bool renderer::create_multisample_target(int width, int height, int samples,
                                         render_target& out) {
  if (!impl_ || !impl_->ready) {
    return false;
  }
  if (samples <= 1) {
    return create_render_target(width, height, out);
  }
  samples = std::min(samples, impl_->max_samples);
  if (samples <= 1) {
    return create_render_target(width, height, out);
  }
  const LastingMemory lasting;
  destroy_render_target(out);
  if (width <= 0 || height <= 0) {
    return false;
  }

  GLuint framebuffer = 0;
  glGenFramebuffers(1, &framebuffer);
  glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);

  GLuint renderbuffer = 0;
  glGenRenderbuffers(1, &renderbuffer);
  glBindRenderbuffer(GL_RENDERBUFFER, renderbuffer);
  glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_RGBA8, width,
                                   height);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                            GL_RENDERBUFFER, renderbuffer);
  const GLenum color_attachment = GL_COLOR_ATTACHMENT0;
  glDrawBuffers(1, &color_attachment);
  glReadBuffer(GL_COLOR_ATTACHMENT0);

  const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
  const GLenum error = glGetError();
  glBindRenderbuffer(GL_RENDERBUFFER, 0);
  glBindFramebuffer(GL_FRAMEBUFFER, impl_->current_framebuffer);

  if (status != GL_FRAMEBUFFER_COMPLETE || error != GL_NO_ERROR) {
    log_line("[gfx] renderer: %dx MSAA FBO incomplete: status=0x%04x "
             "err=0x%04x (%dx%d)",
             samples, status, error, width, height);
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteRenderbuffers(1, &renderbuffer);
    return false;
  }

  out.framebuffer_ = framebuffer;
  out.texture_ = 0;
  out.renderbuffer_ = renderbuffer;
  out.width_ = width;
  out.height_ = height;
  out.samples_ = samples;

  return true;
}

void renderer::resolve_target(const render_target& source,
                              render_target& destination) {
  if (!impl_ || !source.valid() || !destination.valid() ||
      source.samples_ <= 1) {
    return;
  }
  if (source.width_ != destination.width_ ||
      source.height_ != destination.height_) {
    log_line("[gfx] renderer: resolve size mismatch %dx%d -> %dx%d",
             source.width_, source.height_, destination.width_,
             destination.height_);
    return;
  }
  impl_->flush_shapes();
  impl_->flush_batch();
  glBindFramebuffer(GL_READ_FRAMEBUFFER, source.framebuffer_);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, destination.framebuffer_);
  glBlitFramebuffer(0, 0, source.width_, source.height_, 0, 0,
                    destination.width_, destination.height_,
                    GL_COLOR_BUFFER_BIT, GL_NEAREST);
  glBindFramebuffer(GL_FRAMEBUFFER, impl_->current_framebuffer);
}

void renderer::begin_band(render_target& band, int full_height, int from) {
  set_target(&band);
  begin_frame(band.width_, full_height, true, color{0.0f, 0.0f, 0.0f, 1.0f});
  glViewport(0, -from, band.width_, full_height);
}

// OpenGL ES resolves samples only into the same place, hence `plain`.
void renderer::resolve_band(const render_target& band, render_target& plain, render_target& whole, int from) {
  if (!impl_ || !plain.valid() || !whole.valid()) return;
  resolve_target(band, plain);
  const int rows = std::min(plain.height_, whole.height_ - from);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, plain.framebuffer_);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, whole.framebuffer_);
  glBlitFramebuffer(0, 0, plain.width_, rows, 0, from, plain.width_, from + rows, GL_COLOR_BUFFER_BIT, GL_NEAREST);
  glBindFramebuffer(GL_FRAMEBUFFER, impl_->current_framebuffer);
}

void renderer::draw_target(const render_target& source, const rect& destination,
                           blend_mode blend, float alpha) {
  if (!impl_ || !impl_->ready || !source.valid() || source.texture_ == 0 ||
      destination.empty()) {
    return;
  }
  impl_->flush_shapes();
  impl_->set_quad_blend(blend);
  impl_->bind_texture(source.texture_);
  // GL framebuffer row 0 is the bottom of the rendered image, so the top of
  // the destination quad samples V = 1 to keep the copy upright.
  impl_->batch.add_quad(destination.x, destination.y, destination.width,
                        destination.height, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f, 1.0f,
                        1.0f, alpha, 0.0f);
}

void renderer::destroy_render_target(render_target& value) {
  if (impl_ != nullptr && value.texture_ != 0 &&
      value.texture_ == impl_->glass_texture) {
    impl_->glass_texture = 0;
  }
  if (impl_ != nullptr && value.texture_ != 0 && value.texture_ == impl_->glass_sharp) impl_->glass_sharp = 0;
  if (value.framebuffer_ != 0) {
    const GLuint framebuffer = value.framebuffer_;
    glDeleteFramebuffers(1, &framebuffer);
  }
  if (value.texture_ != 0) {
    const GLuint texture_id = value.texture_;
    glDeleteTextures(1, &texture_id);
  }
  if (value.renderbuffer_ != 0) {
    const GLuint renderbuffer = value.renderbuffer_;
    glDeleteRenderbuffers(1, &renderbuffer);
  }
  value = {};
}

void renderer::set_target(render_target* target) {
  if (!impl_) {
    return;
  }
  impl_->flush_shapes();
  impl_->flush_batch();
  impl_->current_framebuffer = target != nullptr ? target->framebuffer_ : 0;
  glBindFramebuffer(GL_FRAMEBUFFER, impl_->current_framebuffer);
}

void renderer::set_default_target() { set_target(nullptr); }

void renderer::begin_frame(int width, int height, bool clear,
                           color clear_color) {
  if (!impl_ || width <= 0 || height <= 0) {
    return;
  }
  impl_->frame_width = width;
  impl_->frame_height = height;
  impl_->draw_calls = 0;
  impl_->current_texture = 0;
  impl_->current_shape_texture = 0;
  impl_->current_quad_blend = blend_mode::alpha;
  impl_->clip_depth = 0;
  impl_->batch.begin();
  impl_->shapes.begin();
  glDisable(GL_SCISSOR_TEST);

  glBindFramebuffer(GL_FRAMEBUFFER, impl_->current_framebuffer);
  glViewport(0, 0, width, height);
  if (clear) {
    glClearColor(clear_color.r, clear_color.g, clear_color.b, clear_color.a);
    glClear(GL_COLOR_BUFFER_BIT);
  }
}

void renderer::end_frame() {
  if (!impl_) {
    return;
  }
  impl_->flush_shapes();
  impl_->flush_batch();
  glDisable(GL_BLEND);
  glBindVertexArray(0);
  glBindTexture(GL_TEXTURE_2D, 0);
}

void renderer::blit_target_to_default(const render_target& target,
                                      int destination_width,
                                      int destination_height) {
  if (!impl_ || !target.valid() || destination_width <= 0 ||
      destination_height <= 0) {
    return;
  }
  impl_->flush_shapes();
  impl_->flush_batch();
  glBindFramebuffer(GL_READ_FRAMEBUFFER, target.framebuffer_);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
  glBlitFramebuffer(0, 0, target.width_, target.height_, 0, 0,
                    destination_width, destination_height,
                    GL_COLOR_BUFFER_BIT, GL_LINEAR);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  impl_->current_framebuffer = 0;
}

void renderer::draw_blur(const render_target& source, render_target& destination, int axis,
                         int radius) {
  if (!impl_ || !impl_->ready || !source.valid() || !destination.valid() ||
      source.texture_ == destination.texture_) {
    return;
  }
  impl_->flush_shapes();
  impl_->flush_batch();
  glBindFramebuffer(GL_FRAMEBUFFER, destination.framebuffer_);
  impl_->current_framebuffer = destination.framebuffer_;
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_BLEND);
  glViewport(0, 0, destination.width_, destination.height_);
  const GLuint p = impl_->blur_program;
  glUseProgram(p);
  glUniform1i(impl::at(p, "u_texture"), 0);
  glUniform2f(impl::at(p, "u_step"), axis == 0 ? 1.0f / static_cast<float>(source.width_) : 0.0f,
              axis == 0 ? 0.0f : 1.0f / static_cast<float>(source.height_));
  glUniform1f(impl::at(p, "u_radius"), static_cast<float>(radius));
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, source.texture_);
  glBindVertexArray(impl_->fullscreen_vao);
  glDrawArrays(GL_TRIANGLES, 0, 3);
  glBindVertexArray(0);
  glBindTexture(GL_TEXTURE_2D, 0);
  impl_->current_texture = 0;
  ++impl_->draw_calls;
}

void renderer::draw_smooth(const render_target& source, render_target& destination) {
  if (!impl_ || !impl_->ready || !source.valid() || !destination.valid() ||
      source.texture_ == destination.texture_) {
    return;
  }
  impl_->flush_shapes();
  impl_->flush_batch();
  glBindFramebuffer(GL_FRAMEBUFFER, destination.framebuffer_);
  impl_->current_framebuffer = destination.framebuffer_;
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_BLEND);
  glViewport(0, 0, destination.width_, destination.height_);
  const GLuint p = impl_->smooth_program;
  glUseProgram(p);
  glUniform1i(impl::at(p, "u_texture"), 0);
  glUniform2f(impl::at(p, "u_step"), 1.0f / static_cast<float>(source.width_),
              1.0f / static_cast<float>(source.height_));
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, source.texture_);
  glBindVertexArray(impl_->fullscreen_vao);
  glDrawArrays(GL_TRIANGLES, 0, 3);
  glBindVertexArray(0);
  glBindTexture(GL_TEXTURE_2D, 0);
  impl_->current_texture = 0;
  ++impl_->draw_calls;
}

void renderer::draw_background(const background_params& params) {
  if (!impl_ || !impl_->ready) return;
  impl_->flush_shapes();
  impl_->flush_batch();
  impl_->draw_waves(params);
}

void renderer::set_glass_source(const render_target& sharp, const render_target& blurred) {
  if (!impl_) return;
  impl_->glass_texture = blurred.texture_;
  impl_->glass_sharp = sharp.texture_;
}

bool renderer::copy_screen(render_target& into) {
  if (!impl_ || !into.valid() || into.samples_ > 1) return false;
  impl_->flush_shapes();
  impl_->flush_batch();
  glDisable(GL_SCISSOR_TEST);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, into.framebuffer_);
  glBlitFramebuffer(0, 0, into.width_, into.height_, 0, 0, into.width_, into.height_, GL_COLOR_BUFFER_BIT, GL_NEAREST);
  glBindFramebuffer(GL_FRAMEBUFFER, impl_->current_framebuffer);
  return true;
}

void renderer::draw_glass(const rect& where, color tint, float amount, const glass_look& form) {
  if (!impl_ || !impl_->ready || where.empty() || impl_->glass_texture == 0) return;
  const rect pane = impl_->moved(where);
  glass_look look = form;
  tint = impl_->moved(tint);
  look.unit = impl_->grown(look.unit);
  look.radius = impl_->grown(look.radius);
  look.lens = impl_->grown(look.lens);
  look.thickness = impl_->grown(look.thickness);
  look.shadow = impl_->grown(look.shadow);
  impl_->flush_shapes();
  impl_->flush_batch();
  const GLuint p = impl_->glass_program;
  glUseProgram(p);
  glUniform2f(impl::at(p, "u_viewport"), static_cast<float>(impl_->frame_width),
              static_cast<float>(impl_->frame_height));
  glUniform1i(impl::at(p, "u_texture"), 0);
  glUniform1i(impl::at(p, "u_sharp"), 1);
  glUniform1f(impl::at(p, "u_tint"), amount);
  const float radius = std::min(look.radius, std::min(pane.width, pane.height) * 0.5f);
  glUniform4f(impl::at(p, "u_size"), pane.width * 0.5f, pane.height * 0.5f, look.shadow, look.unit);
  glUniform4f(impl::at(p, "u_shape"), radius, std::clamp(look.lens, 1.0f, std::max(1.0f, std::min(pane.width, pane.height) * 0.5f)), look.thickness, look.frost);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, impl_->glass_sharp != 0 ? impl_->glass_sharp : impl_->glass_texture);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, impl_->glass_texture);
  impl_->draw_custom_quad({pane.x - look.shadow, pane.y - look.shadow, pane.width + look.shadow * 2.0f,
                           pane.height + look.shadow * 2.0f}, tint);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, 0);
  glActiveTexture(GL_TEXTURE0);
}

void renderer::draw_glass_icon(const texture& shape, const rect& where, color tint, float bevel) {
  if (!impl_ || !impl_->ready || !shape.valid() || where.empty() || impl_->glass_texture == 0) return;
  const rect place = impl_->moved(where);
  tint = impl_->moved(tint);
  bevel = impl_->grown(bevel);
  impl_->flush_shapes();
  impl_->flush_batch();
  const GLuint p = impl_->glass_icon_program;
  glUseProgram(p);
  glUniform2f(impl::at(p, "u_viewport"), static_cast<float>(impl_->frame_width),
              static_cast<float>(impl_->frame_height));
  glUniform1i(impl::at(p, "u_texture"), 0);
  glUniform1i(impl::at(p, "u_sharp"), 1);
  glUniform1i(impl::at(p, "u_shape"), 2);
  const float margin = bevel * 2.0f;
  glUniform4f(impl::at(p, "u_size"), place.width, place.height, margin, bevel);
  glActiveTexture(GL_TEXTURE2);
  glBindTexture(GL_TEXTURE_2D, shape.id_);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, impl_->glass_sharp != 0 ? impl_->glass_sharp : impl_->glass_texture);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, impl_->glass_texture);
  impl_->draw_custom_quad({place.x - margin, place.y - margin, place.width + margin * 2.0f,
                           place.height + margin * 2.0f}, tint);
  for (const GLenum unit : {GL_TEXTURE2, GL_TEXTURE1}) {
    glActiveTexture(unit);
    glBindTexture(GL_TEXTURE_2D, 0);
  }
  glActiveTexture(GL_TEXTURE0);
}

bool renderer::add_depth(render_target& target) {
  if (!impl_ || !target.valid() || target.samples_ > 1 || target.renderbuffer_ != 0) return false;
  GLuint depth = 0;
  glGenRenderbuffers(1, &depth);
  glBindRenderbuffer(GL_RENDERBUFFER, depth);
  glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, target.width_, target.height_);
  glBindFramebuffer(GL_FRAMEBUFFER, target.framebuffer_);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth);
  const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
  const GLenum error = glGetError();
  glBindRenderbuffer(GL_RENDERBUFFER, 0);
  glBindFramebuffer(GL_FRAMEBUFFER, impl_->current_framebuffer);
  target.renderbuffer_ = depth;  // goes with the target
  if (status == GL_FRAMEBUFFER_COMPLETE && error == GL_NO_ERROR) return true;
  log_line("[gfx] renderer: no depth buffer: status 0x%04x, 0x%04x", status, error);
  return false;
}

bool renderer::create_scene_mesh(std::span<const float> corners, std::span<const std::uint16_t> indices,
                                 scene_mesh& out) {
  destroy_scene_mesh(out);
  if (!impl_ || !impl_->ready || corners.empty() || indices.empty()) return false;
  impl_->flush_shapes();
  impl_->flush_batch();
  glGenVertexArrays(1, &out.array_);
  glGenBuffers(2, out.buffers_);
  glBindVertexArray(out.array_);
  glBindBuffer(GL_ARRAY_BUFFER, out.buffers_[0]);
  glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(corners.size_bytes()), corners.data(), GL_STATIC_DRAW);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, out.buffers_[1]);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(indices.size_bytes()), indices.data(), GL_STATIC_DRAW);
  constexpr GLsizei kStep = 8 * sizeof(float);
  const int sizes[3] = {3, 3, 2};
  std::size_t at = 0;
  for (GLuint i = 0; i < 3; ++i) {
    glEnableVertexAttribArray(i);
    glVertexAttribPointer(i, sizes[i], GL_FLOAT, GL_FALSE, kStep, reinterpret_cast<const void*>(at * sizeof(float)));
    at += static_cast<std::size_t>(sizes[i]);
  }
  glBindVertexArray(0);
  glBindBuffer(GL_ARRAY_BUFFER, 0);
  out.count_ = static_cast<int>(indices.size());
  const GLenum error = glGetError();
  if (error == GL_NO_ERROR) return true;
  log_line("[gfx] renderer: no place for a model: 0x%04x", error);
  destroy_scene_mesh(out);
  return false;
}

void renderer::destroy_scene_mesh(scene_mesh& value) {
  if (value.array_ != 0) glDeleteVertexArrays(1, &value.array_);
  if (value.buffers_[0] != 0) glDeleteBuffers(2, value.buffers_);
  value = {};
}

void renderer::tile_texture(texture& value) {
  if (!impl_ || !value.valid()) return;
  glBindTexture(GL_TEXTURE_2D, value.id_);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
  glBindTexture(GL_TEXTURE_2D, 0);
  impl_->current_texture = 0;
}

void renderer::begin_scene(const render_target& target, const float* view, const float* lamp, const float* light) {
  if (!impl_ || !impl_->ready || !target.valid()) return;
  impl_->flush_shapes();
  impl_->flush_batch();
  impl_->current_framebuffer = target.framebuffer_;
  glBindFramebuffer(GL_FRAMEBUFFER, target.framebuffer_);
  glDisable(GL_SCISSOR_TEST);
  glViewport(0, 0, target.width_, target.height_);
  glDepthMask(GL_TRUE);
  glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
  glEnable(GL_DEPTH_TEST);
  glDepthFunc(GL_LEQUAL);
  glEnable(GL_BLEND);
  glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
  const GLuint p = impl_->scene_program;
  glUseProgram(p);
  glUniformMatrix4fv(impl::at(p, "u_view"), 1, GL_FALSE, view);
  glUniform4fv(impl::at(p, "u_lamp"), 1, lamp);
  glUniform3fv(impl::at(p, "u_light"), 1, light);
  glUniform1i(impl::at(p, "u_texture"), 0);
  glActiveTexture(GL_TEXTURE0);
}

void renderer::draw_scene_mesh(const scene_mesh& mesh, const texture* image, const scene_draw& how) {
  if (!impl_ || !impl_->ready || !mesh.valid() || how.model == nullptr) return;
  const GLuint p = impl_->scene_program;
  glUniformMatrix4fv(impl::at(p, "u_model"), 1, GL_FALSE, how.model);
  glUniform4f(impl::at(p, "u_color"), how.tint.r, how.tint.g, how.tint.b, how.tint.a);
  glUniform4fv(impl::at(p, "u_uv"), 1, how.uv);
  glUniform1f(impl::at(p, "u_cut"), how.see_through ? 1.0f : 0.0f);
  glDepthMask(how.writes_depth ? GL_TRUE : GL_FALSE);
  glBindTexture(GL_TEXTURE_2D, image != nullptr && image->valid() ? image->id_ : impl_->white_texture);
  glBindVertexArray(mesh.array_);
  glDrawElements(GL_TRIANGLES, mesh.count_, GL_UNSIGNED_SHORT, nullptr);
  ++impl_->draw_calls;
}

void renderer::end_scene() {
  if (!impl_ || !impl_->ready) return;
  glBindVertexArray(0);
  glDepthMask(GL_TRUE);
  glDisable(GL_DEPTH_TEST);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  glBindTexture(GL_TEXTURE_2D, 0);
  impl_->current_texture = 0;
  impl_->current_shape_texture = 0;
}

bool renderer::upload_video(const video_frame& frame, bool behind) {
  if (!impl_ || !impl_->ready || frame.width <= 0 || frame.height <= 0) return false;
  impl_->flush_shapes();
  impl_->flush_batch();
  impl::video_textures& film = impl_->videos[behind ? 1 : 0];
  const bool fresh = film.planes[0] == 0 || film.width != frame.width || film.height != frame.height;
  if (film.planes[0] == 0) glGenTextures(3, film.planes.data());
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  for (std::size_t i = 0; i < 3; ++i) {
    const int w = i == 0 ? frame.width : (frame.width + 1) / 2;
    const int h = i == 0 ? frame.height : (frame.height + 1) / 2;
    glBindTexture(GL_TEXTURE_2D, film.planes[i]);
    if (fresh) {
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
      glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, w, h, 0, GL_RED, GL_UNSIGNED_BYTE, frame.planes[i]);
    } else {
      glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RED, GL_UNSIGNED_BYTE, frame.planes[i]);
    }
  }
  glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  glBindTexture(GL_TEXTURE_2D, 0);
  impl_->current_texture = 0;
  if (const GLenum error = fresh ? glGetError() : GL_NO_ERROR; error != GL_NO_ERROR) {
    log_line("[gfx] renderer: no memory for a film %dx%d: 0x%04x", frame.width, frame.height, error);
    glDeleteTextures(3, film.planes.data());
    film = {};
    return false;
  }
  film.width = frame.width;
  film.height = frame.height;
  return true;
}

void renderer::forget_video() {
  if (!impl_) return;
  impl::video_textures& film = impl_->videos[1];
  if (film.planes[0] != 0) glDeleteTextures(3, film.planes.data());
  film = {};
}

void renderer::draw_video(const rect& where, color tint, float corner_radius, bool behind) {
  if (!impl_ || !impl_->ready || where.empty()) return;
  const rect destination = impl_->moved(where);
  tint = impl_->moved(tint);
  corner_radius = impl_->grown(corner_radius);
  const impl::video_textures& planes = impl_->videos[behind ? 1 : 0];
  if (planes.width == 0) return;
  impl_->flush_shapes();
  impl_->flush_batch();
  const GLuint p = impl_->video_program;
  glUseProgram(p);
  glUniform2f(impl::at(p, "u_viewport"), static_cast<float>(impl_->frame_width),
              static_cast<float>(impl_->frame_height));
  const float shape = destination.width / destination.height;
  const float film = static_cast<float>(planes.width) / static_cast<float>(planes.height);
  glUniform2f(impl::at(p, "u_part"), std::min(1.0f, shape / film), std::min(1.0f, film / shape));
  glUniform3f(impl::at(p, "u_box"), destination.width, destination.height, corner_radius);
  static constexpr std::array<const char*, 3> kNames{"u_y", "u_u", "u_v"};
  for (int i = 2; i >= 0; --i) {
    const auto n = static_cast<std::size_t>(i);
    glActiveTexture(GL_TEXTURE0 + static_cast<GLenum>(i));
    glBindTexture(GL_TEXTURE_2D, planes.planes[n]);
    glUniform1i(impl::at(p, kNames[n]), i);
  }
  impl_->draw_custom_quad(destination, tint);
}

void renderer::draw_image(const texture& image, const rect& destination,
                          color tint, blend_mode blend) {
  quad description;
  description.destination = destination;
  description.tint = tint;
  description.blend = blend;
  draw_image(image, description);
}

void renderer::draw_image(const texture& image, const quad& description) {
  if (!impl_ || !image.valid() || description.destination.empty()) {
    return;
  }
  // Preserve call order between the deferred quad batch and the deferred
  // rounded-shape batch: shapes recorded earlier must reach the framebuffer
  // before this quad is appended.
  impl_->flush_shapes();
  impl_->set_quad_blend(description.blend);
  impl_->bind_texture(image.id_);
  const rect place = impl_->moved(description.destination);
  const color tint = impl_->moved(description.tint);
  impl_->batch.add_quad(place.x, place.y, place.width, place.height,
                        description.uv.u0, description.uv.v0, description.uv.u1,
                        description.uv.v1, tint.r, tint.g, tint.b, tint.a,
                        description.rotation_radians);
}

void renderer::draw_image_centered(const texture& image,
                                   const rect& destination, color tint) {
  if (!image.valid()) {
    return;
  }
  rect adjusted = destination;
  if (image.width_ > image.height_) {
    adjusted.y += adjusted.height *
                  (1.0f - static_cast<float>(image.height_) / image.width_) *
                  0.5f;
    adjusted.height *= static_cast<float>(image.height_) / image.width_;
  } else if (image.height_ > image.width_) {
    adjusted.x += adjusted.width *
                  (1.0f - static_cast<float>(image.width_) / image.height_) *
                  0.5f;
    adjusted.width *= static_cast<float>(image.width_) / image.height_;
  }
  draw_image(image, adjusted, tint);
}

void renderer::draw_rect(const rect& destination, color tint,
                         blend_mode blend) {
  if (destination.empty()) {
    return;
  }
  const vertex vertices[6] = {
      make_vertex(destination.x, destination.y, 0.0f, 0.0f, tint),
      make_vertex(destination.x + destination.width, destination.y, 1.0f, 0.0f,
                  tint),
      make_vertex(destination.x, destination.y + destination.height, 0.0f,
                  1.0f, tint),
      make_vertex(destination.x + destination.width, destination.y, 1.0f, 0.0f,
                  tint),
      make_vertex(destination.x + destination.width,
                  destination.y + destination.height, 1.0f, 1.0f, tint),
      make_vertex(destination.x, destination.y + destination.height, 0.0f,
                  1.0f, tint),
  };
  draw_mesh(vertices, blend);
}

void renderer::draw_gradient(const rect& destination, color top, color bottom,
                             blend_mode blend) {
  if (destination.empty()) {
    return;
  }
  const vertex vertices[6] = {
      make_vertex(destination.x, destination.y, 0.0f, 0.0f, top),
      make_vertex(destination.x + destination.width, destination.y, 1.0f, 0.0f,
                  top),
      make_vertex(destination.x, destination.y + destination.height, 0.0f,
                  1.0f, bottom),
      make_vertex(destination.x + destination.width, destination.y, 1.0f, 0.0f,
                  top),
      make_vertex(destination.x + destination.width,
                  destination.y + destination.height, 1.0f, 1.0f, bottom),
      make_vertex(destination.x, destination.y + destination.height, 0.0f,
                  1.0f, bottom),
  };
  draw_mesh(vertices, blend);
}

void renderer::draw_rounded_rect(const rect& destination, color fill,
                                 const rounded_rect_style& style) {
  if (!impl_ || !impl_->ready || destination.empty()) {
    return;
  }
  // A solid rounded shape uses the 1x1 white texture; the shader combines it
  // with the vertex tint. Flush ordinary quads first so paint order is kept.
  impl_->flush_batch();
  impl_->bind_shape_texture(0);
  const rect place = impl_->moved(destination);
  impl_->shapes.add_quad(
      place.x, place.y, place.width, place.height, 0.0f, 0.0f, 1.0f, 1.0f,
      impl_->moved(fill), impl_->moved(style.border_color),
      impl_->grown(style.corner_radius), impl_->grown(style.border_width));
}

void renderer::draw_rounded_image(const texture& image,
                                  const rect& destination, color tint,
                                  float corner_radius, bool fill) {
  if (!impl_ || !impl_->ready || !image.valid() || destination.empty()) {
    return;
  }
  float u = 0.0f, v = 0.0f;  // cut off at each side
  if (fill) {
    const float shape = destination.width / destination.height *
                        static_cast<float>(image.height_) / static_cast<float>(image.width_);
    if (shape > 1.0f) v = 0.5f - 0.5f / shape;
    if (shape < 1.0f) u = 0.5f - 0.5f * shape;
  }
  impl_->flush_batch();
  impl_->bind_shape_texture(image.id_);
  const rect place = impl_->moved(destination);
  impl_->shapes.add_quad(place.x, place.y, place.width, place.height, 0.0f,
                         0.0f, 1.0f, 1.0f, impl_->moved(tint),
                         color{u, v, 0.0f, 0.0f},  // no border: its colour is the cut
                         impl_->grown(corner_radius), 0.0f);
}

void renderer::draw_rounded_image_centered(const texture& image,
                                           const rect& destination,
                                           color tint, float corner_radius) {
  if (!image.valid()) {
    return;
  }
  rect adjusted = destination;
  if (image.width_ > image.height_) {
    adjusted.y += adjusted.height *
                  (1.0f - static_cast<float>(image.height_) / image.width_) *
                  0.5f;
    adjusted.height *= static_cast<float>(image.height_) / image.width_;
  } else if (image.height_ > image.width_) {
    adjusted.x += adjusted.width *
                  (1.0f - static_cast<float>(image.width_) / image.height_) *
                  0.5f;
    adjusted.width *= static_cast<float>(image.width_) / image.height_;
  }
  draw_rounded_image(image, adjusted, tint, corner_radius);
}

void renderer::draw_mesh(std::span<const vertex> vertices,
                         blend_mode blend) {
  if (!impl_ || !impl_->ready || vertices.empty()) {
    return;
  }
  if (vertices.size() > impl_->mesh_vertices.size()) {
    if (!impl_->overflow_logged) {
      log_line("[gfx] renderer: mesh with %zu vertices exceeds capacity "
               "%zu, dropped",
               vertices.size(), impl_->mesh_vertices.size());
      impl_->overflow_logged = true;
    }
    return;
  }
  (void)impl_->draw_mesh_vertices(vertices, impl_->white_texture, blend);
}

void renderer::draw_textured_triangles(std::span<const triangle_draw> draws) {
  if (!impl_ || !impl_->ready || draws.empty()) {
    return;
  }

  const std::size_t count =
      std::min(draws.size(), impl_->triangle_draws.size());
  if (count != draws.size() && !impl_->triangle_overflow_logged) {
    log_line("[gfx] renderer: %zu triangle draws exceeds capacity %zu, "
             "trailing draws dropped",
             draws.size(), impl_->triangle_draws.size());
    impl_->triangle_overflow_logged = true;
  }

  // First collect only opaque-style depth draws. Insertion sort is stable:
  // equal-depth items retain input order, exactly like desktop
  // raf_runtime.cpp's stable_sort. Larger camera-space distance is farther.
  std::size_t sorted_count = 0;
  for (std::size_t index = 0; index < count; ++index) {
    const triangle_draw& draw = draws[index];
    if (!draw.depth || draw.blend != blend_mode::alpha ||
        draw.vertices.empty()) {
      continue;
    }
    std::size_t insert = sorted_count;
    while (insert > 0 &&
           impl_->triangle_draws[insert - 1]->distance < draw.distance) {
      impl_->triangle_draws[insert] = impl_->triangle_draws[insert - 1];
      --insert;
    }
    impl_->triangle_draws[insert] = &draw;
    ++sorted_count;
  }

  for (std::size_t index = 0; index < sorted_count; ++index) {
    const triangle_draw& draw = *impl_->triangle_draws[index];
    const GLuint texture_id =
        draw.image != nullptr && draw.image->valid() ? draw.image->id_ : 0;
    (void)impl_->draw_mesh_vertices(draw.vertices, texture_id, draw.blend);
  }

  // Additive and explicitly depth-disabled layers retain their authored input
  // order and go last. Painter ordering cannot correctly solve intersecting
  // translucency; this is the documented B4 approximation.
  for (std::size_t index = 0; index < count; ++index) {
    const triangle_draw& draw = draws[index];
    if ((draw.depth && draw.blend == blend_mode::alpha) ||
        draw.vertices.empty()) {
      continue;
    }
    const GLuint texture_id =
        draw.image != nullptr && draw.image->valid() ? draw.image->id_ : 0;
    (void)impl_->draw_mesh_vertices(draw.vertices, texture_id, draw.blend);
  }
}

int renderer::add_text_style(int pixel_size, bool all_shared) {
  if (!impl_ || !impl_->ready || !impl_->text.ready()) {
    return -1;
  }
  return impl_->text.add_style(pixel_size, all_shared);
}

int renderer::prepare_text(int style, std::string_view utf8) {
  if (!impl_ || !impl_->ready || !impl_->text.ready() || style < 0 ||
      utf8.empty()) {
    return -1;
  }
  return impl_->text.shape_line(style, utf8);
}

bool renderer::text_cache_full() const noexcept {
  return impl_ && impl_->text.ready() && impl_->text.nearly_full();
}

bool renderer::use_font(int choice) {
  return impl_ && impl_->text.use_font(choice);
}

void renderer::begin_text() {
  if (impl_) impl_->text.new_frame();
}

void renderer::reset_text_cache() {
  if (impl_) impl_->text.reset();
}

float renderer::text_width(int text_id) const {
  if (!impl_ || text_id < 0) {
    return 0.0f;
  }
  return impl_->text.line_width(text_id);
}

void renderer::draw_text(int text_id, float x, float baseline, color tint,
                         float scale, float shadow_pixels, float glow) {
  if (!impl_ || !impl_->ready || text_id < 0 || scale <= 0.0f) {
    return;
  }
  if (!impl_->text.line_ready(text_id)) return;
  if (impl_->moving) {
    x = x * impl_->way.scale + impl_->way.x;
    baseline = baseline * impl_->way.scale + impl_->way.y;
    scale *= impl_->way.scale;
    tint = impl_->moved(tint);
  }
  impl_->flush_shapes();
  impl_->flush_batch();

  impl_->text.begin(impl_->frame_width, impl_->frame_height);
  if (shadow_pixels > 0.0f) {
    impl_->text.draw_line(text_id, x + shadow_pixels * scale,
                          baseline + shadow_pixels * scale, scale, 0.0f, 0.0f,
                          0.0f, tint.a * 0.42f);
    // A second, wider pass softens the edge and keeps white labels readable
    // where the bright wave runs behind them.
    impl_->text.draw_line(text_id, x, baseline + shadow_pixels * 1.9f * scale,
                          scale, 0.0f, 0.0f, 0.0f, tint.a * 0.16f);
    impl_->text.draw_line(text_id, x - shadow_pixels * scale,
                          baseline + shadow_pixels * 0.6f * scale, scale, 0.0f,
                          0.0f, 0.0f, tint.a * 0.14f);
  }
  if (glow > 0.0f) {
    // PS3 labels are not outlined: they sit in a soft, roughly Gaussian bloom.
    // Two eight-tap rings at 2 px and 4.2 px (logical, scaled) approximate that
    // blur without a separate render target. Only the focused row and the
    // active category label ask for glow, so the extra quads stay negligible.
    constexpr std::array<std::pair<float, float>, 8> kRing{{
        {1.0f, 0.0f},    {-1.0f, 0.0f},   {0.0f, 1.0f},   {0.0f, -1.0f},
        {0.7071f, 0.7071f}, {-0.7071f, 0.7071f},
        {0.7071f, -0.7071f}, {-0.7071f, -0.7071f},
    }};
    const float near_radius = 2.0f * glow * scale;
    const float far_radius = 4.2f * glow * scale;
    const float near_alpha = tint.a * 0.085f;
    const float far_alpha = tint.a * 0.035f;
    for (const auto& [dx, dy] : kRing) {
      impl_->text.draw_line(text_id, x + dx * near_radius,
                            baseline + dy * near_radius, scale, tint.r, tint.g,
                            tint.b, near_alpha);
    }
    for (const auto& [dx, dy] : kRing) {
      impl_->text.draw_line(text_id, x + dx * far_radius,
                            baseline + dy * far_radius, scale, tint.r, tint.g,
                            tint.b, far_alpha);
    }
  }
  impl_->text.draw_line(text_id, x, baseline, scale, tint.r, tint.g, tint.b,
                        tint.a);
  impl_->text.end();
  ++impl_->draw_calls;
}

void renderer::set_motion(const motion& way) {
  if (!impl_) return;
  impl_->way = way;
  impl_->moving = way.scale != 1.0f || way.x != 0.0f || way.y != 0.0f || way.alpha != 1.0f;
}

void renderer::push_clip(const rect& bounds) {
  if (!impl_ || bounds.empty() || impl_->clip_depth >= kClipStackCapacity) {
    return;
  }
  rect clip = impl_->moved(bounds);
  if (impl_->clip_depth > 0) {
    const rect& parent =
        impl_->clip_stack[static_cast<std::size_t>(impl_->clip_depth - 1)];
    const float x0 = std::max(clip.x, parent.x);
    const float y0 = std::max(clip.y, parent.y);
    const float x1 = std::min(clip.x + clip.width, parent.x + parent.width);
    const float y1 = std::min(clip.y + clip.height, parent.y + parent.height);
    clip = {x0, y0, std::max(0.0f, x1 - x0), std::max(0.0f, y1 - y0)};
  }
  impl_->clip_stack[static_cast<std::size_t>(impl_->clip_depth)] = clip;
  impl_->flush_shapes();
  impl_->flush_batch();
  ++impl_->clip_depth;
  impl_->apply_clip();
}

void renderer::pop_clip() {
  if (!impl_ || impl_->clip_depth <= 0) {
    return;
  }
  impl_->flush_shapes();
  impl_->flush_batch();
  --impl_->clip_depth;
  impl_->apply_clip();
}

int renderer::draw_calls() const noexcept {
  return impl_ ? impl_->draw_calls : 0;
}

}  // namespace xmb::render
