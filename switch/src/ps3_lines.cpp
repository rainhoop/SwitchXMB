#include "ps3_lines.hpp"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

#include "qrc.hpp"
#include "rsx_cg.hpp"

namespace openxmb::switch_port {
namespace {

// The console's spline job feeds the wave vertex program these three
// attributes. This is the same sheet the engine's ps3_wave.vert evaluates:
// 128 x 128 vertices, 16 x 16 bicubic B-spline patches over the 19 x 19
// control points (moyou sim/wave.cpp, MIT).
constexpr std::string_view wave_prelude = R"(
uniform highp sampler2D u_ctrl;   // 19x19 control points after FFD + MVP (clip space)
vec4 bsB(float t) { float s = 1.0 - t, t2 = t * t, t3 = t2 * t;
  return vec4(s * s * s, 3.0 * t3 - 6.0 * t2 + 4.0, -3.0 * t3 + 3.0 * t2 + 3.0 * t + 1.0, t3) / 6.0; }
vec4 bsD(float t) { float s = 1.0 - t, t2 = t * t;
  return vec4(-s * s, 3.0 * t2 - 4.0 * t, -3.0 * t2 + 2.0 * t + 1.0, t2) * 0.5; }
float fadeF(float s) { return min(1.0, 10.0 * (0.5 - abs(0.5 - s))); }
)";

constexpr std::string_view wave_main = R"(
void main() {
  int I = gl_VertexID % 128, J = gl_VertexID / 128;
  int pi = I >> 3, pj = J >> 3;
  float tu = float(I & 7) * 0.125, tv = float(J & 7) * 0.125;
  vec4 bu = bsB(tu), bv = bsB(tv), du = bsD(tu), dv = bsD(tv);
  vec4 pos = vec4(0.0), Pu = vec4(0.0), Pv = vec4(0.0);
  for (int r = 0; r < 4; r++) {
    vec4 row = vec4(0.0), rowu = vec4(0.0);
    for (int c = 0; c < 4; c++) {
      vec4 C = texelFetch(u_ctrl, ivec2(pi + c, pj + r), 0);
      row += bu[c] * C; rowu += du[c] * C;
    }
    pos += bv[r] * row; Pu += bv[r] * rowu; Pv += dv[r] * row;
  }
  a_oldpos = pos;
  a_oldnrm = vec4(cross(Pv.xyz, Pu.xyz), 0.0);
  a_oldcrd = vec4(float(J) / 127.0, fadeF(float(I) / 127.0) * fadeF(float(J) / 127.0), 0.0, 1.0);
  rsx_vp_main();
}
)";

std::string_view trim(std::string_view s) {
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t' ||
                        s.front() == '\r' || s.front() == '\n')) {
    s.remove_prefix(1);
  }
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t' ||
                        s.back() == '\r' || s.back() == '\n')) {
    s.remove_suffix(1);
  }
  return s;
}

bool parse_float(std::string_view text, float& out) {
  text = trim(text);
  if (text.empty()) {
    return false;
  }
  float value = 0.0F;
  const auto* first = text.data();
  const auto* last = first + text.size();
  const auto result = std::from_chars(first, last, value);
  if (result.ec != std::errc{} || result.ptr != last) {
    return false;
  }
  out = value;
  return true;
}

// "NAME:type:value" lines; lines starting with # are comments.
std::unordered_map<std::string, float> parse_mnu(std::string_view text) {
  std::unordered_map<std::string, float> out;
  while (!text.empty()) {
    const std::size_t eol = text.find('\n');
    std::string_view line =
        eol == std::string_view::npos ? text : text.substr(0, eol);
    text = eol == std::string_view::npos ? std::string_view{}
                                        : text.substr(eol + 1);
    line = trim(line);
    if (line.empty() || line.front() == '#') {
      continue;
    }
    const std::size_t c1 = line.find(':');
    if (c1 == std::string_view::npos) {
      continue;
    }
    const std::size_t c2 = line.find(':', c1 + 1);
    if (c2 == std::string_view::npos) {
      continue;
    }
    float value = 0.0F;
    if (!parse_float(line.substr(c2 + 1), value)) {
      continue;
    }
    out[std::string(line.substr(0, c1))] = value;
  }
  return out;
}

struct image {
  std::vector<std::uint8_t> pixels;
  int width = 0;
  int height = 0;
};

bool decode_tga(std::span<const std::uint8_t> d, image& out) {
  if (d.size() < 18) {
    return false;
  }
  const int id_len = d[0];
  const int cmap = d[1];
  const int type = d[2];
  const int width = d[12] | (d[13] << 8);
  const int height = d[14] | (d[15] << 8);
  const int bpp = d[16];
  if (type != 2 || cmap != 0 || (bpp != 24 && bpp != 32) || width <= 0 ||
      height <= 0) {
    return false;
  }
  const std::size_t n = static_cast<std::size_t>(width) * height;
  const int step = bpp / 8;
  const std::size_t base = 18 + static_cast<std::size_t>(id_len);
  if (base + n * static_cast<std::size_t>(step) > d.size()) {
    return false;
  }
  out.pixels.resize(n * 4);
  for (std::size_t i = 0; i < n; ++i) {
    const std::uint8_t* p = d.data() + base + i * step;
    out.pixels[i * 4] = p[2];
    out.pixels[i * 4 + 1] = p[1];
    out.pixels[i * 4 + 2] = p[0];
    out.pixels[i * 4 + 3] = step == 4 ? p[3] : 255;
  }
  out.width = width;
  out.height = height;
  return true;
}

// Renames the transpiled `void main()` to rsx_vp_main and prepends the sheet
// evaluator; the appended main calls it.
bool patch_vertex(std::string glsl, std::string& out, std::string& error) {
  const std::string signature = "void main() {";
  const std::size_t pos = glsl.find(signature);
  if (pos == std::string::npos) {
    error = "transpiled lines1.vpo has no main()";
    return false;
  }
  glsl = glsl.substr(0, pos) + std::string(wave_prelude) +
         "\nvoid rsx_vp_main() {" +
         glsl.substr(pos + signature.size());
  glsl += wave_main;
  out = std::move(glsl);
  return true;
}

// The fragment program's last steps are
//     R0 = texture(Encode, (R1).xy);
//     H0 = rsx_h(R0);
//     o_COLOR0 = H0;
// i.e. a 16-bit fixed-point store of the stripe * fresnel * fade light. The
// console's LinesController decodes it again, so with the controller present
// the program keeps its own output. Without one (an archive without the
// controller, or a program that did not link) the same light is written as a
// two-tone tint instead; u_encode selects the branch.
bool patch_fragment(std::string glsl, std::string& out, std::string& error) {
  const std::string block =
      "    R0 = texture(Encode, (R1).xy);\n"
      "    H0 = rsx_h(R0);\n"
      "    o_COLOR0 = H0;\n";
  const std::string replacement =
      "    R0 = texture(Encode, (R1).xy);\n"
      "    float light = clamp((R1).x, 0.0, 1.0);\n"
      "    vec3 body = u_tint * vec3(0.55, 0.22, 0.21);\n"
      "    vec3 crest = vec3(0.92, 0.88, 0.87);\n"
      "    o_COLOR0 = u_encode > 0.5\n"
      "                   ? R0\n"
      "                   : vec4(mix(body, crest, light * light) * light, 1.0);\n";
  const std::size_t pos = glsl.find(block);
  if (pos == std::string::npos) {
    error = "transpiled lines1.fpo layout changed (Encode block not found)";
    return false;
  }
  glsl.replace(pos, block.size(), replacement);
  const std::string output = "layout(location = 0) out vec4 o_COLOR0;";
  const std::size_t out_pos = glsl.find(output);
  if (out_pos == std::string::npos) {
    error = "transpiled lines1.fpo has no COLOR0 output";
    return false;
  }
  glsl.insert(out_pos, "uniform vec3 u_tint;\nuniform float u_encode;\n");
  out = std::move(glsl);
  return true;
}

void replace_all(std::string& text, const std::string& from,
                 const std::string& to) {
  std::size_t pos = 0;
  while ((pos = text.find(from, pos)) != std::string::npos) {
    text.replace(pos, from.size(), to);
    pos += to.size();
  }
}

// LinesController.fpo is the console's colour/exposure/dither pass: it decodes
// the wave's Encode output, tints it with BACKGROUND.3 and .4 (a gradient
// across the sheet), looks the result up in the HDR exposure tables and adds
// the display dither. The RSX sampled Tex0 through a 3 x 3 Gaussian and its
// exposure tables through an unnormalised rect sampler; both become helpers,
// and the samplers get names that cannot collide with the engine's.
bool patch_lines_controller(std::string glsl, std::string& out,
                            std::string& error) {
  replace_all(glsl, "preexpose_ExposeTex0", "u_expose0");
  replace_all(glsl, "preexpose_ExposeTex1", "u_expose1");
  replace_all(glsl, "preexpose_Noise", "u_noise");
  replace_all(glsl, "Tex0", "u_wave");
  replace_all(glsl, "Back", "u_back");

  const std::string wave = "texture(u_wave, (R1).xy)";
  if (glsl.find(wave) == std::string::npos) {
    error = "transpiled LinesController.fpo has no Tex0 sample";
    return false;
  }
  replace_all(glsl, wave, "lc_gauss(u_wave, (R1).xy)");
  replace_all(glsl, "texture(u_expose0,", "lc_expose(u_expose0,");
  replace_all(glsl, "texture(u_expose1,", "lc_expose(u_expose1,");

  const std::string main_signature = "void main() {";
  const std::size_t main_pos = glsl.find(main_signature);
  if (main_pos == std::string::npos) {
    error = "transpiled LinesController.fpo has no main()";
    return false;
  }
  const std::string helpers =
      "vec4 lc_gauss(sampler2D s, vec2 uv) {\n"
      "    ivec2 n = textureSize(s, 0);\n"
      "    vec2 r = 1.0 / vec2(n);\n"
      "    vec2 c = floor(uv * vec2(n)) * r;\n"
      "    return 0.25 * (texture(s, c) + texture(s, c + vec2(r.x, 0.0)) +\n"
      "                   texture(s, c + vec2(0.0, r.y)) + texture(s, c + r));\n"
      "}\n"
      "vec4 lc_expose(sampler2D s, vec2 uv) { return texture(s, uv).xyxy; }\n";
  glsl.insert(main_pos, helpers);
  out = std::move(glsl);
  return true;
}

// Sony's glare chain reads its light through the RSX's anisotropic filter: the
// glare source is a quarter of the screen wide, so one glare texel covers ten
// display texels across, and Copy brings it down to the accumulator's size.
// `glare_sample` is that filter: up to sixteen taps along the major axis with
// the graphics card's bilinear filter for each, and the edge texels weighted
// down the way the RSX's clamp does. The Gaussian and AccGlare passes run at
// the same size as their input, so there the same helper is one bilinear fetch.
std::string glare_helpers(bool half_float) {
  std::string out =
      "vec4 glare_q8(vec4 v) { return floor(clamp(v, 0.0, 1.0) * 255.0 + 0.5) / 255.0; }\n"
      "vec4 glare_f16(vec4 v) { return vec4(unpackHalf2x16(packHalf2x16(v.xy)), unpackHalf2x16(packHalf2x16(v.zw))); }\n"
      "vec4 glare_hw(sampler2D s, vec2 uv) {\n"
      "    vec2 n = vec2(textureSize(s, 0));\n"
      "    uv = clamp(uv, 0.0, 1.0);\n"
      "    float k = clamp(min(uv.x, 1.0 - uv.x) * n.x + 0.5, 0.0, 1.0) *\n"
      "              clamp(min(uv.y, 1.0 - uv.y) * n.y + 0.5, 0.0, 1.0);\n"
      "    return texture(s, uv) * k;\n"
      "}\n"
      "vec4 glare_sample(sampler2D s, vec2 uv) {\n"
      "    vec2 n = vec2(textureSize(s, 0));\n"
      "    vec2 ddx = dFdx(uv), ddy = dFdy(uv);\n"
      "    float la = length(ddx * n), lc = length(ddy * n);\n"
      "    vec2 major = la >= lc ? ddx : ddy;\n"
      "    float taps = clamp(ceil(max(la, lc) / max(min(la, lc), 1e-6)), 1.0, 16.0);\n"
      "    vec4 acc = vec4(0.0);\n"
      "    for (int i = 0; i < 16; ++i) {\n"
      "        if (float(i) >= taps) break;\n"
      "        acc += ";
  out += half_float ? "glare_f16" : "glare_q8";
  out +=
      "(glare_hw(s, uv + major * ((float(i) + 0.5) / taps - 0.5)));\n"
      "    }\n"
      "    return acc / taps;\n"
      "}\n";
  return out;
}

// GlareSourcePre.fpo, Copy.fpo, Gaussian.fpo and AccGlare.fpo are plain
// full-screen fragment programs; the only change is that their one sampler goes
// through the filter above.
bool patch_glare_program(std::string glsl, const char* sampler, bool half_float,
                         const char* label, std::string& out,
                         std::string& error) {
  const std::string sample = std::string("texture(") + sampler + ",";
  if (glsl.find(sample) == std::string::npos) {
    error = std::string("transpiled ") + label + " has no " + sampler +
            " sample";
    return false;
  }
  replace_all(glsl, sample, std::string("glare_sample(") + sampler + ",");
  const std::string signature = "void main() {";
  const std::size_t pos = glsl.find(signature);
  if (pos == std::string::npos) {
    error = std::string("transpiled ") + label + " has no main()";
    return false;
  }
  glsl.insert(pos, glare_helpers(half_float));
  out = std::move(glsl);
  return true;
}

ps3_lines_assets fail(std::string detail) {
  ps3_lines_assets assets;
  assets.detail = std::move(detail);
  return assets;
}

}  // namespace

ps3_lines_assets load_ps3_lines(const std::string& path) {
  qrc_archive archive;
  std::string error;
  if (!qrc_archive::load(path, archive, error)) {
    return fail(error);
  }
  if (!archive.contains("lib/moyou/lines1.vpo") ||
      !archive.contains("lib/moyou/lines1.fpo")) {
    return fail("lines.qrc has no lines1 shaders");
  }

  ps3_lines_assets assets;

  rsx::program vp;
  rsx::program fp;
  try {
    vp = rsx::parse_program(archive.file("lib/moyou/lines1.vpo"));
    fp = rsx::parse_program(archive.file("lib/moyou/lines1.fpo"));
  } catch (const rsx::format_error& e) {
    return fail(std::string("lines1 shader parse: ") + e.what());
  }

  rsx::emit_options vp_options;
  vp_options.attributes_as_globals = true;
  rsx::emit_options fp_options;
  fp_options.guard_zero_divide = true;

  std::string vertex;
  std::string fragment;
  try {
    vertex = rsx::transpile(vp, vp_options, "lines1.vpo");
    fragment = rsx::transpile(fp, fp_options, "lines1.fpo");
  } catch (const rsx::format_error& e) {
    return fail(std::string("lines1 shader decode: ") + e.what());
  }
  if (!patch_vertex(std::move(vertex), assets.vertex_source, error)) {
    return fail(error);
  }
  if (!patch_fragment(std::move(fragment), assets.fragment_source, error)) {
    return fail(error);
  }

  // LinesController: the console's display pass (wave colour, exposure, dither).
  if (archive.contains("lib/moyou/LinesController.vpo") &&
      archive.contains("lib/moyou/LinesController.fpo")) {
    try {
      const rsx::program lc_vp =
          rsx::parse_program(archive.file("lib/moyou/LinesController.vpo"));
      const rsx::program lc_fp =
          rsx::parse_program(archive.file("lib/moyou/LinesController.fpo"));
      rsx::emit_options lc_options;
      std::string lc_vertex =
          rsx::transpile(lc_vp, lc_options, "LinesController.vpo");
      std::string lc_fragment =
          rsx::transpile(lc_fp, lc_options, "LinesController.fpo");
      if (patch_lines_controller(std::move(lc_fragment),
                                 assets.lc_fragment_source, error)) {
        assets.lc_vertex_source = std::move(lc_vertex);
        assets.lines_controller = true;
      } else {
        // The wave still runs; only the colour pass is unavailable.
        assets.lc_vertex_source.clear();
        assets.lc_fragment_source.clear();
      }
    } catch (const rsx::format_error&) {
      assets.lc_vertex_source.clear();
      assets.lc_fragment_source.clear();
    }
  }

  if (!archive.contains("textures/TGA/freslut1.tga")) {
    return fail("lines.qrc has no freslut1.tga");
  }
  image fres;
  if (!decode_tga(archive.file("textures/TGA/freslut1.tga"), fres)) {
    return fail("freslut1.tga is not an uncompressed 24/32-bit TGA");
  }
  assets.freslut_pixels = std::move(fres.pixels);
  assets.freslut_width = fres.width;
  assets.freslut_height = fres.height;

  const std::string mnu_id =
      archive.contains("override/day/LINE1.mnu") ? "override/day/LINE1.mnu"
                                                  : "LINE1.mnu";
  if (!archive.contains(mnu_id)) {
    return fail("lines.qrc has no LINE1.mnu");
  }
  const auto mnu = parse_mnu(archive.text(mnu_id));
  const auto get = [&](const char* name, float& out) {
    const auto it = mnu.find(name);
    if (it != mnu.end()) {
      out = it->second;
    }
  };
  get("SPACING", assets.spacing);
  get("THINNESS", assets.thinness);
  get("BRIGHTNESS", assets.brightness);
  get("FRESNEL", assets.fresnel);
  get("MIPMAP BIAS", assets.mipmap_bias);
  if (const auto it = mnu.find("STATE"); it != mnu.end()) {
    assets.wave_state = it->second != 0.0F;
  }
  if (const auto it = mnu.find("SHADER"); it != mnu.end()) {
    assets.shader = static_cast<int>(it->second);
  }

  // BACKGROUND.mnu / HDR.mnu: the time-of-day preset in override/day wins over
  // the archive's base files. LinesController takes the wave's colour from
  // BACKGROUND.3/.4 and its exposure from HDR.EXPOSURE / WHITE LEVEL.
  const auto read_scoped = [&](const char* file) {
    std::unordered_map<std::string, float> merged;
    const std::string base = std::string(file) + ".mnu";
    const std::string day = "override/day/" + std::string(file) + ".mnu";
    if (archive.contains(base)) {
      for (const auto& [key, value] : parse_mnu(archive.text(base))) {
        merged[key] = value;
      }
    }
    if (archive.contains(day)) {
      for (const auto& [key, value] : parse_mnu(archive.text(day))) {
        merged[key] = value;
      }
    }
    return merged;
  };

  const auto background = read_scoped("BACKGROUND");
  for (int c = 0; c < 4; ++c) {
    const std::string prefix = std::to_string(c + 1) + " ";
    const auto channel = [&](const char* name, float& out) {
      const auto it = background.find(prefix + name);
      if (it != background.end()) {
        out = it->second;
      }
    };
    channel("RED", assets.background_colour[static_cast<std::size_t>(c)][0]);
    channel("GREEN", assets.background_colour[static_cast<std::size_t>(c)][1]);
    channel("BLUE", assets.background_colour[static_cast<std::size_t>(c)][2]);
  }

  const auto hdr = read_scoped("HDR");
  const auto hdr_value = [&](const char* name, float& out) {
    const auto it = hdr.find(name);
    if (it != hdr.end()) {
      out = it->second;
    }
  };
  hdr_value("EXPOSURE", assets.exposure);
  hdr_value("WHITE LEVEL", assets.white_level);
  hdr_value("GLARE THRESH", assets.glare_thresh);
  hdr_value("GLARE LEVEL", assets.glare_level);
  hdr_value("GLARE SUM POW", assets.glare_sum_pow);
  hdr_value("GAUSSIAN RAD R", assets.gauss_radius[0]);
  hdr_value("GAUSSIAN RAD G", assets.gauss_radius[1]);
  hdr_value("GAUSSIAN RAD B", assets.gauss_radius[2]);
  if (const auto it = hdr.find("ENABLED"); it != hdr.end()) {
    assets.hdr_enabled = it->second != 0.0F;
  }
  if (const auto it = hdr.find("GLARE"); it != hdr.end()) {
    assets.glare_enabled = it->second != 0.0F;
  }

  // The HDR glare chain: GlareSourcePre (the display's light), Copy (a quarter
  // of the screen), Gaussian H/V (six octaves) and AccGlare (their weighted
  // sum). Optional as a group; HDR.mnu can switch it off.
  if (assets.hdr_enabled && assets.glare_enabled &&
      archive.contains("lib/glutils/GlareSourcePre.fpo") &&
      archive.contains("lib/glutils/Copy.fpo") &&
      archive.contains("lib/glutils/Gaussian.vpo") &&
      archive.contains("lib/glutils/Gaussian.fpo") &&
      archive.contains("lib/glutils/AccGlare.fpo")) {
    const auto transpile_file = [&](const char* id) {
      return rsx::transpile(rsx::parse_program(archive.file(id)), fp_options,
                            id);
    };
    try {
      std::string source = transpile_file("lib/glutils/GlareSourcePre.fpo");
      std::string copy = transpile_file("lib/glutils/Copy.fpo");
      std::string gaussian_vertex =
          rsx::transpile(rsx::parse_program(archive.file("lib/glutils/Gaussian.vpo")),
                         rsx::emit_options{}, "Gaussian.vpo");
      std::string gaussian = transpile_file("lib/glutils/Gaussian.fpo");
      std::string acc = transpile_file("lib/glutils/AccGlare.fpo");

      std::string glare_source;
      std::string glare_copy;
      std::string glare_gaussian;
      std::string glare_acc;
      if (patch_glare_program(std::move(source), "TexSamp", false,
                              "GlareSourcePre.fpo", glare_source, error) &&
          patch_glare_program(std::move(copy), "CopyTex", true, "Copy.fpo",
                              glare_copy, error) &&
          patch_glare_program(std::move(gaussian), "TexSamp", true,
                              "Gaussian.fpo", glare_gaussian, error) &&
          patch_glare_program(std::move(acc), "TexSamp", true, "AccGlare.fpo",
                              glare_acc, error)) {
        assets.glare_source_source = std::move(glare_source);
        assets.copy_source = std::move(glare_copy);
        assets.gaussian_vertex_source = std::move(gaussian_vertex);
        assets.gaussian_fragment_source = std::move(glare_gaussian);
        assets.acc_glare_source = std::move(glare_acc);
        assets.glare = true;
      }
    } catch (const rsx::format_error&) {
      // The wave and its colour pass still run; only the halo is missing.
      assets.glare = false;
    }
  }

  assets.available = true;
  assets.detail = "lines.qrc: " + mnu_id;
  return assets;
}

}  // namespace openxmb::switch_port
