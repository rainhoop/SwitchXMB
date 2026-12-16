#version 300 es
precision highp float;

// Separable Gaussian blur, ported from the desktop shaders/blur.comp
// (one axis per pass, clamp-to-edge sampling).
//
// The desktop accumulates in a compute shader over an R16G16B16A16 storage
// image; this GLES port evaluates the same weights in a fragment shader over
// the offscreen RGBA8 target. `u_radius` is the radius in destination pixels,
// `u_texel` is 1 / destination size, so a downsampled scratch target gets a
// proportionally larger source step through the linear filter.

uniform sampler2D u_texture;
uniform vec2 u_texel;
uniform int u_axis;
uniform int u_radius;

in vec2 vUV;

out vec4 fragColor;

void main() {
    float r = float(max(u_radius, 0));
    // Desktop: sigma = max(1, radius * 0.5).
    float sigma = max(1.0, r * 0.5);
    float two_sigma2 = 2.0 * sigma * sigma;

    vec4 acc = vec4(0.0);
    float weight_sum = 0.0;
    for (int i = -u_radius; i <= u_radius; ++i) {
        float weight = exp(-(float(i * i)) / two_sigma2);
        vec2 offset = u_axis == 0
            ? vec2(float(i) * u_texel.x, 0.0)
            : vec2(0.0, float(i) * u_texel.y);
        acc += weight * texture(u_texture, vUV + offset);
        weight_sum += weight;
    }
    fragColor = acc / max(weight_sum, 1e-6);
}
