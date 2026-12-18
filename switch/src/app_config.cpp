#include "app_config.hpp"

#include "log.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/stat.h>

namespace {

constexpr const char* kConfigDir = "sdmc:/switch/OpenXMB";
constexpr const char* kConfigPath = "sdmc:/switch/OpenXMB/config.txt";

std::string_view trim(std::string_view text) {
  while (!text.empty() &&
         std::isspace(static_cast<unsigned char>(text.front())) != 0) {
    text.remove_prefix(1);
  }
  while (!text.empty() &&
         std::isspace(static_cast<unsigned char>(text.back())) != 0) {
    text.remove_suffix(1);
  }
  return text;
}

bool parse_float(std::string_view text, float& out) {
  const std::string copy(text);
  char* end = nullptr;
  const float value = std::strtof(copy.c_str(), &end);
  if (end == copy.c_str() || end == nullptr || *end != '\0' ||
      !std::isfinite(value)) {
    return false;
  }
  out = value;
  return true;
}

}  // namespace

const char* blur_quality_name(blur_quality quality) {
  switch (quality) {
    case blur_quality::off:
      return "off";
    case blur_quality::simplified:
      return "simplified";
    case blur_quality::full:
      return "full";
  }
  return "off";
}

bool parse_blur_quality(std::string_view text, blur_quality& out) {
  const std::string_view value = trim(text);
  if (value == "off") {
    out = blur_quality::off;
    return true;
  }
  if (value == "simplified") {
    out = blur_quality::simplified;
    return true;
  }
  if (value == "full") {
    out = blur_quality::full;
    return true;
  }
  return false;
}

const char* background_choice_name(background_choice choice) {
  switch (choice) {
    case background_choice::original:
      return "original";
    case background_choice::wave:
      return "wave";
    case background_choice::captured_wave:
      return "captured_wave";
    case background_choice::monthly:
      return "monthly";
  }
  return "original";
}

bool parse_background_choice(std::string_view text, background_choice& out) {
  const std::string_view value = trim(text);
  if (value == "original") {
    out = background_choice::original;
    return true;
  }
  if (value == "wave") {
    out = background_choice::wave;
    return true;
  }
  if (value == "captured_wave") {
    out = background_choice::captured_wave;
    return true;
  }
  if (value == "monthly") {
    out = background_choice::monthly;
    return true;
  }
  if (value == "nebula") {
    // V10: the nebula background was removed; saved configs migrate to the
    // replacement PSP-style wave background.
    out = background_choice::wave;
    return true;
  }
  return false;
}

const char* day_night_choice_name(day_night_choice choice) {
  switch (choice) {
    case day_night_choice::automatic:
      return "auto";
    case day_night_choice::day:
      return "day";
    case day_night_choice::morning:
      return "morning";
    case day_night_choice::dusk:
      return "dusk";
    case day_night_choice::evening:
      return "evening";
    case day_night_choice::night:
      return "night";
  }
  return "auto";
}

bool parse_day_night_choice(std::string_view text, day_night_choice& out) {
  const std::string_view value = trim(text);
  if (value == "auto" || value == "auto.time.of.day") {
    out = day_night_choice::automatic;
    return true;
  }
  if (value == "day") {
    out = day_night_choice::day;
    return true;
  }
  if (value == "morning") {
    out = day_night_choice::morning;
    return true;
  }
  if (value == "dusk") {
    out = day_night_choice::dusk;
    return true;
  }
  if (value == "evening") {
    out = day_night_choice::evening;
    return true;
  }
  if (value == "night") {
    out = day_night_choice::night;
    return true;
  }
  return false;
}

const char* status_bar_style_name(status_bar_style style) {
  switch (style) {
    case status_bar_style::classic:
      return "classic";
    case status_bar_style::plain:
      return "plain";
    case status_bar_style::panel:
      return "panel";
    case status_bar_style::weekday:
      return "weekday";
    case status_bar_style::icons:
      return "icons";
  }
  return "classic";
}

bool parse_status_bar_style(std::string_view text, status_bar_style& out) {
  const std::string_view value = trim(text);
  if (value == "classic") {
    out = status_bar_style::classic;
    return true;
  }
  if (value == "plain") {
    out = status_bar_style::plain;
    return true;
  }
  if (value == "panel") {
    out = status_bar_style::panel;
    return true;
  }
  if (value == "weekday") {
    out = status_bar_style::weekday;
    return true;
  }
  if (value == "icons") {
    out = status_bar_style::icons;
    return true;
  }
  return false;
}

float effective_day_night_hour(day_night_choice choice,
                               float local_hour) noexcept {
  if (!std::isfinite(local_hour)) {
    local_hour = 13.0F;
  }
  float hour = std::fmod(local_hour, 24.0F);
  if (hour < 0.0F) {
    hour += 24.0F;
  }
  switch (choice) {
    case day_night_choice::automatic:
      return hour;
    case day_night_choice::day:
      return 13.0F;
    case day_night_choice::morning:
      // xmb-web fixed Morning = blend 0.25; the desktop samples 6.375 h.
      return 6.375F;
    case day_night_choice::dusk:
      return 18.5F;
    case day_night_choice::evening:
      return 19.5F;
    case day_night_choice::night:
      return 22.0F;
  }
  return hour;
}

void load_app_config(app_config& config) {
  std::FILE* file = std::fopen(kConfigPath, "r");
  if (file == nullptr) {
    log_line("[OpenXMB] config: %s not found, using defaults (blur=%s, bg=%s)",
             kConfigPath, blur_quality_name(config.blur),
             background_choice_name(config.background));
    return;
  }
  char line[256];
  int line_number = 0;
  while (std::fgets(line, sizeof(line), file) != nullptr) {
    ++line_number;
    std::string_view text(line);
    const std::size_t newline = text.find_first_of("\r\n");
    if (newline != std::string_view::npos) {
      text = text.substr(0, newline);
    }
    text = trim(text);
    if (text.empty() || text.front() == '#' || text.front() == ';') {
      continue;
    }
    const std::size_t equals = text.find('=');
    if (equals == std::string_view::npos) {
      log_line("[OpenXMB] config: line %d ignored (no '=')", line_number);
      continue;
    }
    const std::string_view key = trim(text.substr(0, equals));
    const std::string_view value = trim(text.substr(equals + 1));
    if (key == "blur") {
      if (!parse_blur_quality(value, config.blur)) {
        log_line("[OpenXMB] config: line %d has invalid blur value '%.*s', "
                 "keeping %s",
                 line_number, static_cast<int>(value.size()), value.data(),
                 blur_quality_name(config.blur));
      }
    } else if (key == "background") {
      if (!parse_background_choice(value, config.background)) {
        log_line("[OpenXMB] config: line %d has invalid background value '%.*s', "
                 "keeping %s",
                 line_number, static_cast<int>(value.size()), value.data(),
                 background_choice_name(config.background));
      }
    } else if (key == "daynight") {
      if (!parse_day_night_choice(value, config.day_night)) {
        log_line("[OpenXMB] config: line %d has invalid daynight value '%.*s', "
                 "keeping %s",
                 line_number, static_cast<int>(value.size()), value.data(),
                 day_night_choice_name(config.day_night));
      }
    } else if (key == "startup") {
      if (value == "on" || value == "true" || value == "1") {
        config.startup = true;
      } else if (value == "off" || value == "false" || value == "0") {
        config.startup = false;
      } else {
        log_line("[OpenXMB] config: line %d has invalid startup value '%.*s'",
                 line_number, static_cast<int>(value.size()), value.data());
      }
    } else if (key == "media_categories") {
      if (value == "on" || value == "true" || value == "1") {
        config.media_categories = true;
      } else if (value == "off" || value == "false" || value == "0") {
        config.media_categories = false;
      } else {
        log_line("[OpenXMB] config: line %d has invalid media_categories "
                 "value '%.*s' (expected on|off)",
                 line_number, static_cast<int>(value.size()), value.data());
      }
    } else if (key == "quality") {
      if (value == "auto") {
        config.auto_quality = true;
      } else if (value == "fixed") {
        config.auto_quality = false;
      } else {
        log_line("[OpenXMB] config: line %d has invalid quality value '%.*s' "
                 "(expected auto|fixed)",
                 line_number, static_cast<int>(value.size()), value.data());
      }
    } else if (key == "aa") {
      if (value == "auto") {
        config.aa_samples = 0;
      } else if (value == "off") {
        config.aa_samples = 1;
      } else if (value == "2") {
        config.aa_samples = 2;
      } else if (value == "4") {
        config.aa_samples = 4;
      } else {
        log_line("[OpenXMB] config: line %d has invalid aa value '%.*s' "
                 "(expected auto|off|2|4)",
                 line_number, static_cast<int>(value.size()), value.data());
      }
    } else if (key == "motion") {
      if (value == "normal") {
        config.reduced_motion = false;
      } else if (value == "reduced") {
        config.reduced_motion = true;
      } else {
        log_line("[OpenXMB] config: line %d has invalid motion value '%.*s' "
                 "(expected normal|reduced)",
                 line_number, static_cast<int>(value.size()), value.data());
      }
    } else if (key == "wave_speed") {
      float parsed = config.wave_speed;
      if (!parse_float(value, parsed)) {
        log_line("[OpenXMB] config: line %d has invalid wave_speed value "
                 "'%.*s', keeping %.2f",
                 line_number, static_cast<int>(value.size()), value.data(),
                 config.wave_speed);
      } else {
        config.wave_speed = std::clamp(parsed, 0.1F, 3.0F);
      }
    } else if (key == "wave_amplitude") {
      float parsed = config.wave_amplitude;
      if (!parse_float(value, parsed)) {
        log_line("[OpenXMB] config: line %d has invalid wave_amplitude value "
                 "'%.*s', keeping %.2f",
                 line_number, static_cast<int>(value.size()), value.data(),
                 config.wave_amplitude);
      } else {
        config.wave_amplitude = std::clamp(parsed, 0.2F, 2.0F);
      }
    } else if (key == "wave_layers") {
      int parsed = 0;
      bool digits = !value.empty();
      for (const char ch : value) {
        if (ch < '0' || ch > '9') {
          digits = false;
          break;
        }
        parsed = parsed * 10 + (ch - '0');
        if (parsed > 99) {
          digits = false;
          break;
        }
      }
      if (digits && parsed >= 2 && parsed <= 4) {
        config.wave_layers = parsed;
      } else {
        log_line("[OpenXMB] config: line %d has invalid wave_layers value "
                 "'%.*s' (expected 2..4), keeping %d",
                 line_number, static_cast<int>(value.size()), value.data(),
                 config.wave_layers);
      }
    } else if (key == "original_ribbon" || key == "original_sparkles") {
      bool* target = key == "original_ribbon" ? &config.original_ribbon
                                               : &config.original_sparkles;
      if (value == "on" || value == "true" || value == "1") {
        *target = true;
      } else if (value == "off" || value == "false" || value == "0") {
        *target = false;
      } else {
        log_line("[OpenXMB] config: line %d has invalid %.*s value '%.*s' "
                 "(expected on|off)",
                 line_number, static_cast<int>(key.size()), key.data(),
                 static_cast<int>(value.size()), value.data());
      }
    } else if (key == "original_glow" || key == "original_speed") {
      float* target = key == "original_glow" ? &config.original_glow
                                              : &config.original_speed;
      float parsed = *target;
      if (!parse_float(value, parsed)) {
        log_line("[OpenXMB] config: line %d has invalid %.*s value '%.*s', "
                 "keeping %.2f",
                 line_number, static_cast<int>(key.size()), key.data(),
                 static_cast<int>(value.size()), value.data(),
                 static_cast<double>(*target));
      } else {
        *target = std::clamp(parsed, 0.4F, 1.4F);
      }
    } else if (key == "status_style") {
      if (!parse_status_bar_style(value, config.status_style)) {
        log_line("[OpenXMB] config: line %d has invalid status_style value "
                 "'%.*s', keeping %s",
                 line_number, static_cast<int>(value.size()), value.data(),
                 status_bar_style_name(config.status_style));
      }
    } else if (key == "steamgriddb_artwork") {
      if (value == "on" || value == "true" || value == "1") {
        config.steamgriddb_artwork = true;
      } else if (value == "off" || value == "false" || value == "0") {
        config.steamgriddb_artwork = false;
      } else {
        log_line("[OpenXMB] config: line %d has invalid steamgriddb_artwork "
                 "value '%.*s' (expected on|off)",
                 line_number, static_cast<int>(value.size()), value.data());
      }
    } else if (key == "steamgriddb_key") {
      if (value.empty()) {
        config.steamgriddb_key[0] = '\0';
      } else if (value.size() < sizeof(config.steamgriddb_key)) {
        std::memcpy(config.steamgriddb_key, value.data(), value.size());
        config.steamgriddb_key[value.size()] = '\0';
      } else {
        log_line("[OpenXMB] config: line %d steamgriddb_key is too long "
                 "(max %zu characters), ignored",
                 line_number, sizeof(config.steamgriddb_key) - 1);
      }
    } else if (key == "month") {
      if (value == "auto") {
        config.month = -1;
      } else {
        // Parse manually: std::stoi throws on malformed configs, and a bad
        // line must only cost that line, not the whole load.
        int parsed = 0;
        bool digits = !value.empty();
        for (const char ch : value) {
          if (ch < '0' || ch > '9') {
            digits = false;
            break;
          }
          parsed = parsed * 10 + (ch - '0');
          if (parsed > 99) {
            digits = false;
            break;
          }
        }
        if (digits && parsed >= 1 && parsed <= 12) {
          config.month = parsed - 1;
        } else {
          log_line("[OpenXMB] config: line %d has invalid month value '%.*s'",
                   line_number, static_cast<int>(value.size()), value.data());
        }
      }
    } else {
      log_line("[OpenXMB] config: line %d has unknown key '%.*s', ignored",
               line_number, static_cast<int>(key.size()), key.data());
    }
  }
  std::fclose(file);
  log_line("[OpenXMB] config: loaded %s (blur=%s, bg=%s, month=%d, "
           "daynight=%s, startup=%s, media_categories=%s, quality=%s, "
           "aa=%s, motion=%s, waves="
           "%.2f/%.2f/%d, original=%.2f/%.2f/%s/%s, status=%s, steamgriddb=%s)",
           kConfigPath, blur_quality_name(config.blur),
           background_choice_name(config.background), config.month,
           day_night_choice_name(config.day_night),
           config.startup ? "on" : "off",
           config.media_categories ? "on" : "off",
           config.auto_quality ? "auto" : "fixed",
           config.aa_samples == 0 ? "auto"
                                  : (config.aa_samples == 1 ? "off" : "explicit"),
           config.reduced_motion ? "reduced" : "normal",
           static_cast<double>(config.wave_speed),
           static_cast<double>(config.wave_amplitude), config.wave_layers,
           static_cast<double>(config.original_glow),
           static_cast<double>(config.original_speed),
           config.original_ribbon ? "ribbon" : "plain",
           config.original_sparkles ? "sparkles" : "clean",
           status_bar_style_name(config.status_style),
           config.steamgriddb_key[0] != '\0' ? "on" : "off");
}

void save_app_config(const app_config& config) {
  mkdir(kConfigDir, 0777);
  std::FILE* file = std::fopen(kConfigPath, "w");
  if (file == nullptr) {
    log_line("[OpenXMB] config: could not write %s", kConfigPath);
    return;
  }
  std::fprintf(file, "# OpenXMB Switch config\nblur=%s\nbackground=%s\n",
               blur_quality_name(config.blur),
               background_choice_name(config.background));
  std::fprintf(file, "daynight=%s\nstartup=%s\nmedia_categories=%s\n",
               day_night_choice_name(config.day_night),
               config.startup ? "on" : "off",
               config.media_categories ? "on" : "off");
  std::fprintf(file, "motion=%s\n",
               config.reduced_motion ? "reduced" : "normal");
  std::fprintf(file, "wave_speed=%.2f\nwave_amplitude=%.2f\nwave_layers=%d\n",
               static_cast<double>(config.wave_speed),
               static_cast<double>(config.wave_amplitude),
               config.wave_layers);
  std::fprintf(file, "quality=%s\n",
               config.auto_quality ? "auto" : "fixed");
  if (config.aa_samples == 0) {
    std::fprintf(file, "aa=auto\n");
  } else if (config.aa_samples == 1) {
    std::fprintf(file, "aa=off\n");
  } else {
    std::fprintf(file, "aa=%d\n", config.aa_samples);
  }
  if (config.month >= 0 && config.month < 12) {
    std::fprintf(file, "month=%d\n", config.month + 1);
  } else {
    std::fprintf(file, "month=auto\n");
  }
  std::fprintf(file,
               "original_ribbon=%s\noriginal_sparkles=%s\n"
               "original_glow=%.2f\noriginal_speed=%.2f\nstatus_style=%s\n",
               config.original_ribbon ? "on" : "off",
               config.original_sparkles ? "on" : "off",
               static_cast<double>(config.original_glow),
               static_cast<double>(config.original_speed),
               status_bar_style_name(config.status_style));
  std::fprintf(file, "steamgriddb_artwork=%s\n",
               config.steamgriddb_artwork ? "on" : "off");
  if (config.steamgriddb_key[0] != '\0') {
    std::fprintf(file, "steamgriddb_key=%s\n", config.steamgriddb_key);
  }
  if (std::fclose(file) != 0) {
    log_line("[OpenXMB] config: write failed for %s", kConfigPath);
    return;
  }
  log_line("[OpenXMB] config: saved blur=%s, background=%s, daynight=%s, "
           "startup=%s, media_categories=%s, quality=%s, aa=%s, month=%d, "
           "motion=%s, waves=%.2f/%.2f/%d, original=%.2f/%.2f/%s/%s, "
           "status=%s, steamgriddb=%s",
           blur_quality_name(config.blur),
           background_choice_name(config.background),
           day_night_choice_name(config.day_night),
           config.startup ? "on" : "off",
           config.media_categories ? "on" : "off",
           config.auto_quality ? "auto" : "fixed",
           config.aa_samples == 0 ? "auto"
                                  : (config.aa_samples == 1 ? "off" : "explicit"),
           config.month,
           config.reduced_motion ? "reduced" : "normal",
           static_cast<double>(config.wave_speed),
           static_cast<double>(config.wave_amplitude), config.wave_layers,
           static_cast<double>(config.original_glow),
           static_cast<double>(config.original_speed),
           config.original_ribbon ? "ribbon" : "plain",
           config.original_sparkles ? "sparkles" : "clean",
           status_bar_style_name(config.status_style),
           config.steamgriddb_key[0] != '\0' ? "on" : "off");
}
