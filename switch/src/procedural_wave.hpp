// Procedural ribbon CPU sampler for the OpenXMB Switch port.
//
// This is a line-by-line port of the desktop
//   include/openxmb/xmb/procedural_wave.hpp
//   src/xmb/model/procedural_wave.cpp
// files: same constants, same descriptor/kernel table generation and the same
// 64 x 28 control-point output that the viewport shader evaluates. The GPU
// implementations differ (Vulkan storage buffer + push constants vs. GLES
// float texture + uniform vector array), but the values handed to the shader
// are bit-for-bit the desktop values for the same elapsed seconds.
//
// Switch-only code: this header is never referenced by the desktop target.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace openxmb::switch_port {

// Desktop kProceduralWaveRows / kProceduralWaveControlPoints / Grid.
inline constexpr std::size_t kProceduralWaveRows = 64;
inline constexpr std::size_t kProceduralWaveControlPoints = 28;
inline constexpr std::uint32_t kProceduralWaveGrid = 100;
inline constexpr std::uint32_t kProceduralWaveMaxParticles = 4096;

// Defaults copied verbatim from ProceduralWaveSettings in the desktop header.
struct procedural_wave_settings {
  float flowSpeed{0.18F}, tension{0.12F}, damping{0.0001F};
  float length{0.306001F}, spacing{407.658F}, timeStep{1.0F};
  float bandAmplitude{0.200F}, bandSecondaryFreq{7.0F}, bandSecondaryAmp{0.025F};
  float travelSpeed1{0.25F}, travelAmp1{0.014F}, travelSpeed2{0.15F},
      travelAmp2{0.008F};
  float perturbation{0.0998587F}, perturbationScale{0.07F};
  float waveCosAmp{0.09F}, waveBias{-0.1F}, waveHeightScale{0.5F},
      waveSoftClip{0.22F};
  float rePipelineBlend{0.45F}, reDescriptorStrength{0.7F},
      reSyntheticDescriptorSeed{1337.0F};
  float reSyntheticDescriptorMotion{0.65F}, reKernelGain{0.04F},
      reNormalizeGain{0.08F};
  float reKernelPhaseStep{0.45F}, reIndexJitter{0.006F},
      reTemporalSmooth{0.84F};
  float fresnelPower{3.0F}, fresnelScale{1.3F}, opacity{0.65F},
      brightness{0.98F}, zDetailScale{0.08F};
  float ffdScale1X{1.5F}, ffdScale1Y{1.00077F}, ffdScale1Z{1.0F};
  float ffdScale2X{2.82755F}, ffdScale2Y{1.27579F}, ffdScale2Z{2.88782F};
  float ffdOffsetX{}, ffdOffsetY{-0.469999F}, ffdOffsetZ{}, ffdYAmp{0.06F},
      ffdZAmp{0.01F};
  float posY{-0.2F}, tilt{0.1F}, thickness{1.9F};
  float bandFrequency{2.0F}, rowSpread{1.7F}, cosFrequency{1.0F},
      fill{0.2F}, edgeSoft{0.6F};

  // Keys match theme parameter names. Invalid/unknown values leave state
  // intact. Kept for parity with the desktop sampler; the Switch port does not
  // load theme wave parameters yet, so the defaults above are used.
  bool set(std::string_view key, float value, bool* changed = nullptr) noexcept;
};

// Defaults copied verbatim from ProceduralParticleSettings.
struct procedural_particle_settings {
  std::uint32_t count{450};
  float opacity{1.0F}, sizeBase{3.6F}, sizeVar{6.0F}, flowSpeed{0.18F};
  float posY{0.1F}, spreadY{1.1F};
};

// GPU frame payload. Desktop uploads settings[16] (11 used) plus the control
// grid through a storage buffer. The Switch GLES path uploads `control` as a
// 28 x 64 R32F texture and `settings` as a vec4[11] uniform array.
struct alignas(16) procedural_wave_frame {
  std::array<std::array<float, 4>, 16> settings{};
  std::array<float, kProceduralWaveRows * kProceduralWaveControlPoints>
      control{};
};

// Fixed scratch storage: update() performs no allocations, file reads or
// random-device calls, matching the desktop guarantee.
class procedural_wave_sampler {
 public:
  void update(double seconds, const procedural_wave_settings& settings,
              const procedural_particle_settings& particles = {}) noexcept;
  [[nodiscard]] const procedural_wave_frame& frame() const noexcept {
    return frame_;
  }
  [[nodiscard]] float displacement(float u, float v) const noexcept;
  void reset_history() noexcept { previous_seconds_ = -1.0; }

 private:
  procedural_wave_frame frame_{};
  std::array<std::uint8_t, 0x2200> descriptor_{};
  std::array<float, 361 * 4> table_{};
  std::array<float, 64 * 4> kernel_{};
  std::array<float, 64 * 4> previous_kernel_{};
  double previous_seconds_{-1.0};
  float previous_seed_{-1.0F};
  float previous_strength_{-1.0F};
  float previous_length_{-1.0F};
  float previous_tension_{-1.0F};
  float previous_scale_{-1.0F};
};

}  // namespace openxmb::switch_port
