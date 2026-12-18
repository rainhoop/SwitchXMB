// GLES 3.x implementation of openxmb.switch_render.
//
// This is the step 4 rendering code moved behind the backend-neutral module:
// one dynamic quad VBO, the FreeType/HarfBuzz glyph atlas, the fullscreen
// wave/original background programs and an optional RGBA8 offscreen target.

module;

#include <GLES3/gl3.h>

#include "image_texture.hpp"
#include "log.hpp"
#include "openxmb_switch_shaders.hpp"
#include "procedural_wave.hpp"
#include "ps3_lines.hpp"
#include "ps3_wave.hpp"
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

module openxmb.switch_render;

namespace openxmb::render {
namespace {

constexpr int kQuadCapacity = 2048;
constexpr int kMeshVertexCapacity = 8192;
constexpr int kTriangleDrawCapacity = 256;
constexpr int kClipStackCapacity = 16;

struct ShaderProgram {
  GLuint program = 0;
  GLint time_location = -1;
  GLint resolution_location = -1;
  GLint color_location = -1;
  GLint brightness_location = -1;
  GLint top_location = -1;
  GLint bottom_location = -1;
  GLint night_location = -1;
  GLint span_location = -1;
  GLint rise_location = -1;
  GLint pulse_location = -1;
  GLint layers_location = -1;
  GLint amplitude_location = -1;
};

// Desktop ProceduralWaveRenderer equivalent. Vulkan used a std430 storage
// buffer for settings[16] + control[] and push constants for the per-draw
// values; GLES has no storage buffers, so the control grid lives in a 28 x 64
// R32F texture and the remaining values are plain uniform vectors.
struct ProceduralWaveProgram {
  GLuint program = 0;
  GLint settings_location = -1;
  GLint control_location = -1;
  GLint tint_location = -1;
  GLint resolution_time_gain_location = -1;
  GLint particle_tint_location = -1;
  GLint mode_motion_location = -1;
  GLint effect_location = -1;
  GLint audio_location = -1;
};

// PS3 wave sheet (ps3_wave.vert/frag): the 19 x 19 control points live in an
// RGBA32F texture, the 128 x 128 sheet is generated from gl_VertexID and a
// static index buffer, and the material uniforms stand in for the console's
// lines1.fp (not shipped).
struct Ps3WaveProgram {
  GLuint program = 0;
  GLint control_location = -1;
  GLint tint_location = -1;
  GLint material_location = -1;
  GLint material2_location = -1;
};

// The console's own lines1 program (see ps3_lines.hpp), compiled from the
// user's lines.qrc. The vertex stage is the console's program prefixed with the
// spline-sheet evaluator; the fragment stage is the console's program, whose
// Encode output either feeds LinesController (u_encode = 1) or is drawn as the
// engine's two-tone tint (u_encode = 0).
struct Ps3LinesProgram {
  GLuint program = 0;
  GLint control_location = -1;
  GLint tint_location = -1;
  GLint encode_location = -1;
  GLint mipmap_bias_location = -1;
  GLint brightness_location = -1;
  GLint fresnel_location = -1;
  GLint spacing_location = -1;
  GLint thinness_location = -1;
  GLint stripes_location = -1;
  GLint freslut_location = -1;
  GLint encode_texture_location = -1;
  GLuint stripes_texture = 0;
  GLuint freslut_texture = 0;
  GLuint encode_texture = 0;
};

// The console's LinesController pass (see ps3_lines.hpp). It decodes the wave's
// Encode output into light, tints it with BACKGROUND.3/.4, looks the result up
// in the HDR exposure tables and adds the display dither.
struct Ps3LinesControllerProgram {
  GLuint program = 0;
  GLint mvm_location = -1;
  GLint colour_locations[4] = {-1, -1, -1, -1};
  GLint screen_recip_location = -1;
  GLint screen_offset_location = -1;
  GLint wave_location = -1;
  GLint back_location = -1;
  GLint noise_location = -1;
  GLint expose0_location = -1;
  GLint expose1_location = -1;
  GLuint noise_texture = 0;
  GLuint expose0_texture = 0;
  GLuint expose1_texture = 0;
  GLuint black_texture = 0;
  GLuint quad_vao = 0;
  GLuint quad_vbo = 0;
  bool ready = false;
};

// One surface of the glare chain. The console keeps these at fixed sizes
// whatever the display is (128 x 540 for the light and 128 x 64 for the
// accumulator), so they are not render_targets: those follow the frame.
struct GlareSurface {
  GLuint framebuffer = 0;
  GLuint texture = 0;
  int width = 0;
  int height = 0;
};

// The console's HDR glare chain (see ps3_lines.hpp): GlareSourcePre turns the
// display light back into HDR light, Copy brings it to a quarter of the screen,
// six Gaussian H/V pairs blur the octaves, and AccGlare sums them with the
// HDR.mnu weights. Every program is the console's own; only the final
// composite (Sony's ToneApplyDisplay) is the engine's, because it is added to
// the wave layer instead of the whole screen.
struct Ps3Glare {
  GLuint source_program = 0;
  GLint source_exposure_location = -1;
  GLint source_white_location = -1;
  GLint source_texture_location = -1;

  GLuint copy_program = 0;
  GLint copy_texture_location = -1;

  GLuint gaussian_program = 0;
  GLint gaussian_mvm_location = -1;
  GLint gaussian_offset_location = -1;
  GLint gaussian_texture_location = -1;
  GLint gaussian_weight_locations[8] = {-1, -1, -1, -1, -1, -1, -1, -1};

  GLuint acc_program = 0;
  GLint acc_weight_location = -1;
  GLint acc_texture_location = -1;

  GLuint composite_program = 0;
  GLint composite_glare_location = -1;
  GLint composite_noise_location = -1;

  GLuint quad_vao = 0;
  GLuint quad_vbo = 0;

  GlareSurface source{};
  std::array<GlareSurface, 7> levels{};
  std::array<GlareSurface, 6> horizontal{};
  std::array<GlareSurface, 6> vertical{};
  GlareSurface accumulator{};

  std::array<float, 8> gauss_r{};
  std::array<float, 8> gauss_g{};
  std::array<float, 8> gauss_b{};
  std::array<float, 6> acc_weights{};

  // RGBA16F where the driver can render to it, RGBA8 where it cannot.
  bool half_float = true;
  bool ready = false;
};

struct OverlayProgram {
  GLuint program = 0;
  GLint viewport_location = -1;
  GLint texture_location = -1;
};

// Glass icon program: quad.vert plus glass.frag, with the material, the
// composited background and the two environment maps (icon_amb, texenv).
struct GlassProgram {
  GLuint program = 0;
  GLint viewport_location = -1;
  GLint material_location = -1;
  GLint background_location = -1;
  GLint ambient_location = -1;
  GLint environment_location = -1;
};

// Status-bar glass frame: quad.vert plus glass_frame.frag.
struct FrameProgram {
  GLuint program = 0;
  GLint viewport_location = -1;
  GLint background_location = -1;
  GLint size_location = -1;
  GLint has_background_location = -1;
};

// Separable Gaussian blur: fullscreen.vert plus blur.frag.
struct BlurProgram {
  GLuint program = 0;
  GLint texture_location = -1;
  GLint texel_location = -1;
  GLint axis_location = -1;
  GLint radius_location = -1;
};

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

  log_line("[OpenXMB] %s compile: %s, info log length=%d: %s", label,
           compiled == GL_TRUE ? "OK" : "FAILED", log_length,
           written > 0 ? info_log : "(empty)");

  if (compiled != GL_TRUE) {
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

  log_line("[OpenXMB] %s link: %s, info log length=%d: %s", label,
           linked == GL_TRUE ? "OK" : "FAILED", log_length,
           written > 0 ? info_log : "(empty)");

  glDetachShader(program, vertex_shader);
  glDetachShader(program, fragment_shader);

  if (linked != GL_TRUE) {
    glDeleteProgram(program);
    return 0;
  }
  return program;
}

bool create_background_program(const char* fragment_source,
                               const char* fragment_label,
                               const char* program_label,
                               bool require_brightness,
                               bool require_gradient, ShaderProgram& out) {
  const GLuint vertex_shader = compile_shader(
      GL_VERTEX_SHADER, openxmb::switch_port::kFullscreenVertexShader,
      "fullscreen.vert");
  if (vertex_shader == 0) {
    return false;
  }
  const GLuint fragment_shader =
      compile_shader(GL_FRAGMENT_SHADER, fragment_source, fragment_label);
  if (fragment_shader == 0) {
    glDeleteShader(vertex_shader);
    return false;
  }

  out.program = link_program(vertex_shader, fragment_shader, program_label);
  glDeleteShader(fragment_shader);
  glDeleteShader(vertex_shader);
  if (out.program == 0) {
    return false;
  }

  out.time_location = glGetUniformLocation(out.program, "u_time");
  out.resolution_location =
      glGetUniformLocation(out.program, "u_resolution");
  out.color_location = glGetUniformLocation(out.program, "u_color");
  out.brightness_location =
      glGetUniformLocation(out.program, "u_brightness");
  out.top_location = glGetUniformLocation(out.program, "u_top_color");
  out.bottom_location = glGetUniformLocation(out.program, "u_bottom_color");
  out.night_location = glGetUniformLocation(out.program, "u_night");
  out.span_location = glGetUniformLocation(out.program, "u_span");
  out.rise_location = glGetUniformLocation(out.program, "u_rise");
  out.pulse_location = glGetUniformLocation(out.program, "u_pulse");
  out.layers_location = glGetUniformLocation(out.program, "u_layers");
  out.amplitude_location =
      glGetUniformLocation(out.program, "u_amplitude");

  log_line("[OpenXMB] %s uniforms: u_time=%d, u_resolution=%d, u_color=%d, "
           "u_brightness=%d, u_top_color=%d, u_bottom_color=%d, u_night=%d, "
           "u_span=%d, u_rise=%d, u_pulse=%d, u_layers=%d, u_amplitude=%d",
           program_label, out.time_location, out.resolution_location,
           out.color_location, out.brightness_location, out.top_location,
           out.bottom_location, out.night_location, out.span_location,
           out.rise_location, out.pulse_location, out.layers_location,
           out.amplitude_location);

  if (out.time_location < 0 || out.resolution_location < 0 ||
      out.color_location < 0 ||
      (require_brightness && out.brightness_location < 0) ||
      (require_gradient &&
       (out.top_location < 0 || out.bottom_location < 0 ||
        out.night_location < 0 || out.span_location < 0))) {
    log_line("[OpenXMB] %s required uniform missing", program_label);
    glDeleteProgram(out.program);
    out = {};
    return false;
  }
  return true;
}

// Desktop ProceduralWaveRenderer pipeline equivalent. The Vulkan renderer
// created three pipelines (ribbon, flow, particles) against every render pass;
// the Switch GLES renderer has a single default/offscreen target, so one
// program covers the ribbon and the additive sparkle draw. The flow pipeline is
// not built because the Switch port has no music-reactive Flow visualizer yet.
bool create_procedural_wave_program(ProceduralWaveProgram& out) {
  const GLuint vertex_shader =
      compile_shader(GL_VERTEX_SHADER,
                     openxmb::switch_port::kProceduralWaveVertexShader,
                     "procedural_wave.vert");
  if (vertex_shader == 0) {
    return false;
  }
  const GLuint fragment_shader =
      compile_shader(GL_FRAGMENT_SHADER,
                     openxmb::switch_port::kProceduralWaveFragmentShader,
                     "procedural_wave.frag");
  if (fragment_shader == 0) {
    glDeleteShader(vertex_shader);
    return false;
  }

  out.program = link_program(vertex_shader, fragment_shader,
                             "procedural wave program");
  glDeleteShader(fragment_shader);
  glDeleteShader(vertex_shader);
  if (out.program == 0) {
    return false;
  }

  out.settings_location = glGetUniformLocation(out.program, "u_settings");
  out.control_location = glGetUniformLocation(out.program, "u_control");
  out.tint_location = glGetUniformLocation(out.program, "u_tint");
  out.resolution_time_gain_location =
      glGetUniformLocation(out.program, "u_resolution_time_gain");
  out.particle_tint_location =
      glGetUniformLocation(out.program, "u_particle_tint");
  out.mode_motion_location =
      glGetUniformLocation(out.program, "u_mode_motion");
  out.effect_location = glGetUniformLocation(out.program, "u_effect");
  out.audio_location = glGetUniformLocation(out.program, "u_audio");

  log_line("[OpenXMB] procedural wave program uniforms: u_settings=%d, "
           "u_control=%d, u_tint=%d, u_resolution_time_gain=%d, "
           "u_particle_tint=%d, u_mode_motion=%d, u_effect=%d, u_audio=%d",
           out.settings_location, out.control_location, out.tint_location,
           out.resolution_time_gain_location, out.particle_tint_location,
           out.mode_motion_location, out.effect_location, out.audio_location);

  if (out.settings_location < 0 || out.control_location < 0 ||
      out.tint_location < 0 || out.resolution_time_gain_location < 0 ||
      out.particle_tint_location < 0 || out.mode_motion_location < 0 ||
      out.effect_location < 0 || out.audio_location < 0) {
    log_line("[OpenXMB] procedural wave program required uniform missing");
    glDeleteProgram(out.program);
    out = {};
    return false;
  }
  return true;
}

// PS3 wave sheet program (see ps3_wave.hpp).
bool create_ps3_wave_program(Ps3WaveProgram& out) {
  const GLuint vertex_shader =
      compile_shader(GL_VERTEX_SHADER,
                     openxmb::switch_port::kPs3WaveVertexShader,
                     "ps3_wave.vert");
  if (vertex_shader == 0) {
    return false;
  }
  const GLuint fragment_shader =
      compile_shader(GL_FRAGMENT_SHADER,
                     openxmb::switch_port::kPs3WaveFragmentShader,
                     "ps3_wave.frag");
  if (fragment_shader == 0) {
    glDeleteShader(vertex_shader);
    return false;
  }

  out.program = link_program(vertex_shader, fragment_shader,
                             "ps3 wave program");
  glDeleteShader(fragment_shader);
  glDeleteShader(vertex_shader);
  if (out.program == 0) {
    return false;
  }

  out.control_location = glGetUniformLocation(out.program, "u_ctrl");
  out.tint_location = glGetUniformLocation(out.program, "u_tint");
  out.material_location = glGetUniformLocation(out.program, "u_material");
  out.material2_location = glGetUniformLocation(out.program, "u_material2");
  log_line("[OpenXMB] ps3 wave program uniforms: u_ctrl=%d, u_tint=%d, "
           "u_material=%d, u_material2=%d",
           out.control_location, out.tint_location, out.material_location,
           out.material2_location);
  if (out.control_location < 0 || out.tint_location < 0 ||
      out.material_location < 0 || out.material2_location < 0) {
    log_line("[OpenXMB] ps3 wave program required uniform missing");
    glDeleteProgram(out.program);
    out = {};
    return false;
  }
  return true;
}

bool create_ps3_lines_program(Ps3LinesProgram& out,
                              const openxmb::switch_port::ps3_lines_assets&
                                  assets) {
  if (!assets.available) {
    return false;
  }
  const GLuint vertex_shader =
      compile_shader(GL_VERTEX_SHADER, assets.vertex_source.c_str(),
                     "lines1.vpo (transpiled)");
  if (vertex_shader == 0) {
    return false;
  }
  const GLuint fragment_shader =
      compile_shader(GL_FRAGMENT_SHADER, assets.fragment_source.c_str(),
                     "lines1.fpo (transpiled)");
  if (fragment_shader == 0) {
    glDeleteShader(vertex_shader);
    return false;
  }
  out.program =
      link_program(vertex_shader, fragment_shader, "lines1 program");
  glDeleteShader(fragment_shader);
  glDeleteShader(vertex_shader);
  if (out.program == 0) {
    return false;
  }

  out.control_location = glGetUniformLocation(out.program, "u_ctrl");
  out.tint_location = glGetUniformLocation(out.program, "u_tint");
  out.encode_location = glGetUniformLocation(out.program, "u_encode");
  out.mipmap_bias_location =
      glGetUniformLocation(out.program, "MipmapBias");
  out.brightness_location = glGetUniformLocation(out.program, "Brightness");
  out.fresnel_location = glGetUniformLocation(out.program, "Fresnel");
  out.spacing_location = glGetUniformLocation(out.program, "Spacing");
  out.thinness_location = glGetUniformLocation(out.program, "Thinness");
  out.stripes_location = glGetUniformLocation(out.program, "Stripes");
  out.freslut_location = glGetUniformLocation(out.program, "FresLUT");
  out.encode_texture_location = glGetUniformLocation(out.program, "Encode");
  log_line("[OpenXMB] lines1 program uniforms: u_ctrl=%d, u_tint=%d, "
           "u_encode=%d, MipmapBias=%d, Brightness=%d, Fresnel=%d, Spacing=%d, "
           "Thinness=%d, Stripes=%d, FresLUT=%d, Encode=%d",
           out.control_location, out.tint_location, out.encode_location,
           out.mipmap_bias_location, out.brightness_location,
           out.fresnel_location, out.spacing_location, out.thinness_location,
           out.stripes_location, out.freslut_location,
           out.encode_texture_location);
  if (out.control_location < 0 || out.tint_location < 0 ||
      out.encode_location < 0 || out.mipmap_bias_location < 0 ||
      out.brightness_location < 0 || out.fresnel_location < 0 ||
      out.spacing_location < 0 || out.thinness_location < 0 ||
      out.stripes_location < 0 || out.freslut_location < 0 ||
      out.encode_texture_location < 0) {
    log_line("[OpenXMB] lines1 program required uniform missing");
    glDeleteProgram(out.program);
    out = {};
    return false;
  }

  // Stripes (0x4bad0) is procedural: 16 x 4, four rows of increasing
  // softness, one narrow band across. The fragment program samples it with
  // REPEAT across S.
  std::array<std::uint8_t, 16 * 4 * 4> stripes{};
  for (int r = 0; r < 4; ++r) {
    for (int x = 0; x < 16; ++x) {
      const float q = static_cast<float>(r) / 3.0F;
      const float fx = static_cast<float>(x) / 15.0F - 0.5F;
      const float band =
          std::pow(std::max(0.0F, 1.01F - 4.0F * fx * fx),
                   20.0F * q * q * q) *
          (0.5F + q * 0.5F);
      const auto v = static_cast<std::uint8_t>(
          static_cast<int>(std::min(1.0F, band) * 255.0F));
      const std::size_t at = static_cast<std::size_t>(r * 16 + x) * 4;
      stripes[at] = v;
      stripes[at + 1] = v;
      stripes[at + 2] = v;
      stripes[at + 3] = v;
    }
  }
  glGenTextures(1, &out.stripes_texture);
  glBindTexture(GL_TEXTURE_2D, out.stripes_texture);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 16, 4, 0, GL_RGBA,
               GL_UNSIGNED_BYTE, stripes.data());

  glGenTextures(1, &out.freslut_texture);
  glBindTexture(GL_TEXTURE_2D, out.freslut_texture);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, assets.freslut_width,
               assets.freslut_height, 0, GL_RGBA, GL_UNSIGNED_BYTE,
               assets.freslut_pixels.data());

  // Encode (0x4b928): 4096 x 1, the console's fixed-point store the fragment
  // program samples before LinesController decodes it. R is the low byte and G
  // the high byte of the 16-bit light, repeated in B/A.
  std::vector<std::uint8_t> encode(4096 * 4);
  for (int i = 0; i < 4096; ++i) {
    const float y = static_cast<float>(i) / 4095.0F * 32.0F * 4.0F;
    const float integral = std::floor(y);
    const float fraction = y - integral;
    const auto low = static_cast<std::uint8_t>(
        static_cast<int>(std::min(1.0F, std::max(0.0F, fraction * 0.25F)) *
                         255.0F));
    const auto high = static_cast<std::uint8_t>(
        static_cast<int>(std::min(1.0F, std::max(0.0F, integral / 64.0F)) *
                         255.0F));
    const std::size_t at = static_cast<std::size_t>(i) * 4;
    encode[at] = low;
    encode[at + 1] = high;
    encode[at + 2] = low;
    encode[at + 3] = high;
  }
  glGenTextures(1, &out.encode_texture);
  glBindTexture(GL_TEXTURE_2D, out.encode_texture);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 4096, 1, 0, GL_RGBA,
               GL_UNSIGNED_BYTE, encode.data());

  glBindTexture(GL_TEXTURE_2D, 0);
  return true;
}

// The console's own float -> half conversion (0x71c8c): truncating mantissa,
// no denormals. The HDR exposure tables are baked in half floats, exactly as
// the console builds them.
std::uint16_t half_trunc(float value) {
  std::uint32_t bits = 0;
  std::memcpy(&bits, &value, sizeof(bits));
  if (bits == 0) {
    return 0;
  }
  int exponent = static_cast<int>((bits >> 23) & 0xffU) - 112;
  if (exponent < 0) {
    return 0;
  }
  if (exponent > 31) {
    exponent = 31;
  }
  return static_cast<std::uint16_t>(((exponent << 10) & 0x7c00U) |
                                    ((bits >> 16) & 0x8000U) |
                                    ((bits >> 13) & 0x3ffU));
}

// HDR exposure tables (0x71794). ExposeTex0 is (fH[x], fH[y]); ExposeTex1 is
// (fH[z], gH[max]) where gH is the glare threshold curve LinesController writes
// into alpha. `thresh` is HDR.GLARE THRESH.
void build_hdr_tables(float exposure, float white_level, float thresh,
                      std::uint16_t* table0, std::uint16_t* table1) {
  const float white_sqr_rcp = 1.0F / (white_level * white_level);
  std::array<float, 128> f{};
  std::array<float, 128> g{};
  for (int i = 0; i < 128; ++i) {
    const float l = static_cast<float>(i) / 127.0F * 16.0F * exposure;
    const float y = (1.0F / (l + 1.0F)) * (l * (l * white_sqr_rcp + 1.0F));
    f[static_cast<std::size_t>(i)] = y;
    const float ratio = y / std::min(1.0F, std::max(0.0F, y));
    g[static_cast<std::size_t>(i)] =
        std::isnan(ratio) ? -thresh * 0.125F : ratio * (y - thresh) * 0.125F;
  }
  for (int r = 0; r < 128; ++r) {
    for (int c = 0; c < 128; ++c) {
      const std::size_t at = (static_cast<std::size_t>(r) * 128 + c) * 2;
      table0[at] = half_trunc(f[static_cast<std::size_t>(c)]);
      table0[at + 1] = half_trunc(f[static_cast<std::size_t>(r)]);
      table1[at] = half_trunc(f[static_cast<std::size_t>(c)]);
      table1[at + 1] =
          half_trunc(g[static_cast<std::size_t>(std::max(r, c))]);
    }
  }
}

// The display dither the console adds in LinesController (a 32 x 32 repeating
// LCG noise, values 0..8 of 255), refreshed every frame like the console.
void build_noise_pixels(std::uint32_t& counter, std::uint8_t* pixels) {
  for (int i = 0; i < 32 * 32; ++i) {
    counter += 1;
    std::uint32_t n = counter;
    n = n ^ (n << 13);
    const std::uint32_t a =
        static_cast<std::uint32_t>(static_cast<std::int32_t>(n * n) * 15731 +
                                   789221);
    const std::uint32_t v = (n * a + 1376312589U) & 0x7fffffffU;
    const float base = static_cast<float>(v) * -9.31322575e-10F + 1.0F;
    const float x = (base * 0.5F + 0.5F) * (1.0F / 255.0F) * 8.0F;
    const auto byte = static_cast<std::uint8_t>(
        static_cast<int>(std::min(1.0F, std::max(-1.0F, x)) * 255.0F) & 0xff);
    pixels[i * 4] = byte;
    pixels[i * 4 + 1] = byte;
    pixels[i * 4 + 2] = byte;
    pixels[i * 4 + 3] = 0;
  }
}

bool create_ps3_lines_controller_program(
    Ps3LinesControllerProgram& out,
    const openxmb::switch_port::ps3_lines_assets& assets) {
  if (!assets.available || !assets.lines_controller) {
    return false;
  }
  const GLuint vertex_shader =
      compile_shader(GL_VERTEX_SHADER, assets.lc_vertex_source.c_str(),
                     "LinesController.vpo (transpiled)");
  if (vertex_shader == 0) {
    return false;
  }
  const GLuint fragment_shader =
      compile_shader(GL_FRAGMENT_SHADER, assets.lc_fragment_source.c_str(),
                     "LinesController.fpo (transpiled)");
  if (fragment_shader == 0) {
    glDeleteShader(vertex_shader);
    return false;
  }
  out.program = link_program(vertex_shader, fragment_shader,
                             "LinesController program");
  glDeleteShader(fragment_shader);
  glDeleteShader(vertex_shader);
  if (out.program == 0) {
    return false;
  }

  out.mvm_location = glGetUniformLocation(out.program, "MVM");
  for (int c = 0; c < 4; ++c) {
    const std::string name = "Colour" + std::to_string(c + 1);
    out.colour_locations[c] = glGetUniformLocation(out.program, name.c_str());
  }
  out.screen_recip_location =
      glGetUniformLocation(out.program, "ScreenSizeRecip");
  out.screen_offset_location =
      glGetUniformLocation(out.program, "ScreenOffset");
  out.wave_location = glGetUniformLocation(out.program, "u_wave");
  out.back_location = glGetUniformLocation(out.program, "u_back");
  out.noise_location = glGetUniformLocation(out.program, "u_noise");
  out.expose0_location = glGetUniformLocation(out.program, "u_expose0");
  out.expose1_location = glGetUniformLocation(out.program, "u_expose1");
  log_line("[OpenXMB] LinesController uniforms: MVM=%d, Colour1=%d, "
           "Colour2=%d, Colour3=%d, Colour4=%d, ScreenSizeRecip=%d, "
           "ScreenOffset=%d, wave=%d, back=%d, noise=%d, expose0=%d, "
           "expose1=%d",
           out.mvm_location, out.colour_locations[0], out.colour_locations[1],
           out.colour_locations[2], out.colour_locations[3],
           out.screen_recip_location, out.screen_offset_location,
           out.wave_location, out.back_location, out.noise_location,
           out.expose0_location, out.expose1_location);
  bool complete = out.mvm_location >= 0 && out.screen_recip_location >= 0 &&
                  out.screen_offset_location >= 0 && out.wave_location >= 0 &&
                  out.back_location >= 0 && out.noise_location >= 0 &&
                  out.expose0_location >= 0 && out.expose1_location >= 0;
  for (int c = 0; c < 4; ++c) {
    complete = complete && out.colour_locations[c] >= 0;
  }
  if (!complete) {
    log_line("[OpenXMB] LinesController required uniform missing");
    glDeleteProgram(out.program);
    out = {};
    return false;
  }

  // The exposure tables.
  std::vector<std::uint16_t> table0(128 * 128 * 2);
  std::vector<std::uint16_t> table1(128 * 128 * 2);
  build_hdr_tables(assets.exposure, assets.white_level, assets.glare_thresh,
                   table0.data(), table1.data());
  const auto make_table = [](std::uint16_t* pixels) {
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RG16F, 128, 128, 0, GL_RG,
                 GL_HALF_FLOAT, pixels);
    return texture;
  };
  out.expose0_texture = make_table(table0.data());
  out.expose1_texture = make_table(table1.data());

  // The dither.
  std::uint8_t noise[32 * 32 * 4];
  std::uint32_t counter = 0;
  build_noise_pixels(counter, noise);
  glGenTextures(1, &out.noise_texture);
  glBindTexture(GL_TEXTURE_2D, out.noise_texture);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 32, 32, 0, GL_RGBA,
               GL_UNSIGNED_BYTE, noise);

  // LinesController takes the background as a texture. The wave is composited
  // over the engine's own month gradient, so its background term stays black
  // (BACKGROUND.1/.2 are the tint; the wave's colour is .3/.4).
  const std::uint8_t black[4] = {0, 0, 0, 0};
  glGenTextures(1, &out.black_texture);
  glBindTexture(GL_TEXTURE_2D, out.black_texture);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA,
               GL_UNSIGNED_BYTE, black);
  glBindTexture(GL_TEXTURE_2D, 0);

  // The controller's quad: a_oldpos and a_oldcrd are both the unit square.
  static const float quad[4 * 4] = {
      0.0F, 0.0F, 0.0F, 1.0F, 1.0F, 0.0F, 0.0F, 1.0F,
      1.0F, 1.0F, 0.0F, 1.0F, 0.0F, 1.0F, 0.0F, 1.0F,
  };
  glGenVertexArrays(1, &out.quad_vao);
  glGenBuffers(1, &out.quad_vbo);
  glBindVertexArray(out.quad_vao);
  glBindBuffer(GL_ARRAY_BUFFER, out.quad_vbo);
  glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 4 * sizeof(float), nullptr);
  glEnableVertexAttribArray(8);
  glVertexAttribPointer(8, 4, GL_FLOAT, GL_FALSE, 4 * sizeof(float), nullptr);
  glBindVertexArray(0);
  glBindBuffer(GL_ARRAY_BUFFER, 0);

  if (out.expose0_texture == 0 || out.expose1_texture == 0 ||
      out.noise_texture == 0 || out.black_texture == 0 || out.quad_vao == 0 ||
      out.quad_vbo == 0 || glGetError() != GL_NO_ERROR) {
    log_line("[OpenXMB] LinesController resources unavailable");
    return false;
  }
  out.ready = true;
  return true;
}

// ------------------------------------------------------------------- glare
// Sony's glare passes are full-screen quads over fixed-size surfaces. The
// vertex stage is the console's own Gaussian.vpo for the blur and this plain
// quad for the passes that only have a fragment program.
constexpr std::string_view glare_quad_vertex_source = R"(#version 300 es
precision highp float;
layout(location = 0) in vec4 a_pos;
layout(location = 8) in vec4 a_tex;
out vec4 v_TEXCOORD0;
void main() {
  v_TEXCOORD0 = a_tex;
  gl_Position = vec4(a_pos.xy, 0.0, 1.0);
}
)";

// Sony's ToneApplyDisplay: the accumulated glare less an eighth of the display
// dither (the wave target already carries it), never below zero. The console
// adds this over the whole display at present; the engine adds it while the
// wave layer is composited, so the icons and the background stay clean.
constexpr std::string_view glare_composite_fragment_source = R"(#version 300 es
precision highp float;
in vec4 v_TEXCOORD0;
uniform sampler2D u_glare;
uniform sampler2D u_noise;
out vec4 o_COLOR0;
void main() {
  vec2 uv = clamp(v_TEXCOORD0.xy, 0.0, 1.0);
  vec3 glare = texture(u_glare, uv).rgb;
  vec3 noise = texelFetch(u_noise, ivec2(gl_FragCoord.xy) & 31, 0).rgb;
  o_COLOR0 = vec4(clamp(glare - noise * 0.125, 0.0, 1.0), 0.0);
}
)";

// The console's Gaussian weights (0x71260): a normalised Gaussian over
// 2 * half + 1 taps, of which the blur's vertex program pairs eight.
std::array<float, 8> gauss_weights(float radius) {
  std::array<float, 8> out{};
  const int half = static_cast<int>(std::floor(radius * 3.0F)) - 1;
  if (half < 0) {
    out[0] = 1.0F;
    return out;
  }
  std::array<float, 16> taps{};
  float sum = 0.0F;
  for (int i = 0; i <= 2 * half && i < 16; ++i) {
    const float x = static_cast<float>(i - half);
    taps[static_cast<std::size_t>(i)] =
        std::exp(-(x * x) / (2.0F * radius * radius)) /
        (radius * 2.50662827F);
    sum += taps[static_cast<std::size_t>(i)];
  }
  for (int k = 0; k <= half && k < 8; ++k) {
    out[static_cast<std::size_t>(k)] =
        taps[static_cast<std::size_t>(half + k)] / sum;
  }
  return out;
}

// The console's accumulation weights (0x70cec): a geometric series over the six
// octaves, each scaled by the glare level squared.
std::array<float, 6> acc_weights(float level, float sum_pow) {
  std::array<float, 6> out{};
  float sum = 0.0F;
  for (int k = 0; k < 6; ++k) {
    sum += std::pow(sum_pow, static_cast<float>(k));
  }
  for (int k = 0; k < 6; ++k) {
    out[static_cast<std::size_t>(k)] =
        std::pow(sum_pow, static_cast<float>(k)) / sum * level * level;
  }
  return out;
}

bool create_glare_surface(GlareSurface& out, int width, int height,
                          bool half_float) {
  GLuint texture = 0;
  glGenTextures(1, &texture);
  glBindTexture(GL_TEXTURE_2D, texture);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
  glTexImage2D(GL_TEXTURE_2D, 0, half_float ? GL_RGBA16F : GL_RGBA8, width,
               height, 0, GL_RGBA,
               half_float ? GL_HALF_FLOAT : GL_UNSIGNED_BYTE, nullptr);

  GLuint framebuffer = 0;
  glGenFramebuffers(1, &framebuffer);
  glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                         texture, 0);
  const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glBindTexture(GL_TEXTURE_2D, 0);

  if (status != GL_FRAMEBUFFER_COMPLETE) {
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteTextures(1, &texture);
    return false;
  }
  out = GlareSurface{framebuffer, texture, width, height};
  return true;
}

void destroy_glare_surface(GlareSurface& surface) {
  if (surface.framebuffer != 0) {
    glDeleteFramebuffers(1, &surface.framebuffer);
  }
  if (surface.texture != 0) {
    glDeleteTextures(1, &surface.texture);
  }
  surface = {};
}

void destroy_ps3_glare(Ps3Glare& glare);

bool create_ps3_glare(Ps3Glare& out,
                      const openxmb::switch_port::ps3_lines_assets& assets) {
  out = {};
  if (!assets.available || !assets.glare) {
    return false;
  }

  const auto build = [](const char* vertex_source, const char* vertex_label,
                        const std::string& fragment_source,
                        const char* label) {
    const GLuint vertex_shader =
        compile_shader(GL_VERTEX_SHADER, vertex_source, vertex_label);
    if (vertex_shader == 0) {
      return static_cast<GLuint>(0);
    }
    const GLuint fragment_shader = compile_shader(
        GL_FRAGMENT_SHADER, fragment_source.c_str(), label);
    if (fragment_shader == 0) {
      glDeleteShader(vertex_shader);
      return static_cast<GLuint>(0);
    }
    const GLuint program = link_program(vertex_shader, fragment_shader, label);
    glDeleteShader(fragment_shader);
    glDeleteShader(vertex_shader);
    return program;
  };

  out.source_program = build(
      glare_quad_vertex_source.data(), "glare quad", assets.glare_source_source,
      "GlareSourcePre.fpo (transpiled)");
  out.copy_program =
      build(glare_quad_vertex_source.data(), "glare quad", assets.copy_source,
            "Copy.fpo (transpiled)");
  out.gaussian_program =
      build(assets.gaussian_vertex_source.c_str(), "Gaussian.vpo (transpiled)",
            assets.gaussian_fragment_source, "Gaussian.fpo (transpiled)");
  out.acc_program =
      build(glare_quad_vertex_source.data(), "glare quad",
            assets.acc_glare_source, "AccGlare.fpo (transpiled)");
  out.composite_program =
      build(glare_quad_vertex_source.data(), "glare quad",
            std::string(glare_composite_fragment_source),
            "glare composite (engine)");
  if (out.source_program == 0 || out.copy_program == 0 ||
      out.gaussian_program == 0 || out.acc_program == 0 ||
      out.composite_program == 0) {
    log_line("[OpenXMB] glare programs unavailable");
    destroy_ps3_glare(out);
    return false;
  }

  out.source_exposure_location =
      glGetUniformLocation(out.source_program, "Exposure");
  out.source_white_location =
      glGetUniformLocation(out.source_program, "WhiteSqrRcp");
  out.source_texture_location =
      glGetUniformLocation(out.source_program, "TexSamp");
  out.copy_texture_location = glGetUniformLocation(out.copy_program, "CopyTex");
  out.gaussian_mvm_location =
      glGetUniformLocation(out.gaussian_program, "ModelviewProjection");
  out.gaussian_offset_location =
      glGetUniformLocation(out.gaussian_program, "Offset");
  out.gaussian_texture_location =
      glGetUniformLocation(out.gaussian_program, "TexSamp");
  for (int k = 0; k < 8; ++k) {
    const std::string name = "Weights" + std::to_string(k);
    out.gaussian_weight_locations[k] =
        glGetUniformLocation(out.gaussian_program, name.c_str());
  }
  out.acc_weight_location = glGetUniformLocation(out.acc_program, "Weight");
  out.acc_texture_location = glGetUniformLocation(out.acc_program, "TexSamp");
  out.composite_glare_location =
      glGetUniformLocation(out.composite_program, "u_glare");
  out.composite_noise_location =
      glGetUniformLocation(out.composite_program, "u_noise");

  log_line("[OpenXMB] glare uniforms: Exposure=%d, WhiteSqrRcp=%d, CopyTex=%d, "
           "Offset=%d, Weights0=%d, Weight=%d",
           out.source_exposure_location, out.source_white_location,
           out.copy_texture_location, out.gaussian_offset_location,
           out.gaussian_weight_locations[0], out.acc_weight_location);

  bool complete =
      out.source_exposure_location >= 0 && out.source_white_location >= 0 &&
      out.source_texture_location >= 0 && out.copy_texture_location >= 0 &&
      out.gaussian_mvm_location >= 0 && out.gaussian_offset_location >= 0 &&
      out.gaussian_texture_location >= 0 && out.acc_weight_location >= 0 &&
      out.acc_texture_location >= 0 && out.composite_glare_location >= 0 &&
      out.composite_noise_location >= 0;
  for (int k = 0; k < 8; ++k) {
    complete = complete && out.gaussian_weight_locations[k] >= 0;
  }
  if (!complete) {
    log_line("[OpenXMB] glare required uniform missing");
    destroy_ps3_glare(out);
    return false;
  }

  out.gauss_r = gauss_weights(assets.gauss_radius[0]);
  out.gauss_g = gauss_weights(assets.gauss_radius[1]);
  out.gauss_b = gauss_weights(assets.gauss_radius[2]);
  out.acc_weights = acc_weights(assets.glare_level, assets.glare_sum_pow);

  // The console's surfaces: the glare source at 128 x 540, the copy chain from
  // 128 x 64 down to 2 x 1, and the accumulator at 128 x 64.
  const auto make_surfaces = [&](bool half_float) {
    if (!create_glare_surface(out.source, 128, 540, half_float) ||
        !create_glare_surface(out.accumulator, 128, 64, half_float)) {
      return false;
    }
    int width = 128;
    int height = 64;
    for (int k = 0; k < 7; ++k) {
      if (!create_glare_surface(out.levels[static_cast<std::size_t>(k)], width,
                                height, half_float)) {
        return false;
      }
      if (k < 6 &&
          (!create_glare_surface(out.horizontal[static_cast<std::size_t>(k)],
                                 width, height, half_float) ||
           !create_glare_surface(out.vertical[static_cast<std::size_t>(k)],
                                 width, height, half_float))) {
        return false;
      }
      width = std::max(1, width >> 1);
      height = std::max(1, height >> 1);
    }
    return true;
  };

  const auto destroy_surfaces = [&]() {
    destroy_glare_surface(out.source);
    destroy_glare_surface(out.accumulator);
    for (auto& surface : out.levels) {
      destroy_glare_surface(surface);
    }
    for (auto& surface : out.horizontal) {
      destroy_glare_surface(surface);
    }
    for (auto& surface : out.vertical) {
      destroy_glare_surface(surface);
    }
  };

  out.half_float = true;
  if (!make_surfaces(true)) {
    destroy_surfaces();
    out.half_float = false;
    if (!make_surfaces(false)) {
      destroy_surfaces();
      log_line("[OpenXMB] glare surfaces unavailable (RGBA16F and RGBA8)");
      destroy_ps3_glare(out);
      return false;
    }
    log_line("[OpenXMB] glare surfaces use RGBA8 (no RGBA16F render target)");
  }

  // The quad: positions are already in clip space (-1..1) and the texture
  // coordinates carry 0 in .z and 1 in .w, which is how the console's Gaussian
  // vertex program mirrors each tap.
  static const float quad[4 * 8] = {
      -1.0F, -1.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F,
      1.0F,  -1.0F, 0.0F, 1.0F, 1.0F, 0.0F, 0.0F, 1.0F,
      1.0F,  1.0F,  0.0F, 1.0F, 1.0F, 1.0F, 0.0F, 1.0F,
      -1.0F, 1.0F,  0.0F, 1.0F, 0.0F, 1.0F, 0.0F, 1.0F,
  };
  glGenVertexArrays(1, &out.quad_vao);
  glGenBuffers(1, &out.quad_vbo);
  glBindVertexArray(out.quad_vao);
  glBindBuffer(GL_ARRAY_BUFFER, out.quad_vbo);
  glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 8 * sizeof(float), nullptr);
  glEnableVertexAttribArray(8);
  glVertexAttribPointer(8, 4, GL_FLOAT, GL_FALSE, 8 * sizeof(float),
                        reinterpret_cast<const void*>(4 * sizeof(float)));
  glBindVertexArray(0);
  glBindBuffer(GL_ARRAY_BUFFER, 0);

  if (out.quad_vao == 0 || out.quad_vbo == 0 || glGetError() != GL_NO_ERROR) {
    log_line("[OpenXMB] glare quad unavailable");
    destroy_ps3_glare(out);
    return false;
  }

  out.ready = true;
  log_line("[OpenXMB] glare ready (%s: level=%.3f sum pow=%.3f radii "
           "%.3f/%.3f/%.3f, weights %.3f %.3f %.3f)",
           out.half_float ? "RGBA16F" : "RGBA8", assets.glare_level,
           assets.glare_sum_pow, assets.gauss_radius[0], assets.gauss_radius[1],
           assets.gauss_radius[2], out.acc_weights[0], out.acc_weights[1],
           out.acc_weights[2]);
  return true;
}

void destroy_ps3_glare(Ps3Glare& glare) {
  for (GLuint* program : {&glare.source_program, &glare.copy_program,
                          &glare.gaussian_program, &glare.acc_program,
                          &glare.composite_program}) {
    if (*program != 0) {
      glDeleteProgram(*program);
      *program = 0;
    }
  }
  if (glare.quad_vbo != 0) {
    glDeleteBuffers(1, &glare.quad_vbo);
    glare.quad_vbo = 0;
  }
  if (glare.quad_vao != 0) {
    glDeleteVertexArrays(1, &glare.quad_vao);
    glare.quad_vao = 0;
  }
  destroy_glare_surface(glare.source);
  destroy_glare_surface(glare.accumulator);
  for (auto& surface : glare.levels) {
    destroy_glare_surface(surface);
  }
  for (auto& surface : glare.horizontal) {
    destroy_glare_surface(surface);
  }
  for (auto& surface : glare.vertical) {
    destroy_glare_surface(surface);
  }
  glare.ready = false;
}

// Runs the chain over the display-space wave layer; returns the accumulated
// glare texture (0 when the chain is not ready). Leaves a glare framebuffer
// bound: the caller restores its own.
GLuint ps3_glare_run(Ps3Glare& glare,
                     const openxmb::switch_port::ps3_lines_assets& assets,
                     GLuint source_texture) {
  if (!glare.ready || source_texture == 0) {
    return 0;
  }
  glDisable(GL_BLEND);
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_CULL_FACE);

  const auto bind_target = [](const GlareSurface& surface) {
    glBindFramebuffer(GL_FRAMEBUFFER, surface.framebuffer);
    glViewport(0, 0, surface.width, surface.height);
  };
  const auto bind_texture = [](int unit, GLuint texture) {
    glActiveTexture(GL_TEXTURE0 + unit);
    glBindTexture(GL_TEXTURE_2D, texture);
  };
  const auto draw_quad = [&glare]() {
    glBindVertexArray(glare.quad_vao);
    glDrawArrays(GL_TRIANGLE_FAN, 0, 4);
    glBindVertexArray(0);
  };

  // 1. GlareSourcePre: the display light back to HDR light.
  bind_target(glare.source);
  glUseProgram(glare.source_program);
  glUniform1f(glare.source_exposure_location, assets.exposure);
  glUniform1f(glare.source_white_location,
              1.0F / (assets.white_level * assets.white_level));
  bind_texture(0, source_texture);
  glUniform1i(glare.source_texture_location, 0);
  draw_quad();

  // 2. Copy to the accumulator's resolution, then the six halvings.
  bind_target(glare.levels[0]);
  glUseProgram(glare.copy_program);
  bind_texture(0, glare.source.texture);
  glUniform1i(glare.copy_texture_location, 0);
  draw_quad();
  for (int k = 1; k < 7; ++k) {
    bind_target(glare.levels[static_cast<std::size_t>(k)]);
    bind_texture(0, glare.levels[static_cast<std::size_t>(k - 1)].texture);
    draw_quad();
  }

  // 3. Sony's Gaussian pair for every octave.
  glUseProgram(glare.gaussian_program);
  static const float identity[16] = {
      1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F,
      0.0F, 0.0F, -1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F,
  };
  glUniform4fv(glare.gaussian_mvm_location, 4, identity);
  for (int k = 0; k < 8; ++k) {
    glUniform4f(glare.gaussian_weight_locations[k], glare.gauss_r[k],
                glare.gauss_g[k], glare.gauss_b[k], 0.0F);
  }
  glUniform1i(glare.gaussian_texture_location, 0);
  for (int k = 0; k < 6; ++k) {
    const auto& target = glare.horizontal[static_cast<std::size_t>(k)];
    bind_target(target);
    bind_texture(0, glare.levels[static_cast<std::size_t>(k)].texture);
    glUniform2f(glare.gaussian_offset_location,
                1.0F / static_cast<float>(target.width), 0.0F);
    draw_quad();
  }
  for (int k = 0; k < 6; ++k) {
    const auto& target = glare.vertical[static_cast<std::size_t>(k)];
    bind_target(target);
    bind_texture(0, glare.horizontal[static_cast<std::size_t>(k)].texture);
    glUniform2f(glare.gaussian_offset_location, 0.0F,
                1.0F / static_cast<float>(target.height));
    draw_quad();
  }

  // 4. AccGlare: the weighted sum, from the smallest octave up.
  bind_target(glare.accumulator);
  glClearColor(0.0F, 0.0F, 0.0F, 0.0F);
  glClear(GL_COLOR_BUFFER_BIT);
  glEnable(GL_BLEND);
  glBlendFunc(GL_ONE, GL_ONE);
  glUseProgram(glare.acc_program);
  glUniform1i(glare.acc_texture_location, 0);
  for (int k = 5; k >= 0; --k) {
    bind_texture(0, glare.vertical[static_cast<std::size_t>(k)].texture);
    glUniform1f(glare.acc_weight_location,
                glare.acc_weights[static_cast<std::size_t>(k)]);
    draw_quad();
  }
  glDisable(GL_BLEND);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, 0);
  return glare.accumulator.texture;
}

// Adds the accumulated glare over the wave layer (additive, premultiplied).
void ps3_glare_composite_draw(Ps3Glare& glare, GLuint glare_texture,
                              GLuint noise_texture, int width, int height) {
  if (!glare.ready || glare_texture == 0) {
    return;
  }
  glViewport(0, 0, width, height);
  glDisable(GL_SCISSOR_TEST);
  glUseProgram(glare.composite_program);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, glare_texture);
  glUniform1i(glare.composite_glare_location, 0);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, noise_texture);
  glUniform1i(glare.composite_noise_location, 1);
  glEnable(GL_BLEND);
  glBlendFunc(GL_ONE, GL_ONE);
  glBindVertexArray(glare.quad_vao);
  glDrawArrays(GL_TRIANGLE_FAN, 0, 4);
  glBindVertexArray(0);
  glDisable(GL_BLEND);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, 0);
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
  log_line("[OpenXMB] %s uniforms: u_viewport=%d, u_texture=%d",
           program_label, out.viewport_location, out.texture_location);

  if (out.viewport_location < 0 || out.texture_location < 0) {
    log_line("[OpenXMB] %s required uniform missing", program_label);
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
      log_line("[OpenXMB] shape batch: glGenVertexArrays/glGenBuffers failed");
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
      log_line("[OpenXMB] shape batch: glGetError after init: 0x%04x", error);
      shutdown();
      return false;
    }

    log_line("[OpenXMB] shape batch: %d rounded quads / %d vertices / %zu "
             "bytes, one dynamic VBO",
             kRoundedQuadCapacity, kRoundedVertexCapacity,
             sizeof(ShapeVertex) * kRoundedVertexCapacity);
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
        log_line("[OpenXMB] shape batch overflow: capacity %d vertices, "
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
  GlassProgram glass_program{};
  FrameProgram frame_program{};
  BlurProgram blur_program{};
  // Composited background sampled by the glass shader, and the optional
  // environment materials.
  GLuint glass_background_texture = 0;
  int glass_background_width = 0;
  int glass_background_height = 0;
  GLuint glass_ambient_texture = 0;
  GLuint glass_environment_texture = 0;
  ShaderProgram wave_program{};
  ProceduralWaveProgram procedural_wave_program{};
  ShaderProgram captured_wave_program{};
  ShaderProgram monthly_program{};

  // Desktop procedural_wave_renderer::render() uploads settings + the 64 x 28
  // control grid every frame. The fixed CPU scratch buffers live in the
  // sampler; the GLES upload target is the R32F texture below.
  openxmb::switch_port::procedural_wave_settings wave_settings{};
  openxmb::switch_port::procedural_particle_settings wave_particles{};
  openxmb::switch_port::procedural_wave_sampler wave_sampler{};
  // Two additional ribbon layers give the sheet the reference's depth: a wide
  // slow veil behind the detailed sheet and a mid layer between them. Each
  // layer owns a sampler so its temporal smoothing stays independent.
  openxmb::switch_port::procedural_wave_settings wave_settings_veil{};
  openxmb::switch_port::procedural_wave_settings wave_settings_mid{};
  openxmb::switch_port::procedural_wave_sampler wave_sampler_veil{};
  openxmb::switch_port::procedural_wave_sampler wave_sampler_mid{};
  GLuint wave_control_texture = 0;
  GLuint wave_index_buffer = 0;
  GLuint wave_vao = 0;
  GLuint wave_index_count = 0;

  // PS3 wave sheet (Original background). The rope simulation supplies the
  // 19 x 19 clip-space control points; the 128 x 128 sheet is drawn from an
  // index buffer with no vertex attributes.
  Ps3WaveProgram ps3_wave_program{};
  openxmb::switch_port::ps3_wave_settings ps3_wave_settings{};
  openxmb::switch_port::ps3_wave ps3_wave_sampler{};
  GLuint ps3_wave_control_texture = 0;
  GLuint ps3_wave_index_buffer = 0;
  GLuint ps3_wave_vao = 0;
  GLuint ps3_wave_index_count = 0;
  double ps3_wave_last_seconds = -1.0;
  // The console's own lines1 program, loaded from the user's lines.qrc. When
  // it is unavailable, Original keeps the ps3_wave.* stand-in shading.
  Ps3LinesProgram ps3_lines_program{};
  openxmb::switch_port::ps3_lines_assets ps3_lines_assets{};
  // The console's LinesController: wave colour, exposure and dither.
  Ps3LinesControllerProgram ps3_lines_controller{};
  // The console's HDR glare chain, when lines.qrc has it.
  Ps3Glare ps3_glare{};
  std::array<std::uint8_t, 32 * 32 * 4> ps3_noise_pixels{};
  std::uint32_t ps3_noise_counter = 0;
  // The wave's Encode output and the controller's display result.
  render_target ps3_wave_target{};
  render_target ps3_lines_target{};
  int ps3_lines_width = 0;
  int ps3_lines_height = 0;
  // The glare needs the display the console feeds it: the month gradient behind
  // the wave. The gradient is drawn a second time into ps3_background_target and
  // LinesController runs over it into ps3_glare_target; the visible wave keeps
  // its black background so the palette stays the engine's.
  render_target ps3_background_target{};
  render_target ps3_glare_target{};
  // Quarter-resolution glow target for the sheet: the sharp ribbon is drawn to
  // the screen and the same pass is drawn here, blurred, and composited
  // additively to give the broad soft body the console's post pass produces.
  render_target ps3_bloom_a{};
  render_target ps3_bloom_b{};
  int ps3_bloom_width = 0;
  int ps3_bloom_height = 0;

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
  bool overflow_logged = false;
  bool triangle_overflow_logged = false;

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

  // Desktop `procedural_wave_renderer::render()`: update the fixed CPU sampler
  // (which adds +36 s exactly like the desktop), upload settings/control, then
  // draw the 100 x 100 ribbon grid and the instanced sparkles. Vulkan used a
  // storage buffer, push constants and three render-pass pipelines; GLES uses
  // a 28 x 64 R32F control texture, uniform vectors and one program with two
  // blend states.
  // Uploads one procedural-wave frame and optionally draws its ribbon mesh.
  // Shared by the Original layers; the caller keeps the program bound for the
  // sparkle pass.
  void submit_wave_layer(float seconds, color tint, color particle_tint,
                         float brightness, int width, int height,
                         openxmb::switch_port::procedural_wave_sampler& sampler,
                         const openxmb::switch_port::procedural_wave_settings&
                             settings,
                         bool draw_ribbon, bool log_readback) {
    if (procedural_wave_program.program == 0 || wave_control_texture == 0 ||
        wave_vao == 0 || wave_index_buffer == 0 || width <= 0 || height <= 0) {
      return;
    }
    sampler.update(static_cast<double>(seconds) + 36.0, settings,
                   wave_particles);
    const auto& data = sampler.frame();

    glUseProgram(procedural_wave_program.program);
    glUniform4fv(procedural_wave_program.settings_location, 11,
                 &data.settings[0][0]);
    // One-time readback: confirms the vec4 array actually reached the program
    // and records the control-point amplitude for the porting notes.
    if (log_readback) {
      static bool logged_settings = false;
      if (!logged_settings) {
        logged_settings = true;
        std::array<float, 44> readback{};
        for (int i = 0; i < 11; ++i) {
          glGetUniformfv(procedural_wave_program.program,
                         procedural_wave_program.settings_location + i,
                         &readback[static_cast<std::size_t>(i) * 4]);
        }
        const auto [lo, hi] =
            std::minmax_element(data.control.begin(), data.control.end());
        log_line("[OpenXMB] procedural wave settings readback: "
                 "posY/tilt/thickness/cos=%g/%g/%g/%g time=%g count=%g "
                 "control=[%g..%g]",
                 readback[6 * 4 + 0], readback[6 * 4 + 1],
                 readback[6 * 4 + 2], readback[6 * 4 + 3],
                 readback[8 * 4 + 2], readback[10 * 4 + 2], *lo, *hi);
      }
    }
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, wave_control_texture);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0,
                    static_cast<GLsizei>(
                        openxmb::switch_port::kProceduralWaveControlPoints),
                    static_cast<GLsizei>(openxmb::switch_port::kProceduralWaveRows),
                    GL_RED, GL_FLOAT, data.control.data());
    glUniform1i(procedural_wave_program.control_location, 0);
    glUniform4f(procedural_wave_program.tint_location, tint.r, tint.g, tint.b,
                1.0f);
    glUniform4f(procedural_wave_program.resolution_time_gain_location,
                static_cast<float>(width), static_cast<float>(height),
                seconds + 100.0f, std::max(0.0f, brightness));
    glUniform4f(procedural_wave_program.particle_tint_location,
                particle_tint.r, particle_tint.g, particle_tint.b, 1.0f);
    glUniform4f(procedural_wave_program.mode_motion_location, 0.0f, 0.0f, 0.0f,
                draw_ribbon ? 1.0f : 0.0f);
    glUniform4f(procedural_wave_program.effect_location, 0.0f, 0.0f, 0.0f,
                0.0f);
    glUniform4f(procedural_wave_program.audio_location, 0.0f, 0.0f, 0.0f,
                0.0f);

    glBindVertexArray(wave_vao);
    if (draw_ribbon) {
      // Desktop ribbon pipeline: srcAlpha / one-minus-srcAlpha.
      glEnable(GL_BLEND);
      glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE,
                          GL_ONE_MINUS_SRC_ALPHA);
      glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, wave_index_buffer);
      glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(wave_index_count),
                     GL_UNSIGNED_SHORT, nullptr);
      ++draw_calls;
      glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    }
    glBindVertexArray(0);
  }

  void draw_procedural_wave(float seconds, color tint, color particle_tint,
                            bool waves, bool particles, float brightness,
                            int width, int height,
                            bool draw_ribbons = true) {
    if (procedural_wave_program.program == 0 || wave_control_texture == 0 ||
        wave_vao == 0 || wave_index_buffer == 0 || width <= 0 || height <= 0) {
      return;
    }
    if (waves && draw_ribbons) {
      submit_wave_layer(seconds, tint, particle_tint, brightness, width, height,
                        wave_sampler_veil, wave_settings_veil,
                        /*draw_ribbon=*/true, /*log_readback=*/false);
      submit_wave_layer(seconds, tint, particle_tint, brightness, width, height,
                        wave_sampler_mid, wave_settings_mid,
                        /*draw_ribbon=*/true, /*log_readback=*/false);
    }
    // The detail layer also uploads the uniforms the sparkle pass reuses.
    submit_wave_layer(seconds, tint, particle_tint, brightness, width, height,
                      wave_sampler, wave_settings, waves && draw_ribbons,
                      /*log_readback=*/true);

    const unsigned particle_count = std::min(
        wave_particles.count, openxmb::switch_port::kProceduralWaveMaxParticles);
    if (particles && particle_count > 0) {
      // Desktop shell/procedural_wave_renderer.cppm sets mode_motion.x = 1 for
      // the sparkle pass; the vertex shader dispatches on it. Without this the
      // instances run the ribbon branch and collapse to zero-area triangles.
      glUseProgram(procedural_wave_program.program);
      glUniform4f(procedural_wave_program.mode_motion_location, 1.0f, 0.0f,
                  0.0f, waves ? 1.0f : 0.0f);
      // Desktop sparkle pipeline: additive colour, straight-alpha alpha.
      glEnable(GL_BLEND);
      glBlendFuncSeparate(GL_ONE, GL_ONE, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
      glBindVertexArray(wave_vao);
      glDrawArraysInstanced(GL_TRIANGLES, 0, 6,
                            static_cast<GLsizei>(particle_count));
      glBindVertexArray(0);
      ++draw_calls;
      // One-time confirmation that the sparkle pass actually dispatches with
      // mode_motion.x = 1 (the vertex shader's particle branch).
      static bool logged_sparkles = false;
      if (!logged_sparkles) {
        logged_sparkles = true;
        log_line("[OpenXMB] procedural wave sparkles: %u instances",
                 particle_count);
      }
    }
  }

  // PS3 wave sheet for the Original background: the CPU rope simulation feeds
  // 19 x 19 clip-space control points and the vertex shader turns them into the
  // 128 x 128 sheet. Updated once per frame; drawn twice (sharp to the screen,
  // soft into the glow target).
  void ps3_wave_update(double seconds) {
    if (ps3_wave_program.program == 0 || ps3_wave_control_texture == 0 ||
        ps3_wave_vao == 0 || ps3_wave_index_buffer == 0) {
      return;
    }
    double dt = 0.0;
    if (ps3_wave_last_seconds < 0.0) {
      dt = std::clamp(seconds, 0.0, 10.0);
    } else {
      dt = std::clamp(seconds - ps3_wave_last_seconds, 0.0, 0.5);
    }
    ps3_wave_last_seconds = seconds;
    ps3_wave_sampler.simulate(dt, 1.0F, ps3_wave_settings);
    const auto& ctrl = ps3_wave_sampler.ctrl();

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, ps3_wave_control_texture);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0,
                    static_cast<GLsizei>(
                        openxmb::switch_port::kPs3WaveRopes),
                    static_cast<GLsizei>(
                        openxmb::switch_port::kPs3WaveRopes),
                    GL_RGBA, GL_FLOAT, ctrl.data());
  }

  // Draws the sheet with additive blending into whatever framebuffer and
  // viewport are bound. `glow` raises the fill so the blurred copy carries a
  // wider body than the sharp pass.
  void ps3_wave_draw(color tint, float brightness, bool glow) {
    if (ps3_wave_program.program == 0 || ps3_wave_vao == 0 ||
        ps3_wave_index_buffer == 0) {
      return;
    }
    glUseProgram(ps3_wave_program.program);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, ps3_wave_control_texture);
    glUniform1i(ps3_wave_program.control_location, 0);
    glUniform4f(ps3_wave_program.tint_location, tint.r, tint.g, tint.b, 1.0F);
    // LINE1.BRIGHTNESS / FRESNEL / FALLOFF from the console's presets scale the
    // material; the values below are the Switch stand-in for lines1.fp.
    const float gain =
        std::max(0.0F, brightness) * ps3_wave_settings.brightness * 0.62F;
    const float fresnel_gain = ps3_wave_settings.fresnel;
    if (glow) {
      // The sheet is a large surface; the console's shader keeps it thin, so the
      // body here is the fresnel-lit folds only (fill = 0), spread by the blur.
      glUniform4f(ps3_wave_program.material_location, 0.04F, 0.85F, gain,
                  1.4F * fresnel_gain);
      glUniform4f(ps3_wave_program.material2_location, 1.8F, 0.30F, 0.9F, 3.0F);
    } else {
      glUniform4f(ps3_wave_program.material_location, 0.0F, 0.85F, gain,
                  2.4F * fresnel_gain);
      glUniform4f(ps3_wave_program.material2_location, 2.8F, 0.35F, 1.4F, 3.0F);
    }
    glBindVertexArray(ps3_wave_vao);
    glEnable(GL_BLEND);
    // Premultiplied light. On screen it fills only the headroom left by the
    // background ("screen" blending), so overlapping folds keep their shape on
    // bright months instead of burning out into a white band.
    const GLenum source = glow ? GL_ONE : GL_ONE_MINUS_DST_COLOR;
    glBlendFuncSeparate(source, GL_ONE, GL_ONE, GL_ONE);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ps3_wave_index_buffer);
    glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(ps3_wave_index_count),
                   GL_UNSIGNED_SHORT, nullptr);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    glBindVertexArray(0);
    ++draw_calls;
  }

  // The same sheet through the console's own lines1 program. With the
  // controller present the fragment stage writes its Encode output into an
  // RGBA8 target (the light in R/G); without it the same light is drawn as the
  // engine's two-tone tint.
  void ps3_lines_draw(color tint, float brightness, bool encode) {
    if (ps3_lines_program.program == 0 || ps3_wave_vao == 0 ||
        ps3_wave_index_buffer == 0) {
      return;
    }
    glUseProgram(ps3_lines_program.program);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, ps3_wave_control_texture);
    glUniform1i(ps3_lines_program.control_location, 0);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, ps3_lines_program.stripes_texture);
    glUniform1i(ps3_lines_program.stripes_location, 1);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, ps3_lines_program.freslut_texture);
    glUniform1i(ps3_lines_program.freslut_location, 2);
    glActiveTexture(GL_TEXTURE3);
    glBindTexture(GL_TEXTURE_2D, ps3_lines_program.encode_texture);
    glUniform1i(ps3_lines_program.encode_texture_location, 3);
    glActiveTexture(GL_TEXTURE0);
    glUniform3f(ps3_lines_program.tint_location, tint.r, tint.g, tint.b);
    glUniform1f(ps3_lines_program.encode_location, encode ? 1.0F : 0.0F);
    glUniform1f(ps3_lines_program.mipmap_bias_location,
                ps3_lines_assets.mipmap_bias);
    glUniform1f(ps3_lines_program.brightness_location,
                ps3_lines_assets.brightness * std::max(0.0F, brightness));
    glUniform1f(ps3_lines_program.fresnel_location,
                ps3_lines_assets.fresnel);
    glUniform1f(ps3_lines_program.spacing_location, ps3_lines_assets.spacing);
    glUniform1f(ps3_lines_program.thinness_location,
                ps3_lines_assets.thinness);
    glBindVertexArray(ps3_wave_vao);
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_ONE, GL_ONE, GL_ONE, GL_ONE);
    if (encode) {
      // The console stores the light in R/G only (the two Encode bytes).
      glColorMask(GL_TRUE, GL_TRUE, GL_FALSE, GL_FALSE);
    }
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ps3_wave_index_buffer);
    glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(ps3_wave_index_count),
                   GL_UNSIGNED_SHORT, nullptr);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    glBindVertexArray(0);
    if (encode) {
      glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    }
    ++draw_calls;
  }

  // Sony's LinesController over the wave target: the encoded light is decoded,
  // tinted with BACKGROUND.3/.4, tone-mapped through the HDR tables and dithered.
  // `back_texture` is the console's Back: the display's background, which the
  // visible wave pass leaves black and the glare pass fills with the month
  // gradient (the glare's alpha comes from the whole display).
  void ps3_lines_controller_draw(GLuint wave_texture, GLuint back_texture,
                                 int width, int height) {
    if (!ps3_lines_controller.ready || wave_texture == 0) {
      return;
    }
    static const float mvm[16] = {
        2.0F, 0.0F, 0.0F, -1.0F, 0.0F, 2.0F, 0.0F, -1.0F,
        0.0F, 0.0F, -1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 1.0F,
    };
    glUseProgram(ps3_lines_controller.program);
    glUniform4fv(ps3_lines_controller.mvm_location, 4, mvm);
    for (int c = 0; c < 4; ++c) {
      const auto& rgb = ps3_lines_assets.background_colour[
          static_cast<std::size_t>(c)];
      glUniform4f(ps3_lines_controller.colour_locations[c], rgb[0], rgb[1],
                  rgb[2], 1.0F);
    }
    glUniform2f(ps3_lines_controller.screen_recip_location,
                1.0F / static_cast<float>(width),
                1.0F / static_cast<float>(height));
    glUniform2f(ps3_lines_controller.screen_offset_location, 0.25F, 0.25F);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, wave_texture);
    glUniform1i(ps3_lines_controller.wave_location, 0);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, back_texture != 0 ? back_texture
                                                   : ps3_lines_controller.black_texture);
    glUniform1i(ps3_lines_controller.back_location, 1);
    // The console rebuilds its dither every frame.
    build_noise_pixels(ps3_noise_counter, ps3_noise_pixels.data());
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, ps3_lines_controller.noise_texture);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 32, 32, GL_RGBA,
                    GL_UNSIGNED_BYTE, ps3_noise_pixels.data());
    glUniform1i(ps3_lines_controller.noise_location, 2);
    glActiveTexture(GL_TEXTURE3);
    glBindTexture(GL_TEXTURE_2D, ps3_lines_controller.expose0_texture);
    glUniform1i(ps3_lines_controller.expose0_location, 3);
    glActiveTexture(GL_TEXTURE4);
    glBindTexture(GL_TEXTURE_2D, ps3_lines_controller.expose1_texture);
    glUniform1i(ps3_lines_controller.expose1_location, 4);
    glActiveTexture(GL_TEXTURE0);

    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);
    glBindVertexArray(ps3_lines_controller.quad_vao);
    glDrawArrays(GL_TRIANGLE_FAN, 0, 4);
    glBindVertexArray(0);
    ++draw_calls;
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
      glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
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
        GL_VERTEX_SHADER, openxmb::switch_port::kQuadVertexShader,
        "quad.vert");
    if (quad_vertex_shader == 0) {
      return false;
    }

    const bool texture_ok = create_overlay_program(
        quad_vertex_shader, openxmb::switch_port::kTextureFragmentShader,
        "texture.frag", "texture program", quad_program);
    const bool text_ok =
        texture_ok &&
        create_overlay_program(quad_vertex_shader,
                               openxmb::switch_port::kTextFragmentShader,
                               "text.frag", "text program", text_program);
    // Glass icon program shares quad.vert, so it must be linked before the
    // vertex shader object is deleted.
    if (text_ok) {
      const GLuint glass_fragment = compile_shader(
          GL_FRAGMENT_SHADER, openxmb::switch_port::kGlassFragmentShader,
          "glass.frag");
      if (glass_fragment == 0) {
        return false;
      }
      glass_program.program =
          link_program(quad_vertex_shader, glass_fragment, "glass program");
      glDeleteShader(glass_fragment);
      if (glass_program.program == 0) {
        return false;
      }
      glass_program.viewport_location =
          glGetUniformLocation(glass_program.program, "u_viewport");
      glass_program.material_location =
          glGetUniformLocation(glass_program.program, "u_material");
      glass_program.background_location =
          glGetUniformLocation(glass_program.program, "u_background");
      glass_program.ambient_location =
          glGetUniformLocation(glass_program.program, "u_ambient");
      glass_program.environment_location =
          glGetUniformLocation(glass_program.program, "u_environment");
      log_line("[OpenXMB] glass program uniforms: u_viewport=%d, u_material=%d, "
               "u_background=%d, u_ambient=%d, u_environment=%d",
               glass_program.viewport_location,
               glass_program.material_location,
               glass_program.background_location,
               glass_program.ambient_location,
               glass_program.environment_location);
      log_line("[OpenXMB] glass: parity with AuroreEngine 52c724e: material "
               "RGBA cache (R light, G gloss, B opacity, A coverage), "
               "background sampled at gl_FragCoord, straight-alpha blend "
               "equals the desktop premultiplied blend");
      if (glass_program.viewport_location < 0 ||
          glass_program.material_location < 0 ||
          glass_program.background_location < 0) {
        log_line("[OpenXMB] glass program required uniform missing");
        return false;
      }
      glUseProgram(glass_program.program);
      glUniform1i(glass_program.material_location, 0);
      glUniform1i(glass_program.background_location, 1);
      if (glass_program.ambient_location >= 0) {
        glUniform1i(glass_program.ambient_location, 2);
      }
      if (glass_program.environment_location >= 0) {
        glUniform1i(glass_program.environment_location, 3);
      }
      glUseProgram(0);
    }
    // Status-bar frame shares quad.vert too; link it before the vertex shader
    // object is deleted.
    if (glass_program.program != 0) {
      const GLuint frame_fragment = compile_shader(
          GL_FRAGMENT_SHADER, openxmb::switch_port::kGlassFrameFragmentShader,
          "glass_frame.frag");
      if (frame_fragment == 0) {
        return false;
      }
      frame_program.program =
          link_program(quad_vertex_shader, frame_fragment, "glass frame program");
      glDeleteShader(frame_fragment);
      if (frame_program.program == 0) {
        return false;
      }
      frame_program.viewport_location =
          glGetUniformLocation(frame_program.program, "u_viewport");
      frame_program.background_location =
          glGetUniformLocation(frame_program.program, "u_background");
      frame_program.size_location =
          glGetUniformLocation(frame_program.program, "u_size");
      frame_program.has_background_location =
          glGetUniformLocation(frame_program.program, "u_has_background");
      log_line("[OpenXMB] glass frame program uniforms: u_viewport=%d, "
               "u_background=%d, u_size=%d, u_has_background=%d",
               frame_program.viewport_location,
               frame_program.background_location, frame_program.size_location,
               frame_program.has_background_location);
      if (frame_program.viewport_location < 0 ||
          frame_program.background_location < 0 ||
          frame_program.size_location < 0 ||
          frame_program.has_background_location < 0) {
        log_line("[OpenXMB] glass frame program required uniform missing");
        return false;
      }
      glUseProgram(frame_program.program);
      glUniform1i(frame_program.background_location, 0);
      glUseProgram(0);
    }
    glDeleteShader(quad_vertex_shader);
    if (!text_ok) {
      return false;
    }

    const GLuint rounded_vertex_shader = compile_shader(
        GL_VERTEX_SHADER, openxmb::switch_port::kRoundedRectVertexShader,
        "rounded_rect.vert");
    if (rounded_vertex_shader == 0) {
      return false;
    }
    const bool rounded_ok = create_overlay_program(
        rounded_vertex_shader,
        openxmb::switch_port::kRoundedRectFragmentShader,
        "rounded_rect.frag", "rounded rect program", rounded_program);
    glDeleteShader(rounded_vertex_shader);
    if (!rounded_ok) {
      return false;
    }

    if (!create_background_program(openxmb::switch_port::kWaveFragmentShader,
                                   "wave.frag", "wave program", false, false,
                                   wave_program)) {
      return false;
    }
    if (!create_procedural_wave_program(procedural_wave_program)) {
      return false;
    }
    if (!create_ps3_wave_program(ps3_wave_program)) {
      return false;
    }
    {
      // Optional authentic path: the console's lines1 program comes from the
      // user's lines.qrc. Missing or unusable archives are not fatal; Original
      // keeps the ps3_wave.* stand-in shading.
      const char* env = std::getenv("OPENXMB_LINES_QRC");
      const std::string lines_path =
          env != nullptr && env[0] != '\0'
              ? std::string(env)
              : std::string("sdmc:/switch/SwitchXMB/lines.qrc");
      ps3_lines_assets =
          openxmb::switch_port::load_ps3_lines(lines_path);
      if (!ps3_lines_assets.available) {
        log_line("[OpenXMB] lines1 unavailable (%s): %s - wave path: FALLBACK "
                 "ps3_wave (stand-in ps3_wave.* shaders, not the console's "
                 "lines1)",
                 lines_path.c_str(), ps3_lines_assets.detail.c_str());
      } else if (!create_ps3_lines_program(ps3_lines_program,
                                           ps3_lines_assets)) {
        log_line("[OpenXMB] lines1 program failed to build (%s) - wave path: "
                 "FALLBACK ps3_wave (stand-in ps3_wave.* shaders)",
                 lines_path.c_str());
        ps3_lines_program = {};
      } else {
        log_line("[OpenXMB] lines1 authentic program ready (%s: "
                 "spacing=%.3f thinness=%.3f brightness=%.3f fresnel=%.3f "
                 "bias=%.3f)",
                 lines_path.c_str(), ps3_lines_assets.spacing,
                 ps3_lines_assets.thinness, ps3_lines_assets.brightness,
                 ps3_lines_assets.fresnel, ps3_lines_assets.mipmap_bias);
        // The colour/exposure pass is optional: when it is present the wave
        // keeps its Encode output and LinesController shades it; otherwise the
        // wave keeps the two-tone tint.
        if (ps3_lines_assets.lines_controller) {
          if (create_ps3_lines_controller_program(ps3_lines_controller,
                                                  ps3_lines_assets)) {
            log_line("[OpenXMB] LinesController ready (%s: exposure=%.3f "
                     "white=%.3f colours=%.3f/%.3f/%.3f %.3f/%.3f/%.3f)",
                     lines_path.c_str(), ps3_lines_assets.exposure,
                     ps3_lines_assets.white_level,
                     ps3_lines_assets.background_colour[2][0],
                     ps3_lines_assets.background_colour[2][1],
                     ps3_lines_assets.background_colour[2][2],
                     ps3_lines_assets.background_colour[3][0],
                     ps3_lines_assets.background_colour[3][1],
                     ps3_lines_assets.background_colour[3][2]);
          } else {
            log_line("[OpenXMB] LinesController failed to build; the wave "
                     "uses the two-tone tint");
            ps3_lines_controller = {};
          }
        } else {
          log_line("[OpenXMB] LinesController unavailable in %s; the wave "
                   "uses the two-tone tint",
                   lines_path.c_str());
        }
        // The HDR glare chain is optional too: it needs the controller's noise
        // and the display-space wave layer to read.
        if (ps3_lines_controller.ready) {
          if (!ps3_lines_assets.glare) {
            log_line("[OpenXMB] glare unavailable in %s; the wave has no halo",
                     lines_path.c_str());
          } else if (create_ps3_glare(ps3_glare, ps3_lines_assets)) {
            log_line("[OpenXMB] glare chain ready (%s)", lines_path.c_str());
          } else {
            log_line("[OpenXMB] glare chain failed to build; the wave has no "
                     "halo");
            ps3_glare = {};
          }
        }
        log_line("[OpenXMB] wave path: authentic (lines.qrc: %s; "
                 "LinesController=%s glare=%s)",
                 lines_path.c_str(),
                 ps3_lines_controller.ready ? "yes" : "no",
                 ps3_glare.ready ? "yes" : "no");
      }
    }
    if (!create_background_program(
            openxmb::switch_port::kCapturedWaveFragmentShader,
            "captured_wave.frag", "captured wave program", true, true,
            captured_wave_program)) {
      return false;
    }
    if (!create_background_program(
            openxmb::switch_port::kMonthlyFragmentShader, "monthly.frag",
            "monthly program", true, true, monthly_program)) {
      return false;
    }

    {
      const GLuint blur_vertex_shader = compile_shader(
          GL_VERTEX_SHADER, openxmb::switch_port::kFullscreenVertexShader,
          "fullscreen.vert");
      if (blur_vertex_shader == 0) {
        return false;
      }
      const GLuint blur_fragment_shader = compile_shader(
          GL_FRAGMENT_SHADER, openxmb::switch_port::kBlurFragmentShader,
          "blur.frag");
      if (blur_fragment_shader == 0) {
        glDeleteShader(blur_vertex_shader);
        return false;
      }
      blur_program.program = link_program(blur_vertex_shader,
                                          blur_fragment_shader,
                                          "blur program");
      glDeleteShader(blur_fragment_shader);
      glDeleteShader(blur_vertex_shader);
      if (blur_program.program == 0) {
        return false;
      }
      blur_program.texture_location =
          glGetUniformLocation(blur_program.program, "u_texture");
      blur_program.texel_location =
          glGetUniformLocation(blur_program.program, "u_texel");
      blur_program.axis_location =
          glGetUniformLocation(blur_program.program, "u_axis");
      blur_program.radius_location =
          glGetUniformLocation(blur_program.program, "u_radius");
      log_line("[OpenXMB] blur program uniforms: u_texture=%d, u_texel=%d, "
               "u_axis=%d, u_radius=%d",
               blur_program.texture_location, blur_program.texel_location,
               blur_program.axis_location, blur_program.radius_location);
      if (blur_program.texture_location < 0 ||
          blur_program.texel_location < 0 ||
          blur_program.axis_location < 0 ||
          blur_program.radius_location < 0) {
        log_line("[OpenXMB] blur program required uniform missing");
        return false;
      }
      glUseProgram(blur_program.program);
      glUniform1i(blur_program.texture_location, 0);
      glUseProgram(0);
    }

    log_line("[OpenXMB] renderer: background shaders compiled and linked at "
             "startup (wave + procedural ribbon + captured wave + monthly)");
    return true;
  }

  // Compile/link already happens in initialize_programs(). This extra pass
  // executes both fullscreen programs once at startup so the driver finishes
  // any lazy shader/pipeline work before the first user-triggered background
  // switch. The 5b device log showed a one-second dip to 49 fps on the first
  // wave -> original switch, which this warm-up is meant to remove.
  bool warm_up_backgrounds() {
    if (wave_program.program == 0 || procedural_wave_program.program == 0 ||
        captured_wave_program.program == 0 || monthly_program.program == 0 ||
        fullscreen_vao == 0) {
      return false;
    }

    GLint previous_framebuffer = 0;
    GLint previous_viewport[4] = {};
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &previous_framebuffer);
    glGetIntegerv(GL_VIEWPORT, previous_viewport);

    GLuint texture_id = 0;
    GLuint framebuffer = 0;
    glGenTextures(1, &texture_id);
    glBindTexture(GL_TEXTURE_2D, texture_id);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 16, 16, 0, GL_RGBA,
                 GL_UNSIGNED_BYTE, nullptr);

    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                           texture_id, 0);
    const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
      log_line("[OpenXMB] renderer: background warm-up FBO incomplete: 0x%04x",
               status);
      glBindFramebuffer(GL_FRAMEBUFFER, previous_framebuffer);
      glDeleteFramebuffers(1, &framebuffer);
      glDeleteTextures(1, &texture_id);
      return false;
    }

    glViewport(0, 0, 16, 16);
    for (const ShaderProgram *program :
         {&wave_program, &captured_wave_program, &monthly_program}) {
      glUseProgram(program->program);
      glUniform1f(program->time_location, 0.0f);
      glUniform2f(program->resolution_location, 16.0f, 16.0f);
      glUniform3f(program->color_location, 0.807f, 0.276f, 0.268f);
      if (program->brightness_location >= 0) {
        glUniform1f(program->brightness_location, 1.0f);
      }
      if (program == &wave_program) {
        glEnable(GL_BLEND);
        glBlendFuncSeparate(GL_ONE, GL_ONE, GL_SRC_ALPHA,
                            GL_ONE_MINUS_SRC_ALPHA);
      } else {
        glDisable(GL_BLEND);
      }
      glBindVertexArray(fullscreen_vao);
      glDrawArrays(GL_TRIANGLES, 0, 3);
    }
    if (rounded_program.program != 0 && white_texture != 0) {
      // Touch the rounded-rectangle pipeline once as well: the first user
      // frame should not pay driver shader/pipeline setup for the new shape
      // program.
      glUseProgram(rounded_program.program);
      glUniform2f(rounded_program.viewport_location, 16.0f, 16.0f);
      glUniform1i(rounded_program.texture_location, 0);
      glActiveTexture(GL_TEXTURE0);
      glBindTexture(GL_TEXTURE_2D, white_texture);
      glEnable(GL_BLEND);
      glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
      shapes.begin();
      current_shape_texture = 0;
      shapes.add_quad(0.0f, 0.0f, 16.0f, 16.0f, 0.0f, 0.0f, 1.0f, 1.0f,
                      color{1.0f, 1.0f, 1.0f, 1.0f},
                      color{0.0f, 0.0f, 0.0f, 0.0f}, 4.0f, 1.0f);
      shapes.flush();
    }
    // Touch the procedural ribbon + sparkle pipeline once so the first
    // Original frame does not pay driver setup. The real sampler output is
    // uploaded, so the warm-up exercises the same uniform/texture path.
    draw_procedural_wave(0.0f, color{0.807f, 0.276f, 0.268f, 1.0f},
                         color{1.0f, 1.0f, 1.0f, 1.0f}, true, true, 1.0f,
                         16, 16);
    glFinish();
    glBindVertexArray(0);
    glUseProgram(0);
    glDisable(GL_BLEND);

    glBindFramebuffer(GL_FRAMEBUFFER, previous_framebuffer);
    glViewport(previous_viewport[0], previous_viewport[1],
               previous_viewport[2], previous_viewport[3]);
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteTextures(1, &texture_id);

    const GLenum error = glGetError();
    if (error != GL_NO_ERROR) {
      log_line("[OpenXMB] renderer: background warm-up GL error: 0x%04x",
               error);
      return false;
    }
    log_line("[OpenXMB] renderer: background programs warmed up (wave, "
             "procedural ribbon, captured wave, monthly)");
    return true;
  }

  bool initialize_buffers() {
    if (!batch.init(kQuadCapacity)) {
      log_line("[OpenXMB] overlay quad batch unavailable");
      return false;
    }
    if (!shapes.init()) {
      log_line("[OpenXMB] rounded shape batch unavailable");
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
      log_line("[OpenXMB] mesh buffers unavailable");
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
      log_line("[OpenXMB] white texture or fullscreen VAO unavailable");
      return false;
    }
    if (!initialize_wave_resources()) {
      return false;
    }
    if (!initialize_ps3_wave_resources()) {
      return false;
    }
    return true;
  }

  // Desktop `procedural_wave_renderer::preload()` uploads a uint16 triangle
  // list for the 100 x 100 grid. GLES uses the same indices. The Vulkan version
  // also built a 512 x 512 Flow grid; that visualizer is not ported, so only the
  // 100 x 100 ribbon grid exists here. The per-frame control points go into a
  // 28 x 64 R32F texture (Vulkan used a 7 KiB storage buffer).
  bool initialize_wave_resources() {
    // Switch calibration against the original PS3 wave captures (720p webm,
    // red/gray). The reference is a translucent silk sheet with two or three
    // broad folds, a narrow bright crest and a defined top edge, not the
    // desktop's fine comb of strings. The CPU sampler and shader math stay
    // untouched; only the material and the high-frequency terms of the control
    // grid are softened.
    wave_settings.brightness = 1.00F;
    // Merge the fine strands into broad folds. The captures have almost no
    // high-frequency ripple: the sheet body is a soft gradient and the eye
    // reads the folds from its silhouette, so zero out the kernel/perturbation
    // jitter that the desktop uses for its comb of hairlines.
    wave_settings.bandFrequency = 1.4F;
    wave_settings.bandAmplitude = 0.15F;
    wave_settings.bandSecondaryFreq = 2.4F;
    wave_settings.bandSecondaryAmp = 0.028F;
    wave_settings.perturbationScale = 0.000F;
    wave_settings.reKernelGain = 0.000F;
    wave_settings.rowSpread = 1.0F;
    // Reference body is milky, not a hairline: fill gives the sheet a soft
    // translucent gradient while a higher fresnel power keeps the specular
    // crest a narrow bright line along the top fold. A low edgeSoft gives the
    // sheet the defined silhouette seen in the captures.
    wave_settings.fill = 0.26F;
    wave_settings.opacity = 0.36F;
    wave_settings.fresnelScale = 1.00F;
    wave_settings.fresnelPower = 4.0F;
    wave_settings.edgeSoft = 0.35F;
    // The reference sheet is wider than the desktop default.
    wave_settings.thickness = 2.4F;
    // The reference dust hugs the sheet instead of covering the frame, with
    // large soft motes and a dense burst at the ribbon's left edge.
    wave_particles.posY = 0.02F;
    wave_particles.spreadY = 0.42F;
    wave_particles.count = 700;
    wave_particles.sizeBase = 2.6F;
    wave_particles.sizeVar = 9.0F;
    wave_particles.opacity = 1.0F;
    // The reference silk crosses the focused row; raise the desktop ribbon by
    // 0.12 NDC (about 65 px at 1080p) so it is not stranded below the list.
    wave_settings.posY = -0.04F;

    // Layered depth, adopted from the reference wave videos: an upper veil and a
    // lower partner sheet around the main ribbon. Separating them in Y (rather
    // than stacking them in place) keeps them readable as distinct ribbons
    // instead of one tangled mass.
    wave_settings_veil = wave_settings;
    wave_settings_veil.flowSpeed = 0.09F;
    wave_settings_veil.thickness = 1.2F;
    wave_settings_veil.bandFrequency = 0.9F;
    wave_settings_veil.bandAmplitude = 0.08F;
    wave_settings_veil.opacity = 0.10F;
    wave_settings_veil.fill = 0.16F;
    wave_settings_veil.fresnelScale = 0.70F;
    wave_settings_veil.fresnelPower = 3.0F;
    wave_settings_veil.edgeSoft = 0.95F;
    wave_settings_veil.tilt = 0.07F;
    wave_settings_veil.posY = 0.20F;

    wave_settings_mid = wave_settings;
    wave_settings_mid.flowSpeed = 0.13F;
    wave_settings_mid.thickness = 1.4F;
    wave_settings_mid.bandFrequency = 1.1F;
    wave_settings_mid.bandAmplitude = 0.09F;
    wave_settings_mid.opacity = 0.08F;
    wave_settings_mid.fill = 0.14F;
    wave_settings_mid.fresnelScale = 0.60F;
    wave_settings_mid.fresnelPower = 3.0F;
    wave_settings_mid.tilt = 0.08F;
    wave_settings_mid.posY = -0.22F;

    constexpr auto grid = openxmb::switch_port::kProceduralWaveGrid;
    std::vector<std::uint16_t> indices;
    indices.reserve((grid - 1) * (grid - 1) * 6);
    for (std::uint32_t row = 0; row + 1 < grid; ++row) {
      for (std::uint32_t col = 0; col + 1 < grid; ++col) {
        const auto a = static_cast<std::uint16_t>(row * grid + col);
        const auto b = static_cast<std::uint16_t>(a + 1);
        const auto c = static_cast<std::uint16_t>(a + grid);
        const auto d = static_cast<std::uint16_t>(c + 1);
        indices.insert(indices.end(), {a, b, d, a, d, c});
      }
    }
    wave_index_count = static_cast<GLuint>(indices.size());

    glGenVertexArrays(1, &wave_vao);
    glGenBuffers(1, &wave_index_buffer);
    if (wave_vao == 0 || wave_index_buffer == 0) {
      log_line("[OpenXMB] procedural wave buffers unavailable");
      return false;
    }
    glBindVertexArray(wave_vao);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, wave_index_buffer);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(indices.size() * sizeof(indices[0])),
                 indices.data(), GL_STATIC_DRAW);
    glBindVertexArray(0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);

    glGenTextures(1, &wave_control_texture);
    if (wave_control_texture == 0) {
      log_line("[OpenXMB] procedural wave control texture unavailable");
      return false;
    }
    glBindTexture(GL_TEXTURE_2D, wave_control_texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(
        GL_TEXTURE_2D, 0, GL_R32F,
        static_cast<GLsizei>(
            openxmb::switch_port::kProceduralWaveControlPoints),
        static_cast<GLsizei>(openxmb::switch_port::kProceduralWaveRows), 0,
        GL_RED, GL_FLOAT, nullptr);
    glBindTexture(GL_TEXTURE_2D, 0);
    const GLenum error = glGetError();
    if (error != GL_NO_ERROR) {
      log_line("[OpenXMB] procedural wave R32F control texture failed: 0x%04x",
               error);
      return false;
    }
    log_line("[OpenXMB] procedural wave resources: grid=%ux%u, indices=%u, "
             "control=%zux%zu R32F",
             grid, grid, wave_index_count,
             openxmb::switch_port::kProceduralWaveControlPoints,
             openxmb::switch_port::kProceduralWaveRows);
    return true;
  }

  // PS3 wave sheet resources: a static 127 x 127 quad index list, a 19 x 19
  // RGBA32F control texture, and the rope's boot state (39 000 simulated steps,
  // the console's warm start). The sheet has no vertex attributes: the vertex
  // shader derives its patch coordinates from gl_VertexID.
  bool initialize_ps3_wave_resources() {
    constexpr int sheet = 128;
    constexpr int cells = sheet - 1;
    std::vector<std::uint16_t> indices;
    indices.reserve(static_cast<std::size_t>(cells) * cells * 6);
    for (int row = 0; row < cells; ++row) {
      for (int col = 0; col < cells; ++col) {
        const auto a = static_cast<std::uint16_t>(row * sheet + col);
        const auto b = static_cast<std::uint16_t>(a + 1);
        const auto c = static_cast<std::uint16_t>(a + sheet);
        const auto d = static_cast<std::uint16_t>(c + 1);
        indices.insert(indices.end(), {a, b, d, a, d, c});
      }
    }
    ps3_wave_index_count = static_cast<GLuint>(indices.size());

    glGenVertexArrays(1, &ps3_wave_vao);
    glGenBuffers(1, &ps3_wave_index_buffer);
    if (ps3_wave_vao == 0 || ps3_wave_index_buffer == 0) {
      log_line("[OpenXMB] ps3 wave buffers unavailable");
      return false;
    }
    glBindVertexArray(ps3_wave_vao);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ps3_wave_index_buffer);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(indices.size() * sizeof(indices[0])),
                 indices.data(), GL_STATIC_DRAW);
    glBindVertexArray(0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);

    glGenTextures(1, &ps3_wave_control_texture);
    if (ps3_wave_control_texture == 0) {
      log_line("[OpenXMB] ps3 wave control texture unavailable");
      return false;
    }
    glBindTexture(GL_TEXTURE_2D, ps3_wave_control_texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F,
                 static_cast<GLsizei>(openxmb::switch_port::kPs3WaveRopes),
                 static_cast<GLsizei>(openxmb::switch_port::kPs3WaveRopes), 0,
                 GL_RGBA, GL_FLOAT, nullptr);
    glBindTexture(GL_TEXTURE_2D, 0);
    const GLenum error = glGetError();
    if (error != GL_NO_ERROR) {
      log_line("[OpenXMB] ps3 wave RGBA32F control texture failed: 0x%04x",
               error);
      return false;
    }

    const auto warm_start = std::chrono::steady_clock::now();
    ps3_wave_sampler.warm(1, ps3_wave_settings);
    const auto warm_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - warm_start)
                             .count();
    log_line("[OpenXMB] ps3 wave resources: sheet=%dx%d, indices=%u, "
             "control=%zux%zu RGBA32F, warm=%lldms (%zu steps)",
             sheet, sheet, ps3_wave_index_count,
             openxmb::switch_port::kPs3WaveRopes,
             openxmb::switch_port::kPs3WaveRopes,
             static_cast<long long>(warm_ms),
             ps3_wave_sampler.warm_steps());
    return true;
  }

  bool initialize_text() {
    if (!text.init(batch, text_program.program,
                   text_program.viewport_location,
                   text_program.texture_location)) {
      log_line("[OpenXMB] text renderer unavailable");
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
    if (wave_control_texture != 0) {
      glDeleteTextures(1, &wave_control_texture);
      wave_control_texture = 0;
    }
    if (wave_index_buffer != 0) {
      glDeleteBuffers(1, &wave_index_buffer);
      wave_index_buffer = 0;
    }
    if (wave_vao != 0) {
      glDeleteVertexArrays(1, &wave_vao);
      wave_vao = 0;
    }
    if (procedural_wave_program.program != 0) {
      glDeleteProgram(procedural_wave_program.program);
      procedural_wave_program = {};
    }
    if (ps3_wave_control_texture != 0) {
      glDeleteTextures(1, &ps3_wave_control_texture);
      ps3_wave_control_texture = 0;
    }
    if (ps3_wave_index_buffer != 0) {
      glDeleteBuffers(1, &ps3_wave_index_buffer);
      ps3_wave_index_buffer = 0;
    }
    if (ps3_wave_vao != 0) {
      glDeleteVertexArrays(1, &ps3_wave_vao);
      ps3_wave_vao = 0;
    }
    if (ps3_wave_program.program != 0) {
      glDeleteProgram(ps3_wave_program.program);
      ps3_wave_program = {};
    }
    if (ps3_lines_program.freslut_texture != 0) {
      glDeleteTextures(1, &ps3_lines_program.freslut_texture);
      ps3_lines_program.freslut_texture = 0;
    }
    if (ps3_lines_program.stripes_texture != 0) {
      glDeleteTextures(1, &ps3_lines_program.stripes_texture);
      ps3_lines_program.stripes_texture = 0;
    }
    if (ps3_lines_program.encode_texture != 0) {
      glDeleteTextures(1, &ps3_lines_program.encode_texture);
      ps3_lines_program.encode_texture = 0;
    }
    if (ps3_lines_program.program != 0) {
      glDeleteProgram(ps3_lines_program.program);
      ps3_lines_program = {};
    }
    for (render_target* target : {&ps3_wave_target, &ps3_lines_target,
                                  &ps3_background_target, &ps3_glare_target}) {
      if (target->framebuffer_ != 0) {
        const GLuint framebuffer = target->framebuffer_;
        glDeleteFramebuffers(1, &framebuffer);
      }
      if (target->texture_ != 0) {
        const GLuint texture = target->texture_;
        glDeleteTextures(1, &texture);
      }
      *target = {};
    }
    ps3_lines_width = 0;
    ps3_lines_height = 0;
    for (GLuint* texture :
         {&ps3_lines_controller.noise_texture,
          &ps3_lines_controller.expose0_texture,
          &ps3_lines_controller.expose1_texture,
          &ps3_lines_controller.black_texture}) {
      if (*texture != 0) {
        glDeleteTextures(1, texture);
        *texture = 0;
      }
    }
    if (ps3_lines_controller.quad_vbo != 0) {
      glDeleteBuffers(1, &ps3_lines_controller.quad_vbo);
      ps3_lines_controller.quad_vbo = 0;
    }
    if (ps3_lines_controller.quad_vao != 0) {
      glDeleteVertexArrays(1, &ps3_lines_controller.quad_vao);
      ps3_lines_controller.quad_vao = 0;
    }
    if (ps3_lines_controller.program != 0) {
      glDeleteProgram(ps3_lines_controller.program);
      ps3_lines_controller = {};
    }
    destroy_ps3_glare(ps3_glare);
    for (ShaderProgram* program :
         {&wave_program, &captured_wave_program, &monthly_program}) {
      if (program->program != 0) {
        glDeleteProgram(program->program);
        *program = {};
      }
    }
    for (OverlayProgram* program :
         {&quad_program, &text_program, &rounded_program}) {
      if (program->program != 0) {
        glDeleteProgram(program->program);
        *program = {};
      }
    }
    if (glass_program.program != 0) {
      glDeleteProgram(glass_program.program);
      glass_program = {};
    }
    if (frame_program.program != 0) {
      glDeleteProgram(frame_program.program);
      frame_program = {};
    }
    if (blur_program.program != 0) {
      glDeleteProgram(blur_program.program);
      blur_program = {};
    }
    glass_background_texture = 0;
    glass_background_width = 0;
    glass_background_height = 0;
    glass_ambient_texture = 0;
    glass_environment_texture = 0;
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
  if (!impl_->initialize_programs()) {
    return false;
  }
  if (!impl_->initialize_buffers()) {
    return false;
  }
  if (!impl_->warm_up_backgrounds()) {
    log_line("[OpenXMB] renderer: background warm-up skipped; first switch "
             "may still pay driver setup cost");
  }
  if (!impl_->initialize_text()) {
    // Step 4 kept the icon path usable when text was unavailable; do the same
    // instead of failing the whole renderer.
    log_line("[OpenXMB] renderer: continuing without text");
  }

  // The desktop renderer defaults to 4x MSAA (config.cppm sampleCount = e4).
  // GLES 3.0 guarantees at least 4x colour renderbuffers; query the real
  // maximum so an exotic driver can be clamped instead of failing an FBO.
  GLint max_samples = 1;
  glGetIntegerv(GL_MAX_SAMPLES, &max_samples);
  impl_->max_samples = max_samples > 0 ? static_cast<int>(max_samples) : 1;
  log_line("[OpenXMB] renderer: GL_MAX_SAMPLES=%d", impl_->max_samples);

  const GLenum error = glGetError();
  if (error != GL_NO_ERROR) {
    log_line("[OpenXMB] renderer: glGetError after init: 0x%04x", error);
  }

  impl_->ready = true;
  log_line("[OpenXMB] renderer: GLES backend ready (batch=%d quads, "
           "mesh=%d vertices, text atlas=step 4)",
           kQuadCapacity, kMeshVertexCapacity);
  return true;
}

void renderer::shutdown() {
  if (impl_) {
    // The glow targets are renderer-owned (render_target lives in the module
    // interface), so they are released here, before the GL programs.
    destroy_render_target(impl_->ps3_bloom_a);
    destroy_render_target(impl_->ps3_bloom_b);
    impl_->ps3_bloom_width = 0;
    impl_->ps3_bloom_height = 0;
    impl_->release();
  }
}

bool renderer::valid() const noexcept {
  return impl_ && impl_->ready;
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
               GL_UNSIGNED_BYTE, rgba);
  glGenerateMipmap(GL_TEXTURE_2D);
  glBindTexture(GL_TEXTURE_2D, 0);

  const GLenum error = glGetError();
  if (error != GL_NO_ERROR) {
    log_line("[OpenXMB] renderer: texture upload %dx%d failed: 0x%04x", width,
             height, error);
    glDeleteTextures(1, &id);
    return false;
  }

  out.id_ = id;
  out.width_ = width;
  out.height_ = height;
  return true;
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
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA,
               GL_UNSIGNED_BYTE, nullptr);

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
    log_line("[OpenXMB] renderer: offscreen FBO incomplete: 0x%04x (%dx%d)",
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

  log_line("[OpenXMB] renderer: offscreen FBO %dx%d RGBA8 complete", width,
           height);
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
    log_line("[OpenXMB] renderer: %dx MSAA FBO incomplete: status=0x%04x "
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

  log_line("[OpenXMB] renderer: %dx MSAA FBO %dx%d complete", samples, width,
           height);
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
    log_line("[OpenXMB] renderer: resolve size mismatch %dx%d -> %dx%d",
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
      value.texture_ == impl_->glass_background_texture) {
    // The glass shader (icons and the status-bar frame) must not keep a
    // deleted texture id when the direct-to-drawable path releases the FBO.
    impl_->glass_background_texture = 0;
    impl_->glass_background_width = 0;
    impl_->glass_background_height = 0;
  }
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

void renderer::draw_blur(const render_target& source,
                         render_target& destination, int axis, int radius) {
  if (!impl_ || !impl_->ready || !source.valid() || !destination.valid() ||
      impl_->blur_program.program == 0 || source.texture_ == destination.texture_ ||
      radius <= 0) {
    return;
  }
  impl_->flush_shapes();
  impl_->flush_batch();

  glBindFramebuffer(GL_FRAMEBUFFER, destination.framebuffer_);
  impl_->current_framebuffer = destination.framebuffer_;
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_BLEND);
  glViewport(0, 0, destination.width_, destination.height_);

  glUseProgram(impl_->blur_program.program);
  glUniform1i(impl_->blur_program.texture_location, 0);
  glUniform2f(impl_->blur_program.texel_location,
              1.0f / static_cast<float>(destination.width_),
              1.0f / static_cast<float>(destination.height_));
  glUniform1i(impl_->blur_program.axis_location, axis);
  glUniform1i(impl_->blur_program.radius_location, radius);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, source.texture_);

  glBindVertexArray(impl_->fullscreen_vao);
  glDrawArrays(GL_TRIANGLES, 0, 3);
  glBindVertexArray(0);
  glBindTexture(GL_TEXTURE_2D, 0);
  ++impl_->draw_calls;
}

void renderer::draw_background(const background_params& params) {
  if (!impl_ || !impl_->ready) {
    return;
  }
  impl_->flush_shapes();
  impl_->flush_batch();

  // Shared fullscreen-program submission for the monthly-background, Waves and
  // captured-wave passes. All of them are opaque; Original draws the monthly
  // gradient and the procedural ribbon mesh on top.
  const auto draw_fullscreen = [&](const ShaderProgram& program) {
    if (program.program == 0) {
      return;
    }
    glUseProgram(program.program);
    glUniform1f(program.time_location, params.time_seconds);
    glUniform2f(program.resolution_location,
                static_cast<float>(impl_->frame_width),
                static_cast<float>(impl_->frame_height));
    glUniform3f(program.color_location, params.theme.r, params.theme.g,
                params.theme.b);
    if (program.brightness_location >= 0) {
      glUniform1f(program.brightness_location, params.brightness);
    }
    if (program.top_location >= 0) {
      glUniform3f(program.top_location, params.top.r, params.top.g,
                  params.top.b);
      glUniform3f(program.bottom_location, params.bottom.r, params.bottom.g,
                  params.bottom.b);
      glUniform1f(program.night_location, params.night);
      glUniform1f(program.span_location, params.direct_span);
    }
    if (program.rise_location >= 0) {
      glUniform1f(program.rise_location, params.wave_rise);
      glUniform1f(program.pulse_location, params.wave_pulse_seconds);
      glUniform1i(program.layers_location, params.wave_layers);
      glUniform1f(program.amplitude_location, params.wave_amplitude);
    }
    glDisable(GL_BLEND);
    glBindVertexArray(impl_->fullscreen_vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
    ++impl_->draw_calls;
  };

  switch (params.mode) {
    case background_mode::wave:
      // User-facing "Waves": a PSP-style wallpaper with the month gradient
      // and five broad, slowly drifting bands with bright crest lines. The
      // shader is opaque and self-contained, so it needs no monthly pass.
      draw_fullscreen(impl_->wave_program);
      break;
    case background_mode::captured_wave:
      draw_fullscreen(impl_->captured_wave_program);
      break;
    case background_mode::monthly:
      draw_fullscreen(impl_->monthly_program);
      break;
    case background_mode::original: {
      // The console's order: the month background (MONTHLY), then the wave's
      // light over it, then the sparkles (procedural_wave.*, particle branch
      // only). With the user's lines.qrc and its LinesController the sheet is
      // encoded into a target, shaded by Sony's controller (BACKGROUND.3/.4,
      // HDR exposure, dither) and composited over the gradient; the same
      // controller also runs over the month gradient itself (the console's
      // display, Background.1/.2 = 1) to feed Sony's HDR glare chain, whose
      // halo is added under the UI.
      const bool authentic = impl_->ps3_lines_program.program != 0;
      const bool controller = authentic && impl_->ps3_lines_controller.ready;
      const int width = impl_->frame_width;
      const int height = impl_->frame_height;
      // OPENXMB_GLARE=0 turns the console's HDR glare off: a debugging and test
      // hook (the harness compares the two captures), and an escape hatch if a
      // driver mishandles the half-float surface.
      static const bool glare_enabled = [] {
        const char* value = std::getenv("OPENXMB_GLARE");
        return value == nullptr || std::string_view(value) != "0";
      }();
      const bool glare_wanted = controller && params.waves_enabled &&
                                impl_->ps3_glare.ready && glare_enabled;
      if (controller && params.waves_enabled) {
        if (width != impl_->ps3_lines_width ||
            height != impl_->ps3_lines_height ||
            !impl_->ps3_wave_target.valid() ||
            !impl_->ps3_lines_target.valid() ||
            (glare_wanted && (!impl_->ps3_background_target.valid() ||
                              !impl_->ps3_glare_target.valid()))) {
          destroy_render_target(impl_->ps3_wave_target);
          destroy_render_target(impl_->ps3_lines_target);
          destroy_render_target(impl_->ps3_background_target);
          destroy_render_target(impl_->ps3_glare_target);
          impl_->ps3_lines_width = 0;
          impl_->ps3_lines_height = 0;
          if (create_render_target(width, height, impl_->ps3_wave_target) &&
              create_render_target(width, height, impl_->ps3_lines_target) &&
              (!glare_wanted ||
               (create_render_target(width, height,
                                     impl_->ps3_background_target) &&
                create_render_target(width, height, impl_->ps3_glare_target)))) {
            impl_->ps3_lines_width = width;
            impl_->ps3_lines_height = height;
          }
          // create_render_target() leaves the default framebuffer bound; the
          // scene was being drawn into its own target.
          glBindFramebuffer(GL_FRAMEBUFFER, impl_->current_framebuffer);
          glViewport(0, 0, width, height);
        }
      }
      const bool glare = glare_wanted && impl_->ps3_lines_width == width &&
                         impl_->ps3_lines_height == height &&
                         impl_->ps3_background_target.valid() &&
                         impl_->ps3_glare_target.valid();
      if (glare) {
        const GLuint saved_framebuffer = impl_->current_framebuffer;
        glBindFramebuffer(GL_FRAMEBUFFER,
                          impl_->ps3_background_target.framebuffer_);
        impl_->current_framebuffer = impl_->ps3_background_target.framebuffer_;
        glViewport(0, 0, width, height);
        draw_fullscreen(impl_->monthly_program);
        glBindFramebuffer(GL_FRAMEBUFFER, saved_framebuffer);
        impl_->current_framebuffer = saved_framebuffer;
        glViewport(0, 0, width, height);
      }
      draw_fullscreen(impl_->monthly_program);
      if (params.waves_enabled) {
        // The console's wave is light over the background, not a tinted sheet.
        const color wave_light{0.98F, 0.88F, 0.86F, 1.0F};
        impl_->ps3_wave_update(params.time_seconds);
        const bool composite = controller &&
                               impl_->ps3_lines_width == width &&
                               impl_->ps3_lines_height == height;
        if (composite) {
          impl_->flush_shapes();
          impl_->flush_batch();
          const GLuint saved_framebuffer = impl_->current_framebuffer;

          // 1. the sheet's Encode output (light in R/G).
          glBindFramebuffer(GL_FRAMEBUFFER,
                            impl_->ps3_wave_target.framebuffer_);
          impl_->current_framebuffer = impl_->ps3_wave_target.framebuffer_;
          glViewport(0, 0, width, height);
          glDisable(GL_SCISSOR_TEST);
          glClearColor(0.0F, 0.0F, 0.0F, 0.0F);
          glClear(GL_COLOR_BUFFER_BIT);
          impl_->ps3_lines_draw(wave_light, params.brightness,
                                /*encode=*/true);

          // 2. the console's LinesController over the encoded wave. The visible
          //    wave layer leaves the background black so the month gradient
          //    stays the engine's palette.
          glBindFramebuffer(GL_FRAMEBUFFER,
                            impl_->ps3_lines_target.framebuffer_);
          impl_->current_framebuffer = impl_->ps3_lines_target.framebuffer_;
          glViewport(0, 0, width, height);
          impl_->ps3_lines_controller_draw(impl_->ps3_wave_target.texture_, 0,
                                           width, height);

          // 3. the console's display for the glare: the same controller over
          //    the month gradient with the wave's light on top.
          if (glare) {
            glBindFramebuffer(GL_FRAMEBUFFER,
                              impl_->ps3_glare_target.framebuffer_);
            impl_->current_framebuffer = impl_->ps3_glare_target.framebuffer_;
            glViewport(0, 0, width, height);
            impl_->ps3_lines_controller_draw(
                impl_->ps3_wave_target.texture_,
                impl_->ps3_background_target.texture_, width, height);
          }

          // 4. the wave's light over the month gradient.
          glBindFramebuffer(GL_FRAMEBUFFER, saved_framebuffer);
          impl_->current_framebuffer = saved_framebuffer;
          glViewport(0, 0, width, height);
          draw_target(impl_->ps3_lines_target,
                      rect{0.0F, 0.0F, static_cast<float>(width),
                           static_cast<float>(height)},
                      blend_mode::additive_premultiplied);

          // 5. the console's HDR glare: GlareSourcePre -> Copy -> six Gaussian
          //    octaves -> AccGlare over that display, then ToneApplyDisplay's
          //    glare term added under the UI.
          if (glare) {
            const GLuint glare_texture = ps3_glare_run(
                impl_->ps3_glare, impl_->ps3_lines_assets,
                impl_->ps3_glare_target.texture_);
            glBindFramebuffer(GL_FRAMEBUFFER, saved_framebuffer);
            impl_->current_framebuffer = saved_framebuffer;
            glViewport(0, 0, width, height);
            ps3_glare_composite_draw(impl_->ps3_glare, glare_texture,
                                     impl_->ps3_lines_controller.noise_texture,
                                     width, height);
          }
        } else {
          const auto draw_sheet = [&](bool glow) {
            if (authentic) {
              // The console's own shader already carries the sheet; the blurred
              // copy only adds the wide body, so it is drawn dimmer.
              const float sheet = glow ? params.brightness * 0.18F
                                       : params.brightness;
              impl_->ps3_lines_draw(wave_light, sheet, /*encode=*/false);
            } else {
              impl_->ps3_wave_draw(wave_light, params.brightness, glow);
            }
          };

          // The sheet is a thin silk ribbon. Without the console's own post
          // pass this stands in for it: draw the sheet into a quarter-resolution
          // target, blur it, and composite the result additively under the
          // sharp crest.
          const int bloom_width = std::max(1, impl_->frame_width / 4);
          const int bloom_height = std::max(1, impl_->frame_height / 4);
          if (bloom_width != impl_->ps3_bloom_width ||
              bloom_height != impl_->ps3_bloom_height ||
              !impl_->ps3_bloom_a.valid() || !impl_->ps3_bloom_b.valid()) {
            destroy_render_target(impl_->ps3_bloom_a);
            destroy_render_target(impl_->ps3_bloom_b);
            impl_->ps3_bloom_width = 0;
            impl_->ps3_bloom_height = 0;
            if (create_render_target(bloom_width, bloom_height,
                                     impl_->ps3_bloom_a) &&
                create_render_target(bloom_width, bloom_height,
                                     impl_->ps3_bloom_b)) {
              impl_->ps3_bloom_width = bloom_width;
              impl_->ps3_bloom_height = bloom_height;
            }
            // create_render_target() binds the new FBO and then the default one;
            // the frame was being drawn into the scene target, so restore it
            // before anything else lands on the wrong surface (first frame only).
            glBindFramebuffer(GL_FRAMEBUFFER, impl_->current_framebuffer);
          }
          const bool glow = impl_->ps3_bloom_width > 0 &&
                            impl_->ps3_bloom_a.valid() &&
                            impl_->ps3_bloom_b.valid();
          if (glow) {
            const GLuint saved_framebuffer = impl_->current_framebuffer;
            glBindFramebuffer(GL_FRAMEBUFFER, impl_->ps3_bloom_a.framebuffer_);
            impl_->current_framebuffer = impl_->ps3_bloom_a.framebuffer_;
            glViewport(0, 0, impl_->ps3_bloom_width, impl_->ps3_bloom_height);
            glDisable(GL_SCISSOR_TEST);
            glClearColor(0.0F, 0.0F, 0.0F, 0.0F);
            glClear(GL_COLOR_BUFFER_BIT);
            draw_sheet(/*glow=*/true);
            // One separable H/V pair spreads the ribbon into the soft body.
            const int glow_radius = authentic ? 3 : 6;
            draw_blur(impl_->ps3_bloom_a, impl_->ps3_bloom_b, 0, glow_radius);
            draw_blur(impl_->ps3_bloom_b, impl_->ps3_bloom_a, 1, glow_radius);
            glBindFramebuffer(GL_FRAMEBUFFER, saved_framebuffer);
            impl_->current_framebuffer = saved_framebuffer;
            glViewport(0, 0, impl_->frame_width, impl_->frame_height);
          }
          draw_sheet(/*glow=*/false);
          if (glow) {
            draw_target(impl_->ps3_bloom_a,
                        rect{0.0F, 0.0F,
                             static_cast<float>(impl_->frame_width),
                             static_cast<float>(impl_->frame_height)},
                        blend_mode::additive_premultiplied);
          }
        }
      }
      impl_->draw_procedural_wave(
          params.time_seconds, params.theme, params.particle_color,
          params.waves_enabled, params.particles_enabled, params.brightness,
          impl_->frame_width, impl_->frame_height, /*draw_ribbons=*/false);
      break;
    }
    case background_mode::image: {
      if (params.image == nullptr || !params.image->valid()) {
        break;
      }
      const float frame_width = static_cast<float>(impl_->frame_width);
      const float frame_height = static_cast<float>(impl_->frame_height);
      const float image_width = static_cast<float>(params.image->width_);
      const float image_height = static_cast<float>(params.image->height_);
      if (image_width <= 0.0f || image_height <= 0.0f) {
        break;
      }
      // Cover the frame without stretching the user image.
      const float scale =
          std::max(frame_width / image_width, frame_height / image_height);
      const float width = image_width * scale;
      const float height = image_height * scale;
      const rect destination{(frame_width - width) * 0.5f,
                             (frame_height - height) * 0.5f, width, height};
      const float brightness = std::clamp(params.brightness, 0.0f, 1.0f);
      draw_image(*params.image, destination,
                 color{brightness, brightness, brightness, 1.0f});
      impl_->flush_batch();
      break;
    }
  }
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
  impl_->batch.add_quad(
      description.destination.x, description.destination.y,
      description.destination.width, description.destination.height,
      description.uv.u0, description.uv.v0, description.uv.u1,
      description.uv.v1, description.tint.r, description.tint.g,
      description.tint.b, description.tint.a, description.rotation_radians);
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
  impl_->shapes.add_quad(
      destination.x, destination.y, destination.width, destination.height,
      0.0f, 0.0f, 1.0f, 1.0f, fill, style.border_color,
      style.corner_radius, style.border_width);
}

void renderer::draw_rounded_image(const texture& image,
                                  const rect& destination, color tint,
                                  float corner_radius) {
  if (!impl_ || !impl_->ready || !image.valid() || destination.empty()) {
    return;
  }
  impl_->flush_batch();
  impl_->bind_shape_texture(image.id_);
  impl_->shapes.add_quad(destination.x, destination.y, destination.width,
                         destination.height, 0.0f, 0.0f, 1.0f, 1.0f, tint,
                         color{0.0f, 0.0f, 0.0f, 0.0f}, corner_radius,
                         0.0f);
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
      log_line("[OpenXMB] renderer: mesh with %zu vertices exceeds capacity "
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
    log_line("[OpenXMB] renderer: %zu triangle draws exceeds capacity %zu, "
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

void renderer::push_clip(const rect& bounds) {
  if (!impl_ || bounds.empty() || impl_->clip_depth >= kClipStackCapacity) {
    return;
  }
  rect clip = bounds;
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

void renderer::set_glass_background(const render_target& target) {
  if (!impl_) {
    return;
  }
  impl_->glass_background_texture = target.texture_;
  impl_->glass_background_width = target.width_;
  impl_->glass_background_height = target.height_;
}

bool renderer::glass_ready() const noexcept {
  return impl_ && impl_->ready && impl_->glass_program.program != 0 &&
         impl_->glass_background_texture != 0 &&
         impl_->glass_background_width > 0 &&
         impl_->glass_background_height > 0;
}

void renderer::set_glass_environment(const texture& ambient,
                                     const texture& environment) {
  if (!impl_) {
    return;
  }
  impl_->glass_ambient_texture = ambient.id_;
  impl_->glass_environment_texture = environment.id_;
}

void renderer::draw_glass_image(const texture& material,
                                const rect& destination, color tint) {
  if (!impl_ || !impl_->ready || !material.valid() || destination.empty() ||
      !glass_ready()) {
    return;
  }
  impl_->flush_shapes();
  impl_->flush_batch();

  const float x0 = destination.x;
  const float y0 = destination.y;
  const float x1 = destination.x + destination.width;
  const float y1 = destination.y + destination.height;
  vertex quad_vertices[6] = {
      make_vertex(x0, y0, 0.0f, 0.0f, tint),
      make_vertex(x1, y0, 1.0f, 0.0f, tint),
      make_vertex(x1, y1, 1.0f, 1.0f, tint),
      make_vertex(x0, y0, 0.0f, 0.0f, tint),
      make_vertex(x1, y1, 1.0f, 1.0f, tint),
      make_vertex(x0, y1, 0.0f, 1.0f, tint),
  };

  glUseProgram(impl_->glass_program.program);
  glUniform2f(impl_->glass_program.viewport_location,
              static_cast<float>(impl_->frame_width),
              static_cast<float>(impl_->frame_height));
  
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, material.id_);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, impl_->glass_background_texture);
  if (impl_->glass_program.ambient_location >= 0) {
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, impl_->glass_ambient_texture);
  }
  if (impl_->glass_program.environment_location >= 0) {
    glActiveTexture(GL_TEXTURE3);
    glBindTexture(GL_TEXTURE_2D, impl_->glass_environment_texture);
  }
  glActiveTexture(GL_TEXTURE0);

  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

  glBindVertexArray(impl_->mesh_vao);
  glBindBuffer(GL_ARRAY_BUFFER, impl_->mesh_vbo);
  glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(quad_vertices), quad_vertices);
  glDrawArrays(GL_TRIANGLES, 0, 6);
  glBindVertexArray(0);
  glBindBuffer(GL_ARRAY_BUFFER, 0);
  // The raw draw bypassed bind_texture(); forget the cached batch texture so
  // the next draw_image_centered() binds its own texture instead of skipping.
  impl_->current_texture = 0;
  ++impl_->draw_calls;
}

void renderer::draw_glass_frame(const rect& destination, color tint) {
  if (!impl_ || !impl_->ready || impl_->frame_program.program == 0 ||
      destination.empty()) {
    return;
  }
  impl_->flush_shapes();
  impl_->flush_batch();

  const float x0 = destination.x;
  const float y0 = destination.y;
  const float x1 = destination.x + destination.width;
  const float y1 = destination.y + destination.height;
  vertex quad_vertices[6] = {
      make_vertex(x0, y0, 0.0f, 0.0f, tint),
      make_vertex(x1, y0, 1.0f, 0.0f, tint),
      make_vertex(x1, y1, 1.0f, 1.0f, tint),
      make_vertex(x0, y0, 0.0f, 0.0f, tint),
      make_vertex(x1, y1, 1.0f, 1.0f, tint),
      make_vertex(x0, y1, 0.0f, 1.0f, tint),
  };

  const bool has_background = impl_->glass_background_texture != 0;
  glUseProgram(impl_->frame_program.program);
  glUniform2f(impl_->frame_program.viewport_location,
              static_cast<float>(impl_->frame_width),
              static_cast<float>(impl_->frame_height));
  glUniform2f(impl_->frame_program.size_location, destination.width,
              destination.height);
  glUniform1i(impl_->frame_program.has_background_location,
              has_background ? 1 : 0);

  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, has_background
                                   ? impl_->glass_background_texture
                                   : impl_->white_texture);

  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

  glBindVertexArray(impl_->mesh_vao);
  glBindBuffer(GL_ARRAY_BUFFER, impl_->mesh_vbo);
  glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(quad_vertices), quad_vertices);
  glDrawArrays(GL_TRIANGLES, 0, 6);
  glBindVertexArray(0);
  glBindBuffer(GL_ARRAY_BUFFER, 0);
  // The frame binds the background/white texture directly; reset the batch
  // cache so the following UI draws rebind their textures.
  impl_->current_texture = 0;
  ++impl_->draw_calls;
}

int renderer::draw_calls() const noexcept {
  return impl_ ? impl_->draw_calls : 0;
}

}  // namespace openxmb::render
