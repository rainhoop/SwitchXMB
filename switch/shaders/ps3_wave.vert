#version 300 es

/* OpenXMB Switch port — the PS3 wave sheet, 128 x 128 vertices evaluated from
 * the 19 x 19 clip-space control points that ps3_wave.cpp simulates.
 *
 * Geometry follows the console's spline job (moyou sim/wave.cpp, MIT): every
 * vertex is a bicubic B-spline patch over a 4 x 4 block of control points,
 * 8 x 8 vertices per block. GLES evaluates it in the vertex shader with
 * gl_VertexID; the sheet itself comes from the static index buffer.
 *
 * The shading output (v_ndc/v_uv) feeds ps3_wave.frag, which stands in for the
 * console's own lines1.fp (Sony's program, not shipped).
 */

precision highp float;
precision highp int;

uniform sampler2D u_ctrl;  // 19 x 19 RGBA32F, clip space

out vec3 v_ndc;
out vec2 v_uv2;
out float v_fade;

vec4 bsB(float t) {
    float s = 1.0 - t, t2 = t * t, t3 = t2 * t;
    return vec4(s * s * s, 3.0 * t3 - 6.0 * t2 + 4.0,
                -3.0 * t3 + 3.0 * t2 + 3.0 * t + 1.0, t3) / 6.0;
}

float fadeF(float s) {
    return min(1.0, 10.0 * (0.5 - abs(0.5 - s)));
}

void main() {
    int i = gl_VertexID % 128;
    int j = gl_VertexID / 128;
    int pi = i >> 3, pj = j >> 3;
    float tu = float(i & 7) * 0.125, tv = float(j & 7) * 0.125;
    vec4 bu = bsB(tu), bv = bsB(tv);
    vec4 pos = vec4(0.0);
    for (int r = 0; r < 4; r++) {
        vec4 row = vec4(0.0);
        for (int c = 0; c < 4; c++) {
            row += bu[c] * texelFetch(u_ctrl, ivec2(pi + c, pj + r), 0);
        }
        pos += bv[r] * row;
    }
    float w = pos.w == 0.0 ? 1.0 : pos.w;
    v_ndc = pos.xyz / w;
    v_uv2 = vec2(float(i) / 127.0, float(j) / 127.0);
    v_fade = fadeF(float(i) / 127.0) * fadeF(float(j) / 127.0);
    gl_Position = pos;
}
