#version 300 es
precision highp float;

// Status-bar glass frame, ported from AuroreEngine
// shaders/image_renderer.glass.frag (commit 52c724e), frame() path.
//
// The desktop derives the covered pixel size from screen-space derivatives of
// vUV; here the size of the quad is known on the CPU and passed as u_size.
// The background sample is optional: when the render-scale/glass offscreen
// target exists the frame refracts it exactly like the desktop, otherwise a
// plain border/glow is drawn (u_has_background = 0).

uniform sampler2D u_background;
uniform vec2 u_viewport;
uniform vec2 u_size;
uniform int u_has_background;

in vec2 vUV;
in vec4 vColor;

out vec4 fragColor;

void main() {
    vec2 size = max(u_size, vec2(1.0));
    vec2 p = vUV * size;
    float radius = 4.0 * size.y / 58.0;

    float left = p.x;
    if (p.x < radius) {
        if (p.y < radius) {
            left = radius - length(p - vec2(radius));
        } else if (p.y > size.y - radius) {
            left = radius - length(p - vec2(radius, size.y - radius));
        }
    }

    float inside = min(left, min(p.y, size.y - p.y));
    float coverage = clamp(inside + 0.5, 0.0, 1.0);
    float border = 0.36 * (1.0 - smoothstep(0.5, 1.5, inside));
    float glow = 0.22 *
                 exp(-pow(max(0.0, inside - 1.0) / (2.2 * size.y / 58.0), 2.0));

    float alpha = (1.0 - (1.0 - border) * (1.0 - glow)) * vColor.a;

    if (u_has_background != 0) {
        // Same as the desktop frame(): the covered area resamples the
        // background and the border/glow is composited on top of it.
        vec3 background =
            texture(u_background, gl_FragCoord.xy / u_viewport).rgb;
        vec3 result =
            mix(background * (1.0 - 0.035 * vColor.a), vec3(1.0), alpha);
        fragColor = vec4(result, coverage);
    } else {
        // Direct-to-drawable path: there is no refraction source, so draw
        // only the border/glow over the existing pixels instead of filling
        // the frame with black.
        fragColor = vec4(vec3(1.0), alpha * coverage);
    }
}
