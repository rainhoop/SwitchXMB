// The console's own wave shaders, read from the user's lines.qrc at startup.
//
// Sony's lines1.vpo / lines1.fpo (the wave) and LinesController.vpo/.fpo (the
// colour, exposure and dither of the display buffer) are RSX microcode.
// rsx_cg transpiles them to GLSL ES 3.00 and this module adapts the result to
// the engine:
//   * lines1.vpo gets the 128 x 128 spline-sheet evaluator in front of it;
//   * lines1.fpo keeps its Encode output (the 16-bit light the console's
//     LinesController decodes); a u_encode switch keeps the two-tone tint as
//     the fallback when the controller is unavailable;
//   * LinesController.fpo is Sony's program with the RSX sampler helpers and
//     its own uniform names (their samplers are renamed); its exposure tables
//     and the BACKGROUND/HDR values it reads are provided from the archive.
//
// The archive is never bundled: users put lines.qrc in sdmc:/switch/SwitchXMB/.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace openxmb::switch_port {

struct ps3_lines_assets {
  bool available = false;
  // Why the authentic path is off (missing file, bad archive, patch failed).
  std::string detail;

  // The wave (lines1.vpo + the sheet evaluator; lines1.fpo + u_encode).
  std::string vertex_source;
  std::string fragment_source;

  // The console's LinesController (wave colour, exposure, dither). Optional:
  // when it is absent the wave keeps the two-tone tint.
  bool lines_controller = false;
  std::string lc_vertex_source;
  std::string lc_fragment_source;

  // The console's HDR glare chain (GlareSourcePre, Copy, Gaussian H/V,
  // AccGlare). Optional as a group.
  bool glare = false;
  std::string glare_source_source;
  std::string copy_source;
  std::string gaussian_vertex_source;
  std::string gaussian_fragment_source;
  std::string acc_glare_source;

  std::vector<std::uint8_t> freslut_pixels;  // RGBA8
  int freslut_width = 0;
  int freslut_height = 0;

  // LINE1.mnu (override/day when present).
  float spacing = 407.658F;
  float thinness = 1.0F;
  float brightness = 0.701917F;
  float fresnel = 0.638971F;
  float mipmap_bias = 1.86707F;
  bool wave_state = true;
  int shader = 1;

  // HDR.mnu: the exposure/white tables LinesController samples and (phase B)
  // the glare chain's own parameters.
  float exposure = 1.05F;
  float white_level = 0.899181F;
  float glare_thresh = 0.738857F;
  float glare_level = 1.10245F;
  float glare_sum_pow = 0.557478F;
  std::array<float, 3> gauss_radius{1.23888F, 1.43176F, 1.55787F};
  bool hdr_enabled = true;
  bool glare_enabled = true;

  // BACKGROUND.mnu 1..4 (RGB). LinesController tints the wave with 3 and 4.
  std::array<std::array<float, 3>, 4> background_colour{{
      {{1.0F, 1.0F, 1.0F}},
      {{1.0F, 1.0F, 1.0F}},
      {{0.847347F, 0.846155F, 0.846448F}},
      {{0.92487F, 0.922603F, 0.922933F}},
  }};
};

// `path` is the archive (sdmc:/switch/SwitchXMB/lines.qrc). Never throws; a
// missing or unusable archive leaves `available == false` and explains why.
[[nodiscard]] ps3_lines_assets load_ps3_lines(const std::string& path);

}  // namespace openxmb::switch_port
