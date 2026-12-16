#version 300 es

/* This file is a part of the OpenXMB Nintendo Switch port.
 * Monthly background shader: clean calendar-driven theme gradient.
 * Ported from desktop shaders/monthly_background.frag with display-referred
 * dither and tone mapping.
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

// xmb-web FS_COMPOSITE steady day path.
vec3 xmb_web_composite(vec3 scene) {
    float exposure = 1.05;
    float white_level = 0.899181;
    return vec3(1.0) - exp(-max(scene, vec3(0.0)) * (exposure / white_level));
}

vec3 monthly_gradient(vec2 uv) {
    float screen_y = clamp(uv.y, 0.0, 1.0);
    if (u_span > 0.0) {
        // resolve_manual_background_gradient(): diagonal ramp
        vec2 manual_direction = vec2(-0.20791169, 0.9781476);
        float u = (dot(uv, manual_direction) - manual_direction.x) /
                  (manual_direction.y - manual_direction.x);
        float t = smoothstep(0.0, u_span, u);
        return mix(u_top_color, u_bottom_color, t);
    }

    float bottom_mix = smoothstep(0.70, 1.0, screen_y);
    vec3 color = mix(u_top_color, u_bottom_color, bottom_mix);

    // The palette carries the hue; the shader supplies the firmware-like
    // value/chroma structure.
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
    // Switch XMB 3: the reference wallpaper is a bright warm fill, not the
    // desktop's near-black top. The night branch still fades the top heavily.
    float top_multiplier = mix(0.80, 0.08, night);
    color *= mix(top_multiplier, 1.0, vertical);

    color *= 1.35;

    // PS3 reference calibration (01_settings_rail.png): the console wallpaper is
    // a light, low-saturation rose that loses chroma toward the bottom. The month
    // anchor alone is far too saturated, so lift the value and pull each channel
    // toward its luma, then add a neutral haze over the lower half.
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

void main() {
    vec2 safe_resolution = max(u_resolution, vec2(1.0));
    vec2 uv = clamp(vUV, 0.0, 1.0);
    vec3 color = monthly_gradient(uv);

    // Subtle drift and dither
    color += (hash12(uv * safe_resolution * 0.73 + vec2(u_time * 0.001, 0.0)) - 0.5) / 255.0;
    color *= clamp(u_brightness, 0.0, 1.0);
    // Apply subtle theme color influence if manual span is active
    if (u_span > 0.0) {
        color = mix(color, color * u_color, 0.15);
    }

    FragColor = vec4(clamp(color, 0.0, 1.0), 1.0);
}
