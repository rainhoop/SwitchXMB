// Month/theme palette for the Switch port.
//
// The formulas are the desktop values from src/xmb/presentation/background.cpp
// (month HSV anchors, July bottom override, 1.30 value pre-compensation and the
// dawn/day/dusk/night blend) plus utils::xmb_icon_colour() from src/utils.cpp.
// They are copied here because the switch/ target does not link the desktop
// xmb module; keeping the numbers in one small module makes the parity check
// mechanical. No allocations and no platform calls: callers pass the month and
// local hour, the headless harness passes fixed values, the .nro passes the
// console clock.

module;

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <string_view>

export module openxmb.switch_theme;

export namespace openxmb::switch_port {

struct theme_gradient {
  std::array<float, 3> top{};
  std::array<float, 3> bottom{};
  float night_day_blend = 0.0F;
  // Desktop resolve_manual_background_gradient() sets this to 1.0; the shader
  // then uses the manual diagonal direction instead of the month envelope.
  float direct_gradient_span = 0.0F;
  int month = 0;
};

[[nodiscard]] constexpr int wrap_month(int month) noexcept {
  const auto wrapped = month % 12;
  return wrapped < 0 ? wrapped + 12 : wrapped;
}

[[nodiscard]] std::string_view month_name(int month) noexcept;

// Matches background.cpp night_day_blend().
[[nodiscard]] float night_day_blend(float local_hour) noexcept;

// Matches resolve_background_gradient(): month HSV anchor, July bottom colour.
[[nodiscard]] theme_gradient month_gradient(int month_zero_based,
                                            float local_hour) noexcept;

// Matches resolve_manual_background_gradient(): top = colour * 0.5,
// bottom = colour, both premultiplied by the night brightness.
[[nodiscard]] theme_gradient
manual_gradient(const std::array<float, 3> &rgb, float local_hour) noexcept;

// Switch XMB 3 style: the reference console keeps icons and labels neutral
// warm white even when the wallpaper is orange, green or violet. The desktop
// derives a saturated tint from the month anchor; the port keeps only a trace
// of that hue so the icon set still belongs to the active palette.
[[nodiscard]] std::array<float, 3>
icon_colour(const std::array<float, 3> &base) noexcept;

// Switch XMB 3 style: the silk ribbon and its particles are warm white in the
// reference, not the desktop's saturated effect colour. The theme hue is kept
// at 6 % so a green or violet month still reads as a related palette.
[[nodiscard]] std::array<float, 3>
effect_colour(const std::array<float, 3> &bottom) noexcept;

} // namespace openxmb::switch_port

namespace openxmb::switch_port {
namespace {

struct hsv_anchor {
  float hue_degrees;
  float saturation;
  float value;
};

// Measured xmb-web month anchors (same table as desktop background.cpp).
constexpr std::array<hsv_anchor, 12> kMonthAnchors{{
    {58.6F, 0.630F, 0.785F},
    {88.9F, 0.650F, 0.593F},
    {339.8F, 0.562F, 0.708F},
    {118.1F, 0.713F, 0.277F},
    {270.7F, 0.475F, 0.440F},
    {166.5F, 0.723F, 0.632F},
    {196.0F, 0.620F, 0.585F},
    {288.0F, 0.600F, 0.672F},
    {47.6F, 0.705F, 0.816F},
    {33.2F, 0.590F, 0.314F},
    {0.9F, 0.668F, 0.621F},
    {0.0F, 0.000F, 0.808F},
}};

constexpr hsv_anchor kJulyBottom{242.0F, 0.900F, 0.230F};
constexpr float kValuePrecompensation = 1.30F;

[[nodiscard]] std::array<float, 3> hsv_to_rgb(hsv_anchor anchor) noexcept {
  auto hue = std::fmod(anchor.hue_degrees, 360.0F);
  if (hue < 0.0F) {
    hue += 360.0F;
  }
  const auto saturation = std::clamp(anchor.saturation, 0.0F, 1.0F);
  const auto value = std::max(anchor.value * kValuePrecompensation, 0.0F);
  const auto chroma = value * saturation;
  const auto x =
      chroma * (1.0F - std::abs(std::fmod(hue / 60.0F, 2.0F) - 1.0F));
  const auto match = value - chroma;

  std::array<float, 3> rgb{};
  if (hue < 60.0F) {
    rgb = {chroma, x, 0.0F};
  } else if (hue < 120.0F) {
    rgb = {x, chroma, 0.0F};
  } else if (hue < 180.0F) {
    rgb = {0.0F, chroma, x};
  } else if (hue < 240.0F) {
    rgb = {0.0F, x, chroma};
  } else if (hue < 300.0F) {
    rgb = {x, 0.0F, chroma};
  } else {
    rgb = {chroma, 0.0F, x};
  }
  for (auto &channel : rgb) {
    channel += match;
  }
  return rgb;
}

[[nodiscard]] float clamp_channel(float value) noexcept {
  return std::clamp(value, 0.0F, 1.0F);
}

} // namespace

std::string_view month_name(int month) noexcept {
  constexpr std::array<std::string_view, 12> names{
      "January", "February", "March",     "April",   "May",      "June",
      "July",    "August",   "September", "October", "November", "December"};
  return names[static_cast<std::size_t>(wrap_month(month))];
}

float night_day_blend(float local_hour) noexcept {
  if (!std::isfinite(local_hour)) {
    return 0.0F;
  }
  auto hour = std::fmod(local_hour, 24.0F);
  if (hour < 0.0F) {
    hour += 24.0F;
  }
  if (hour >= 16.5F && hour <= 20.5F) {
    return (hour - 16.5F) / 4.0F;
  }
  if (hour > 20.5F || hour < 4.5F) {
    return 1.0F;
  }
  if (hour >= 4.5F && hour <= 7.0F) {
    return 1.0F - (hour - 4.5F) / 2.5F;
  }
  return 0.0F;
}

theme_gradient month_gradient(int month_zero_based, float local_hour) noexcept {
  const auto month = wrap_month(month_zero_based);
  const auto top = hsv_to_rgb(kMonthAnchors[static_cast<std::size_t>(month)]);
  const auto bottom =
      month == 6 ? hsv_to_rgb(kJulyBottom) : top;
  return {
      .top = top,
      .bottom = bottom,
      .night_day_blend = night_day_blend(local_hour),
      .direct_gradient_span = 0.0F,
      .month = month,
  };
}

theme_gradient
manual_gradient(const std::array<float, 3> &rgb, float local_hour) noexcept {
  const auto night = night_day_blend(local_hour);
  const auto brightness = 1.0F + (0.42F - 1.0F) * night;
  std::array<float, 3> shaded{};
  for (std::size_t index = 0; index < rgb.size(); ++index) {
    shaded[index] = clamp_channel(rgb[index]) * brightness;
  }
  return {
      .top = {shaded[0] * 0.5F, shaded[1] * 0.5F, shaded[2] * 0.5F},
      .bottom = shaded,
      .night_day_blend = night,
      .direct_gradient_span = 1.0F,
      .month = 0,
  };
}

std::array<float, 3>
icon_colour(const std::array<float, 3> &base) noexcept {
  // Warm off-white sampled from the PS3 XMB reference. The 8 % theme mix is
  // deliberately small: on the orange wallpaper the icons stay cream, not pink.
  constexpr std::array<float, 3> neutral{0.965F, 0.945F, 0.905F};
  std::array<float, 3> result{};
  for (std::size_t index = 0; index < base.size(); ++index) {
    const auto channel = clamp_channel(base[index]);
    result[index] =
        clamp_channel(neutral[index] + (channel - neutral[index]) * 0.08F);
  }
  return result;
}

std::array<float, 3>
effect_colour(const std::array<float, 3> &bottom) noexcept {
  constexpr std::array<float, 3> silk{1.000F, 0.920F, 0.780F};
  std::array<float, 3> result{};
  for (std::size_t index = 0; index < bottom.size(); ++index) {
    const auto channel = clamp_channel(bottom[index]);
    result[index] =
        clamp_channel(silk[index] + (channel - silk[index]) * 0.06F);
  }
  return result;
}

} // namespace openxmb::switch_port
