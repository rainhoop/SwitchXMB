#version 300 es

/* OpenXMB Switch port — GLES 3.00 translation of desktop
 * shaders/procedural_wave.vert (the Original-mode ribbon + sparkles).
 *
 * Differences from the Vulkan source, by design:
 *   - GLSL std430 storage buffer -> vec4[11] uniforms + a 28 x 64 R32F
 *     control-point texture sampled with texelFetch;
 *   - push constants       -> plain uniform vec4s;
 *   - gl_VertexIndex       -> gl_VertexID;
 *   - gl_InstanceIndex     -> gl_InstanceID;
 *   - Vulkan NDC has +Y down; GLES has +Y up, so the desktop
 *     `gl_Position = vec4(position.x, -position.y, ...)` becomes
 *     `gl_Position = vec4(position.x, position.y, ...)`.
 * The math, constants and control layout are unchanged.
 *
 * Flow-scene branches (mode_motion.x > 1.5, effect.z > 0.5) are not present:
 * the Switch port does not expose the music-reactive Flow visualizer yet. See
 * PORTING_NOTES.md.
 */

precision highp float;
precision highp int;

uniform vec4 u_settings[11];
uniform sampler2D u_control;

uniform vec4 u_tint;
uniform vec4 u_resolution_time_gain;
uniform vec4 u_particle_tint;
uniform vec4 u_mode_motion;
uniform vec4 u_effect;
uniform vec4 u_audio;

out vec3 v_position;
out vec2 v_edge_sprite;
out float v_particle_alpha;

const int ROWS = 64;
const int POINTS = 28;

float control_at(int row, int point) {
    return texelFetch(u_control, ivec2(point, row), 0).r;
}

float spline(int row, float u) {
    float s = clamp(u, 0.0, 1.0) * 25.0;
    int i = min(int(s), 24);
    float t = min(s - float(i), 1.0), t2 = t * t, t3 = t2 * t;
    return ((1.0 - 3.0 * t + 3.0 * t2 - t3) * control_at(row, i) +
            (4.0 - 6.0 * t2 + 3.0 * t3) * control_at(row, i + 1) +
            (1.0 + 3.0 * t + 3.0 * t2 - 3.0 * t3) * control_at(row, i + 2) +
            t3 * control_at(row, i + 3)) /
        6.0;
}

float displacement(vec2 uv) {
    float row = clamp(uv.y, 0.0, 1.0) * float(ROWS - 1);
    int i = min(int(row), ROWS - 1);
    return mix(spline(i, uv.x), spline(min(i + 1, ROWS - 1), uv.x), fract(row));
}

vec3 wavePosition(vec2 a) {
    vec4 s0 = u_settings[0], s1 = u_settings[1], s2 = u_settings[2];
    vec4 s3 = u_settings[3], s4 = u_settings[4], s5 = u_settings[5],
         s6 = u_settings[6];
    float time = u_settings[8].z;
    vec2 uv = (a + 1.0) * 0.5;
    vec3 p = vec3(a.x, displacement(uv), a.y);
    p.y += sin(p.x * s3.x + s5.x + time * s0.x) * s3.w;
    p.z += cos(p.z * s4.z + s5.z + time * s0.x) * s4.w;
    float base = cos(p.x * s6.w - time * 0.5 * s1.w) * s2.x + s2.y;
    base *= 1.0 - s0.z;
    base += s0.y * sin(p.x * s0.w + time * s0.x * s1.w * 0.25);
    float perturbation = s1.y * s1.z *
        (sin((p.x * s0.w * 6.0 + p.z * 0.5) * s1.x * 0.01 +
             time * s0.x * s1.w * 0.7) * 0.5 +
         sin((p.x * s0.w * 10.0 - p.z * 0.8) * s1.x * 0.005 -
             time * s0.x * s1.w * 0.35) * 0.25);
    p.y -= s2.w * tanh((base + perturbation) * s2.z / s2.w);
    p.z -= displacement(vec2(fract(uv.x - time * s0.x * 0.04 * s1.w),
                             uv.y)) * s5.w;
    p.y = p.y * s6.z + s6.x + p.x * s6.y;
    p.y += (u_audio.x * 0.012 + u_audio.w * 0.028) *
           sin(p.x * 3.0 + time * 0.8);
    return p;
}

// Integer hashing keeps the cloud identical across runs and GPU vendors.
float seed(uint n) {
    n ^= n >> 16;
    n *= 0x7feb352du;
    n ^= n >> 15;
    n *= 0x846ca68bu;
    n ^= n >> 16;
    return float(n & 0x00ffffffu) / 16777216.0;
}

void main() {
    v_particle_alpha = 0.0;
    if (u_mode_motion.x < 0.5) {
        vec2 a = vec2(float(gl_VertexID % 100), float(gl_VertexID / 100)) /
                 99.0 * 2.0 - 1.0;
        v_position = wavePosition(a);
        if (u_effect.w > 0.5) {
            float center = wavePosition(vec2(a.x, 0)).y;
            v_position.y = center + (v_position.y - center) * 1.65;
        }
        v_edge_sprite = vec2(a.y, 0);
        // GLES NDC is +Y up (desktop Vulkan is +Y down and negates here).
        gl_Position = vec4(v_position.x, v_position.y, 0, 1);
        return;
    }

    uint id = uint(gl_InstanceID);
    vec3 r = vec3(seed(id * 3u + 1337u), seed(id * 3u + 1338u),
                  pow(seed(id * 3u + 1339u), 8.0) + 0.1);
    float time = u_resolution_time_gain.z * u_settings[9].w;
    float ratio = clamp(u_resolution_time_gain.x / u_resolution_time_gain.y,
                        1.0, 2.0) * 0.375;
    float x = fract(time * (r.x - 0.5) / 15.0 + r.y * 50.0) * 2.0 - 1.0;
    float y = sin(time * (r.y + 1.5) / 4.0 + r.x * 100.0) /
              ((6.0 - r.x * 4.0 * r.y) / ratio);
    float op = mix(sin(time * (r.x + 0.5) * 12.0 + r.y * 10.0),
                   sin(time * (r.y + 1.5) * 6.0 + r.x * 4.0),
                   y * 0.5 + 0.5) * r.x + r.y;
    v_particle_alpha = op * op * (1.0 - fract(r.x + time * 0.00285));
    vec2 motion = u_mode_motion.yz * (0.6 + r.z * 0.8);
    x = fract((x + motion.x + 1.0) * 0.5) * 2.0 - 1.0;
    float center = u_mode_motion.w > 0.5 ? wavePosition(vec2(x, 0)).y : 0.0;
    y = center + y * u_settings[10].y + u_settings[10].x + motion.y;
    const vec2 corners[6] = vec2[6](vec2(-1, -1), vec2(1, -1), vec2(-1, 1),
                                    vec2(-1, 1), vec2(1, -1), vec2(1, 1));
    vec2 c = corners[gl_VertexID];
    float pixels = max(0.0, r.z * u_settings[9].z + u_settings[9].y);
    // A native quad replaces gl_PointSize, exactly like the desktop shader.
    // The +Y sign matches the GLES NDC convention (see the grid branch).
    gl_Position = vec4(vec2(x, y) + c * pixels / u_resolution_time_gain.xy,
                       0, 1);
    v_position = vec3(0);
    v_edge_sprite = c;
}
