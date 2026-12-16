module;

#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>

#include "log.hpp"
#include "xmb_layout.hpp"

module openxmb.switch_boot;

import openxmb.switch_render;

namespace openxmb::switch_port {
namespace {

constexpr std::string_view kIdentity = "SwitchXMB";
constexpr std::string_view kIdentityLogoPath = "romfs:/logo_switchxmb.png";

constexpr std::array<std::string_view, 4> kWarningLines{{
    "PHOTOSENSITIVE EPILEPSY",
    "IF YOU HAVE A HISTORY OF EPILEPSY OR SEIZURES, CONSULT A DOCTOR "
    "BEFORE USE. CERTAIN PATTERNS MAY",
    "TRIGGER SEIZURES WITH NO PRIOR HISTORY. BEFORE USING THIS PRODUCT, "
    "CAREFULLY READ THE INSTRUCTION",
    "MANUAL.",
}};

[[nodiscard]] constexpr double saturate(double value) noexcept {
  return value < 0.0 ? 0.0 : (value > 1.0 ? 1.0 : value);
}

[[nodiscard]] constexpr double ramp(double time, double start,
                                    double end) noexcept {
  return end <= start ? (time >= end ? 1.0 : 0.0)
                      : saturate((time - start) / (end - start));
}

[[nodiscard]] constexpr double smooth(double value) noexcept {
  const auto t = saturate(value);
  return t * t * (3.0 - 2.0 * t);
}

} // namespace

// Desktop src/xmb/presentation/boot_timeline.cpp, verbatim. The velocity
// envelope is integrated instead of multiplying elapsed time by a changing
// speed, which would jump the ribbon phase when the intro settles.
double startup_wave_time(double elapsed) noexcept {
  const double time =
      std::max(0.0, elapsed - boot_milestones::wave_emerge_seconds);
  constexpr double peak = 3.0;
  constexpr double settled = boot_milestones::warning_in_seconds -
                             boot_milestones::wave_emerge_seconds;
  const auto segment = [](double duration, double length, double from,
                          double to) {
    const double t = std::clamp(duration / length, 0.0, 1.0);
    return length * (from * t +
                     (to - from) * (t * t * t - 0.5 * t * t * t * t));
  };
  return segment(time, peak, 0.15, 1.8) +
         segment(time - peak, settled - peak, 1.8, 1.0) +
         std::max(0.0, time - settled);
}

boot_sample sample_boot(double elapsed_seconds) noexcept {
  using m = boot_milestones;
  const auto time =
      std::isfinite(elapsed_seconds) ? std::max(0.0, elapsed_seconds) : 0.0;

  boot_sample sample{};
  sample.identity_alpha =
      smooth(ramp(time, m::identity_in_seconds, m::identity_full_seconds)) *
      (1.0 - smooth(ramp(time, m::identity_fade_seconds,
                         m::identity_out_seconds)));
  sample.warning_alpha =
      time >= m::warning_in_seconds && time < m::warning_out_seconds ? 1.0
                                                                     : 0.0;
  sample.backdrop_alpha =
      0.88 * (1.0 - smooth(ramp(time, m::warning_out_seconds,
                                m::ui_in_seconds)));
  sample.ui_reveal = ramp(time, m::ui_in_seconds, m::complete_seconds);
  sample.complete = time >= m::complete_seconds;
  return sample;
}

bool boot_overlay::initialize(openxmb::render::renderer &renderer,
                              int framebuffer_width, int framebuffer_height) {
  layout_ = make_xmb_layout(framebuffer_width, framebuffer_height);
  framebuffer_width_ = framebuffer_width;
  framebuffer_height_ = framebuffer_height;
  style_identity_ = renderer.add_text_style(34, false);
  style_warning_ = renderer.add_text_style(24, false);
  if (style_identity_ < 0 || style_warning_ < 0) {
    return false;
  }
  identity_text_ = renderer.prepare_text(style_identity_, kIdentity);
  if (identity_text_ < 0) {
    return false;
  }
  if (renderer.load_texture(kIdentityLogoPath.data(), identity_logo_)) {
    log_line("[OpenXMB] boot: identity logo %dx%d loaded from %.*s",
             identity_logo_.width(), identity_logo_.height(),
             static_cast<int>(kIdentityLogoPath.size()),
             kIdentityLogoPath.data());
  } else {
    log_line("[OpenXMB] boot: identity logo missing, using text identity");
  }
  warning_line_count_ = 0;
  for (const auto line : kWarningLines) {
    const int id = renderer.prepare_text(style_warning_, line);
    if (id < 0) {
      return false;
    }
    warning_body_text_[warning_line_count_++] = id;
  }
  warning_title_text_ = warning_body_text_[0];
  initialized_ = true;
  return true;
}

void boot_overlay::resize(int framebuffer_width,
                          int framebuffer_height) noexcept {
  layout_ = make_xmb_layout(framebuffer_width, framebuffer_height);
  framebuffer_width_ = framebuffer_width;
  framebuffer_height_ = framebuffer_height;
}

void boot_overlay::render(openxmb::render::renderer &renderer,
                          double elapsed_seconds) const {
  if (!initialized_) {
    return;
  }
  const boot_sample sample = sample_boot(elapsed_seconds);
  if (sample.complete) {
    return;
  }

  renderer.draw_rect(
      {0.0f, 0.0f, static_cast<float>(framebuffer_width_),
       static_cast<float>(framebuffer_height_)},
      {0.004f, 0.0f, 0.012f, static_cast<float>(sample.backdrop_alpha)});

  if (sample.identity_alpha > 0.001) {
    const float alpha = static_cast<float>(sample.identity_alpha);
    if (identity_logo_.valid()) {
      // Like the original XMB boot identity, the wordmark sits over the ribbon
      // at the same right-centre anchor the text used. The aspect ratio comes
      // from the texture, so it stays sharp at 720p and 1080p.
      const float max_width = 0.365f * static_cast<float>(framebuffer_width_);
      const float width = max_width;
      const float height =
          width * static_cast<float>(identity_logo_.height()) /
          static_cast<float>(identity_logo_.width());
      const float right = layout_.x(1764.0);
      const float center = layout_.y(530.0);
      renderer.draw_image(identity_logo_,
                          {right - width, center - height * 0.5f, width, height},
                          {1.0f, 1.0f, 1.0f, alpha});
    } else if (identity_text_ >= 0) {
      const float max_width = 0.365f * static_cast<float>(framebuffer_width_);
      float draw_scale = layout_.scale;
      float width = renderer.text_width(identity_text_) * draw_scale;
      if (width > max_width && width > 0.0f) {
        draw_scale *= max_width / width;
        width = max_width;
      }
      // Desktop: right edge 1764/1920, centre 530/1080, baseline centre + 0.35
      // of the pixel size (startup_overlay::render).
      const float baseline =
          layout_.y(530.0) + 34.0f * layout_.scale * 0.35f;
      renderer.draw_text(identity_text_, layout_.x(1764.0) - width, baseline,
                         {1.0f, 0.96f, 0.88f, alpha}, draw_scale, 0.0f);
    }
  }

  if (sample.warning_alpha > 0.001) {
    const float scale = layout_.scale;
    // Reference demo_music_theme/t005.jpg: title and three body lines, left
    // edge ~330 logical px, first baseline ~495, 34-logical-px pitch.
    float baseline = layout_.y(495.0);
    for (int index = 0; index < warning_line_count_; ++index) {
      renderer.draw_text(
          warning_body_text_[static_cast<std::size_t>(index)],
          layout_.x(330.0), baseline,
          {1.0f, 1.0f, 1.0f, static_cast<float>(sample.warning_alpha)}, scale,
          2.0f * scale);
      baseline += layout_.height(34.0);
    }
  }
}

void boot_overlay::shutdown(openxmb::render::renderer &renderer) noexcept {
  if (identity_logo_.valid()) {
    renderer.destroy_texture(identity_logo_);
  }
  initialized_ = false;
}

} // namespace openxmb::switch_port
