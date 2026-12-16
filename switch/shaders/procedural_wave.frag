#version 300 es

/* OpenXMB Switch port — GLES 3.00 translation of desktop
 * shaders/procedural_wave.frag.
 *
 * The fragment math is unchanged. Two GLES-specific differences:
 *   - the Vulkan storage buffer becomes `u_settings[11]` + control texture;
 *   - the desktop normal uses `-dFdy(position)` to undo Vulkan's downward
 *     window Y. GLES window Y points up, so the equivalent expression is
 *     `dFdy(v_position)` (same final orientation).
 *
 * Flow-scene shading (mode_motion.x > 1.5) is not ported; the Switch port does
 * not expose the music-reactive Flow visualizer. See PORTING_NOTES.md.
 */

precision highp float;
precision highp int;

uniform vec4 u_settings[11];
uniform vec4 u_tint;
uniform vec4 u_resolution_time_gain;
uniform vec4 u_particle_tint;
uniform vec4 u_mode_motion;
uniform vec4 u_effect;
uniform vec4 u_audio;

in vec3 v_position;
in vec2 v_edge_sprite;
in float v_particle_alpha;

out vec4 FragColor;

void main() {
    if (u_mode_motion.x > 0.5) {
        float distanceSquared = dot(v_edge_sprite, v_edge_sprite);
        if (distanceSquared > 1.0) discard;
        float glow = (1.0 - distanceSquared) * (1.0 - distanceSquared);
        float a = clamp(v_particle_alpha * u_settings[9].x * glow *
                            u_resolution_time_gain.w,
                        0.0, 1.0);
        FragColor = vec4(u_particle_tint.rgb * a, a);
        return;
    }
    vec3 n = normalize(cross(dFdx(v_position), dFdy(v_position)));
    vec4 material = u_settings[7];
    float fresnel = material.w * pow(max(0.0, 1.0 - n.z), material.z);
    float soft = u_settings[8].y;
    float edge = soft > 0.0
                     ? 1.0 - smoothstep(1.0 - soft, 1.0, abs(v_edge_sprite.x))
                     : 1.0;
    float a = clamp((fresnel + u_settings[8].x) * material.x * material.y *
                        edge * u_resolution_time_gain.w,
                    0.0, 1.0);
    // A travelling highlight wraps only while fully beyond the visible ribbon.
    float center = 1.8 - mod(u_resolution_time_gain.z * 0.12, 3.6);
    float distance = v_position.x - center;
    float halo = exp(-distance * distance / 0.22) * u_effect.x;
    float core = exp(-distance * distance / 0.016) * u_effect.x;
    vec3 tint = mix(u_tint.rgb, vec3(1.0, 0.96, 0.90),
                    clamp(halo * 0.7 + core * 0.6 + u_audio.w * 0.2, 0.0, 1.0));
    a = clamp(a * (1.0 + halo * 0.6 + core * 0.7) *
                  (1.0 + u_effect.y * 0.25 + u_audio.w * 0.45),
              0.0, 0.9);
    if (u_effect.w > 0.5) a *= halo * 0.22;
    FragColor = vec4(tint * (1.0 + core * 0.5), a);
}
