// CgBinary (.vpo / .fpo) parser and GLSL ES 3.00 emitter for the console's
// wave shaders. This is a C++ port of moyou's rsx/cgbinary.cpp + rsx/glsl.cpp
// (github.com/sagemono/moyou, MIT License, (c) 2026 sagemono), matching the
// JavaScript port MaXMB ships as src/js/ps3wave/rsx.js.
//
// The emitter produces instruction-exact GLSL: the same operations the RSX
// microcode performs, in the same order. Only the lines* presets are expected
// here; the parser still accepts every container the console writes.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace openxmb::switch_port::rsx {

class format_error : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

struct parameter {
  std::int32_t type = 0;
  std::int32_t resource = 0;
  std::int32_t variability = 0;
  std::int32_t res_index = 0;
  std::string name;
  std::string semantic;
  std::int32_t direction = 0;
  std::int32_t param_no = 0;
  bool referenced = false;
  std::vector<float> defaults;
  std::vector<std::uint32_t> embedded;
};

struct program {
  std::uint32_t profile = 0;
  bool vertex = false;
  std::vector<parameter> params;
  std::span<const std::uint8_t> ucode;
  std::uint32_t instruction_count = 0;
  // Fragment programs only: MRT output registers start at H4/H6/H8 instead of
  // R2/R3/R4 when the FIRST target comes from H0.
  bool output_from_h0 = false;
};

// Parses a CgBinary container. `data` must outlive the returned program
// (ucode is a view into it). Throws format_error.
[[nodiscard]] program parse_program(std::span<const std::uint8_t> data);

struct emit_options {
  bool hwprec = true;
  bool gl330 = false;
  // Emit the input attributes as plain globals instead of `layout(location)`
  // inputs, so a caller can fill them from its own vertex shader (the wave
  // sheet does this).
  bool attributes_as_globals = false;
  // Replace `a / b.x` with 0 when b.x is 0: the console's THINNESS = 1 makes
  // the wave shader divide 0 by 0, and the RSX resolves the NaN texture
  // coordinate to texel 0.
  bool guard_zero_divide = false;
};

// Transpiles to GLSL ES 3.00 (or desktop GLSL 3.30). `name` is only used in the
// header comment.
[[nodiscard]] std::string transpile(const program& prog,
                                    const emit_options& options,
                                    std::string_view name);

}  // namespace openxmb::switch_port::rsx
