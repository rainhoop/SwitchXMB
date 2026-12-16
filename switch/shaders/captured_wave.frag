#version 300 es

/* This file is a part of the OpenXMB Nintendo Switch port.
 * Captured wave shader: silk specular ribbon wave over the calendar-driven
 * theme gradient. Ported from desktop shaders/captured_wave.frag and
 * shaders/monthly_background.frag.
 */

precision highp float;

in vec2 vUV;

uniform vec3 u_top_color;
uniform vec3 u_bottom_color;
uniform vec3 u_color;
uniform vec2 u_resolution;
uniform float u_time;
uniform float u_brightness;
uniform float u_night;
uniform float u_span;

out vec4 FragColor;

float hash12(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

vec3 xmb_web_composite(vec3 scene) {
    float exposure = 1.05;
    float white_level = 0.899181;
    return vec3(1.0) - exp(-max(scene, vec3(0.0)) * (exposure / white_level));
}

vec3 monthly_gradient(vec2 uv) {
    float screen_y = clamp(uv.y, 0.0, 1.0);
    if (u_span > 0.0) {
        vec2 manual_direction = vec2(-0.20791169, 0.9781476);
        float u = (dot(uv, manual_direction) - manual_direction.x) /
                  (manual_direction.y - manual_direction.x);
        float t = smoothstep(0.0, u_span, u);
        return mix(u_top_color, u_bottom_color, t);
    }

    float bottom_mix = smoothstep(0.70, 1.0, screen_y);
    vec3 color = mix(u_top_color, u_bottom_color, bottom_mix);

    float luma = dot(color, vec3(0.299, 0.587, 0.114));
    color = max(vec3(luma) + (color - vec3(luma)) * 1.12, vec3(0.0));

    float dip = exp(-pow((screen_y - 0.68) / 0.14, 2.0));
    float value_envelope = 1.05 - 0.26 * dip;
    value_envelope *= 1.0 + 0.05 * smoothstep(0.30, 0.0, screen_y);
    value_envelope *= 1.0 + 0.06 * smoothstep(0.85, 1.0, screen_y);
    color *= value_envelope;

    luma = dot(color, vec3(0.299, 0.587, 0.114));
    color = vec3(luma) + (color - vec3(luma)) * (1.0 + 0.22 * dip);

    float dx = uv.x - 0.52;
    color *= 1.0 - 0.30 * dx * dx * (dx < 0.0 ? 1.6 : 1.0);

    dx = uv.x - 0.5;
    float bottom_edge = clamp(screen_y * abs(dx) * 2.0, 0.0, 1.0);
    float bottom_side = mix(0.847, 0.925, smoothstep(-0.5, 0.5, dx));
    color *= mix(1.0, bottom_side, bottom_edge);

    float top_corner =
        clamp(pow(1.0 - screen_y, 1.5) * (abs(dx) * 2.0), 0.0, 1.0);
    float top_side = mix(0.88, 1.0, smoothstep(0.0, 0.5, dx));
    color *= 1.0 - 0.40 * top_corner * top_side;

    float night = clamp(u_night, 0.0, 1.0);
    float exponent = mix(1.15, 3.4, night);
    float vertical = pow(screen_y, exponent);
    // Match monthly.frag: bright XMB 3 fill with a soft top falloff.
    float top_multiplier = mix(0.80, 0.08, night);
    color *= mix(top_multiplier, 1.0, vertical);

    color *= 1.35;

    // Keep in sync with monthly.frag: light, low-saturation rose with a neutral
    // lower haze.
    float lum = dot(color, vec3(0.299, 0.587, 0.114));
    color = mix(color, vec3(lum), 0.15);
    color *= 1.15;

    float haze = smoothstep(0.30, 0.98, screen_y);
    float haze_lum = dot(color, vec3(0.299, 0.587, 0.114));
    color = mix(color, vec3(haze_lum), 0.26 * haze);
    color += vec3(0.070, 0.062, 0.060) * haze;

    float top_glow = exp(-(pow((uv.x - 0.50) / 0.42, 2.0) +
                           pow((screen_y - 0.02) / 0.34, 2.0)));
    color += vec3(0.050, 0.040, 0.036) * top_glow;

    float input_luma = dot(color, vec3(0.299, 0.587, 0.114));
    float output_luma = input_luma / (1.0 + input_luma * 0.30);
    if (input_luma > 0.0001) {
        color *= output_luma / input_luma;
    }

    return clamp(xmb_web_composite(clamp(color, 0.0, 1.0)), 0.0, 1.0);
}

// 3D captured ribbon lighting from captured_wave.frag
void evaluate_captured_ribbon(vec2 uv, float t, out vec3 ribbon_color, out float ribbon_alpha) {
    float x = uv.x * 2.0 - 1.0;
    float y = uv.y * 2.0 - 1.0;

    // Wide silk sheet: the PS3 ribbon is a broad milky band, not a specular
    // filament. The body spans roughly a fifth of the frame height and carries
    // a soft bright crest plus a fainter lower fold, which is what makes the
    // reference read as folded fabric rather than a fog band.
    float yc = 0.05 - sin(x * 1.25 + t * 0.35) * 0.10 +
               cos(x * 2.6 - t * 0.22) * 0.04;
    float dist = (y - yc);
    float half_width = 0.20 + sin(x * 1.7 + t * 0.27) * 0.06;

    float u_ribbon = clamp((dist + half_width) / (2.0 * half_width), 0.0, 1.0);
    float edge = smoothstep(0.0, 0.22, u_ribbon) * smoothstep(0.0, 0.22, 1.0 - u_ribbon);

    // Analytic surface normal for the ribbon
    float slope_x = cos(x * 1.25 + t * 0.35) * 0.10 * 1.25 -
                    sin(x * 2.6 - t * 0.22) * 0.04 * 2.6;
    float slope_y = (u_ribbon - 0.5) * 4.0;
    vec3 normal = normalize(vec3(-slope_x * 0.5, slope_y, 0.85));

    // Broad key highlight: lowering the exponent widens the crest to the
    // reference's soft sheen instead of clipping to pure white.
    float fresnel = 0.5 * pow(max(1.0 + dot(vec3(0.0, 0.0, -1.0), normal), 0.0), 3.0);
    vec3 view_direction = normalize(vec3(3.12367, -0.0166247, -0.0852542));
    vec3 key_light = normalize(vec3(0.484729, 0.382283, -0.97268));
    vec3 half_vector = normalize(key_light + view_direction);
    float specular = pow(max(dot(normal, half_vector), 0.0), 16.0);

    float silk = clamp(fresnel * 0.667 * 1.7 + specular * 0.22, 0.0, 0.80);

    // Crest band sits just above the sheet centre; the lower part of the
    // fabric stays milky but darker, as in the reference.
    float crest = exp(-pow((u_ribbon - 0.36) / 0.20, 2.0));
    float body = edge * (0.18 + 0.34 * crest + 0.12 * silk);

    // Secondary fine highlights trace the sheet's inner folds; they stay
    // subtle so the broad body reads first.
    float fine_strand = exp(-abs(dist) * 20.0) * 0.12;
    float fine_strand2 = exp(-abs(dist - 0.06 * sin(x * 4.0 + t * 0.6)) * 34.0) * 0.08;

    // Fainter lower fold, offset under the main sheet. Wider and softer than
    // the main body so it reads as another layer of fabric, not a stripe.
    float yc_low = yc + 0.30 + sin(x * 1.1 - t * 0.6) * 0.06;
    float low_width = 0.15 + sin(x * 1.9 + t * 0.4) * 0.04;
    float u_low = clamp((y - yc_low + low_width) / (2.0 * low_width), 0.0, 1.0);
    float low_edge =
        smoothstep(0.0, 0.45, u_low) * smoothstep(0.0, 0.45, 1.0 - u_low);
    float fold = low_edge * (0.04 + 0.09 * exp(-pow((u_low - 0.40) / 0.26, 2.0)));

    // Very faint upper layer peeking above the main sheet.
    float yc_up = yc - 0.20 + sin(x * 1.5 + t * 0.5 + 1.7) * 0.05;
    float up_width = 0.12 + sin(x * 2.3 - t * 0.3) * 0.03;
    float u_up = clamp((y - yc_up + up_width) / (2.0 * up_width), 0.0, 1.0);
    float up_edge =
        smoothstep(0.0, 0.45, u_up) * smoothstep(0.0, 0.45, 1.0 - u_up);
    float top_fold = up_edge * (0.03 + 0.06 * exp(-pow((u_up - 0.45) / 0.28, 2.0)));

    ribbon_alpha = clamp(body + fine_strand + fine_strand2 + fold + top_fold,
                         0.0, 0.66);

    // Desktop captured_wave.frag outputs the tint (not tint * lit); the
    // lighting terms only drive alpha. Mixing a darkened tint here produced a
    // dark band, so keep the tint and let silk/specular raise the opacity.
    vec3 tint = mix(vec3(1.0, 0.955, 0.935), u_color, 0.18);
    ribbon_color = tint;
}

void main() {
    vec2 safe_resolution = max(u_resolution, vec2(1.0));
    vec2 uv = clamp(vUV, 0.0, 1.0);
    vec3 bg_color = monthly_gradient(uv);

    vec3 ribbon_color;
    float ribbon_alpha;
    evaluate_captured_ribbon(uv, u_time, ribbon_color, ribbon_alpha);

    // Composite captured ribbon over monthly background
    vec3 color = mix(bg_color, ribbon_color, ribbon_alpha);

    // Dither
    color += (hash12(uv * safe_resolution * 0.73) - 0.5) / 255.0;
    color *= clamp(u_brightness, 0.0, 1.0);

    FragColor = vec4(clamp(color, 0.0, 1.0), 1.0);
}
