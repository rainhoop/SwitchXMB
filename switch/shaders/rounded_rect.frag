#version 300 es
precision highp float;

// Signed-distance rounded rectangle with an inside border. The whole shape is
// one quad; corners and anti-aliasing are evaluated per fragment. vUV doubles
// as the full-quad texture coordinate (white texture for solid fills), so the
// same program serves both solid frames/backdrops and rounded icon masks.

in vec2 vUV;
in vec4 vColor;
in vec4 vBorderColor;
in vec4 vParams;  // half width, half height, corner radius, border width

uniform sampler2D u_texture;

out vec4 fragColor;

float rounded_box_sdf(vec2 p, vec2 half_size, float radius) {
    vec2 q = abs(p) - half_size + radius;
    return min(max(q.x, q.y), 0.0) + length(max(q, 0.0)) - radius;
}

void main() {
    float radius = clamp(vParams.z, 0.0, min(vParams.x, vParams.y));
    float border_width =
        clamp(vParams.w, 0.0, min(vParams.x, vParams.y));
    vec2 local = (vUV - vec2(0.5)) * vParams.xy * 2.0;

    float d = rounded_box_sdf(local, vParams.xy, radius);
    float aa = max(fwidth(d), 0.0001);
    float outer = 1.0 - smoothstep(-aa, aa, d);
    if (outer <= 0.0) {
        discard;
    }

    float inner = border_width > 0.0
        ? 1.0 - smoothstep(-aa, aa, d + border_width)
        : outer;
    float border_mix = border_width > 0.0
        ? clamp((outer - inner) / max(outer, 0.0001), 0.0, 1.0)
        : 0.0;

    // Without a border its colour says how much of the picture is cut off.
    vec2 cut = border_width > 0.0 ? vec2(0.0) : vBorderColor.rg;
    vec4 surface = texture(u_texture, mix(cut, 1.0 - cut, vUV)) * vColor;
    vec3 rgb = mix(surface.rgb, vBorderColor.rgb, border_mix);
    float alpha = mix(surface.a, vBorderColor.a, border_mix) * outer;
    if (alpha <= 0.0001) {
        discard;
    }
    fragColor = vec4(rgb, alpha);
}
