#version 300 es

/* This file is a part of the OpenXMB Nintendo Switch port.
 *
 * Simple XMB "Waves" background in the style of the PSP XMB wallpaper.
 *
 * Soft-layer variant: four broad translucent shelves, each built from the sum
 * of three long harmonics. A shelf is a smoothstep edge with an exponential
 * fade below it, so it reads as a soft gradient band rather than a drawn line.
 * The shelves overlap and drift at different speeds, which gives the gentle
 * "silk" look of the reference without any thin bright contours.
 *
 * The palette still comes from the month/day-night uniforms, so the wallpaper
 * stays in the same family as the rest of the XMB. All motion is driven by
 * u_time, which the caller accumulates from the real clock; no value here
 * depends on the frame rate. The startup rise, category pulse and reduced
 * motion are applied on the CPU as before.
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
// 0..1 startup reveal: the shelves rise from below the screen.
uniform float u_rise;
// Seconds since a category change; >= 0.62 (or negative) means no pulse.
uniform float u_pulse;
// User-tunable via config.txt: layer count 2..4 and amplitude scale.
uniform int u_layers;
uniform float u_amplitude;

out vec4 FragColor;

const float kTau = 6.28318530718;

float hash12(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

// Height field of one soft shelf at screen column x (x is in screen-height
// units, like the reference). The three harmonics never share a period, so the
// silhouette does not visibly repeat.
float wave_height(float x, float t, float phase) {
    return sin(x * 1.7 + t * 0.50 + phase) * 0.55 +
           sin(x * 2.9 - t * 0.37 + phase * 2.1) * 0.30 +
           sin(x * 5.3 + t * 0.23 + phase * 3.7) * 0.12;
}

// Soft shelf: 0 above the crest, 1 below it, with an exponential fade so the
// band melts into the base gradient instead of ending in a line.
float soft_shelf(float crest_y, float screen_y) {
    float d = crest_y - screen_y;
    return smoothstep(-0.003, 0.003, d) *
           (0.025 + 0.13 * exp(-max(d, 0.0) * 14.0));
}

void main() {
    vec2 uv = clamp(vUV, 0.0, 1.0);
    // Screen coordinate with 0 at the bottom, matching the reference shader.
    float screen_y = 1.0 - uv.y;
    float aspect = u_resolution.x / max(u_resolution.y, 1.0);
    float x = uv.x * aspect;
    float t = u_time;
    float night = clamp(u_night, 0.0, 1.0);
    float amp = clamp(u_amplitude, 0.2, 2.0);
    float rise = clamp(u_rise, 0.0, 1.0);

    // Category pulse: a short 0.62 s amplitude swell, then back. Only the
    // amplitude changes, so the phase never jumps.
    float pulse = 0.0;
    if (u_pulse >= 0.0 && u_pulse < 0.62) {
        pulse = sin(3.14159265 * clamp(u_pulse / 0.62, 0.0, 1.0));
    }
    amp *= 1.0 + 0.125 * pulse;

    // Month palette. The top/bottom uniforms are the month anchors themselves,
    // so changing Theme Month or Day/Night has an unmistakable effect instead
    // of being averaged into one dark accent. A small saturation lift keeps
    // the hue readable on the Switch's wide-gamut panel.
    vec3 top = clamp(u_top_color, 0.0, 1.0);
    vec3 bottom = clamp(u_bottom_color, 0.0, 1.0);
    float top_luma = dot(top, vec3(0.299, 0.587, 0.114));
    float bottom_luma = dot(bottom, vec3(0.299, 0.587, 0.114));
    top = clamp(mix(vec3(top_luma), top, 1.30), 0.0, 1.0);
    bottom = clamp(mix(vec3(bottom_luma), bottom, 1.30), 0.0, 1.0);
    vec3 accent = mix(bottom, top, 0.5);
    accent = mix(accent, max(u_color, vec3(0.0)), 0.06);

    float gradient = clamp(screen_y * 0.85 + uv.x * 0.15, 0.0, 1.0);
    // Day: bright saturated top, deep bottom. Night: almost black with a cool
    // blue cast; the month hue survives only as a faint tint.
    vec3 day_color = mix(bottom * 0.18 + vec3(0.008),
                         top * 0.72 + vec3(0.020), gradient);
    vec3 night_color = mix(bottom * 0.035 + vec3(0.002, 0.004, 0.012),
                           top * 0.11 + vec3(0.004, 0.008, 0.026), gradient);
    vec3 color = mix(day_color, night_color, night);

    // Slow background light spot: +-10 % of the width over 75 s.
    float spot_x = 0.5 + 0.10 * sin(kTau * t / 75.0);
    float spot = exp(-pow((uv.x - spot_x) / 0.36, 2.0)) *
                 exp(-pow((uv.y - 0.42) / 0.50, 2.0));
    color += accent * spot * mix(0.045, 0.012, night);

    // Startup: slide every shelf up from below the screen.
    float rise_offset = -(1.0 - rise) * 0.75;

    // Shelf order and speeds follow the reference. The ratios 1 : 1.4 : 1.9 :
    // 2.5 keep the parallax requested for the simple waves, at a slower base.
    const float kSpeed[4] = float[4](1.0, 1.4, 1.9, 2.5);
    const float kBreathPeriod[4] = float[4](15.0, 16.0, 18.0, 20.0);

    float shelves = 0.0;
    for (int i = 0; i < 4; ++i) {
        if (i >= u_layers) {
            break;
        }
        float f = float(i);
        float layer_time = t * 0.50 * kSpeed[i];
        float crest_y = 0.50 - f * 0.09 +
                        wave_height(x * 0.8, layer_time, f * 2.4) * 0.09 * amp;
        // Gentle vertical breathing, +-1 % of the screen height.
        crest_y += 0.01 * sin(kTau * t / kBreathPeriod[i] + 1.3 + f * 2.1);
        crest_y += rise_offset;
        shelves += soft_shelf(crest_y, screen_y);
    }

    // Add the shelves as neutral light with only a hint of the month hue. The
    // reference adds a scalar, so the bands lift every channel; tinting them
    // with the (already red) accent is what made the old version look muddy.
    // Night keeps the shelves but drops them to a soft moonlit sheen.
    vec3 shelf_tint = mix(vec3(1.0), accent * 1.15, 0.22);
    color += shelf_tint * shelves * mix(0.66, 0.24, night);
    color *= clamp(u_brightness, 0.0, 1.0);

    // Dither to avoid banding in the large smooth gradients.
    color += (hash12(uv * max(u_resolution, vec2(1.0)) * 0.73 +
                     vec2(t * 0.001, 0.0)) - 0.5) / 255.0;
    FragColor = vec4(clamp(color, 0.0, 1.0), 1.0);
}
