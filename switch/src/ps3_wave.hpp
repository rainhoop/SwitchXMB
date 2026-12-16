// PS3 XMB wave geometry for the OpenXMB Switch port.
//
// A C++ port of the 19 x 19 rope simulation and FFD deformation that the
// console's VSH uses (sim/wave.cpp from github.com/sagemono/moyou, MIT License,
// (c) 2026 sagemono; the same code MaXMB ships as src/js/ps3wave/sim.js). It
// produces the 19 x 19 clip-space control points that the 128 x 128 wave sheet
// is evaluated from, instead of the desktop port's 64 x 28 control grid.
//
// What is ported: the rope springs, the integer noise, the end constraint, the
// FFD lattice (ffd_shader0..3) and the camera that projects the sheet. What is
// NOT here: the console's own shading program (lines1.fp), which lives only in
// Sony's lines.qrc and cannot be shipped; ps3_wave.frag approximates its look.
//
// Parameters (LINE1.* in lines.qrc) default to a Switch calibration; see
// PORTING_NOTES.md for the values and what they do. No allocation happens in
// simulate()/build_ctrl().
//
// Switch-only code: this header is never referenced by the desktop target.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace openxmb::switch_port {

inline constexpr std::size_t kPs3WaveRopes = 19;
inline constexpr std::size_t kPs3WavePoints = kPs3WaveRopes * kPs3WaveRopes;

// LINE1.* values. MaXMB reads them from the user's lines.qrc; the Switch port
// has no archive and uses the authentic 4.93 "day" preset values here
// (lines.qrc LINE1.mnu + override/day/LINE1.mnu). Only the rope simulation
// parameters are used; FRESNEL/FALLOFF/BRIGHTNESS feed ps3_wave.frag.
struct ps3_wave_settings {
  float timestep{2.0F};
  float tension{0.25F};
  float damping{0.0001F};
  float length{0.306001F};
  float perturbation{0.0998587F};
  float endY{0.4F};
  float endZ{0.2F};
  float ffdParam1{-1.33509F};
  int ffdShader{1};
  std::array<float, 3> ffdScale1{5.67726F, 1.00077F, 1.0F};
  std::array<float, 3> ffdScale2{3.2F, 1.27579F, 2.88782F};
  std::array<float, 3> ffdOffset{0.0F, -0.469999F, 0.0F};
  std::array<float, 3> angle{-0.994157F, 0.0867576F, 0.065364F};
  float angleRot{18.1208F};
  std::array<float, 3> position{-8.2F, -1.08844F, -6.40287F};
  // Console shading values (applied by ps3_wave.frag instead of lines1.fp).
  float brightness{0.701917F};
  float fresnel{0.638971F};
  float falloff{1.00318F};
  int firmware{493};
};

class ps3_wave {
 public:
  // The console's boot state: a straight rope run 36000 + 3000 * n steps
  // (Wave::loadState). Costs roughly 39 000 steps of the 60 Hz simulation.
  void warm(int n, const ps3_wave_settings& settings) noexcept;

  // Resets the accumulated time; the rope keeps its current state.
  void reset_clock() noexcept;

  // Steps the rope at 60 Hz * speed and rebuilds the control points.
  void simulate(double dt_seconds, float speed,
                const ps3_wave_settings& settings) noexcept;

  // 19 x 19 RGBA control points in clip space, row-major (row = rope index j).
  [[nodiscard]] const std::array<float, kPs3WavePoints * 4>& ctrl() const
      noexcept {
    return ctrl_;
  }

  [[nodiscard]] std::size_t steps() const noexcept { return steps_n_; }

  // Steps spent in the last warm() (the boot state, logged once).
  [[nodiscard]] std::size_t warm_steps() const noexcept { return warm_steps_; }

 private:
  void step(const ps3_wave_settings& settings) noexcept;
  void build_ctrl(const ps3_wave_settings& settings) noexcept;
  void ffd_wrap() noexcept;
  void ffd_select(int shader) noexcept;
  void ffd_samples(double time, const std::array<float, 3>& scale1,
                   const std::array<float, 3>& offset) noexcept;
  void ffd_point(double x, double y, double z,
                 const std::array<float, 3>& scale1,
                 const std::array<float, 3>& scale2,
                 const std::array<float, 3>& offset, double* out) noexcept;
  void spring(std::size_t a, std::size_t b, double rest,
              double k) noexcept;
  [[nodiscard]] double rnd() noexcept;

  std::array<double, kPs3WavePoints * 4> prev_{};
  std::array<double, kPs3WavePoints * 4> cur_{};
  std::array<double, kPs3WavePoints * 4> vel_{};
  std::array<double, kPs3WavePoints * 4> pos_{};
  std::array<float, kPs3WavePoints * 4> ctrl_{};

  std::array<double, 128 * 4> samp_{};
  std::array<double, 539 * 4> lat_{};
  std::array<double, 256> ffd_out_{};
  std::array<double, 256> ffd_frozen_{};
  std::array<double, 256> ffd_b_{};
  std::array<double, 256> ffd_a_{};

  int ffd_cur_{1};
  int ffd_prev_{1};
  int ffd_sel_{-1};
  double ffd_w_{0.0};
  double ffd_t_cur_{0.0};
  double ffd_t_old_{0.0};
  bool ffd_flag_{false};

  std::uint32_t rng_n_{0};
  std::size_t steps_n_{0};
  std::size_t warm_steps_{0};
  double line_time_{0.0};
  double tsm_{0.0};
  double acc_{0.0};
  double ffd_time_{0.0};
};

}  // namespace openxmb::switch_port
