#version 300 es
// Light through cloth: the thinner the cloth looks from here, the more of it
// the light crosses, so folds and edges glow and flat areas stay glassy.
precision highp float;

uniform vec3 u_light;    // colour of the cloth
uniform vec4 u_material; // body, fold glow, edge line, threads
uniform float u_gain;
uniform float u_hang;

in vec3 v_turn;
in vec4 v_look;
in vec2 v_corner;
out vec4 color;

float line(float distance_px, float width) {
  float d = distance_px / width;
  return exp(-d * d);
}

void main() {
  if (v_look.z > 0.0) {  // spark
    float r = length(v_corner);
    float core = smoothstep(1.0, mix(0.25, 0.0, v_look.w), r);
    float a = core * core * v_look.z * u_gain;
    color = vec4(mix(u_light, vec3(1.0), 0.75) * a, 1.0);
    return;
  }
  float v = v_turn.z;
  float px = max(fwidth(v), 1e-5);
  float rim = (1.0 - abs(v)) / px;          // distance to the edge in pixels
  float light;
  if (u_hang > 0.0) {
    float down = 0.5 * (v + 1.0);
    light = u_material.x * exp(-down * 5.0) + u_material.y * exp(-down * 26.0) * v_look.y +
            u_material.z * line((v + 1.0) / px, 1.5);
  } else {
    float flat_part = abs(v_turn.x);
    float facing = flat_part / sqrt(flat_part * flat_part + v_turn.y * v_turn.y + 1e-6);
    float fold = pow(1.0 - facing, 3.0);
    float edge = exp(-(1.0 - abs(v)) * 7.0);
    float body = u_material.x * (0.55 + 0.45 * v_look.y);
    if (u_material.w > 0.0) {               // threads instead of a closed cloth
      float at = v * u_material.w;
      float off = abs(fract(at) - 0.5) / max(fwidth(at), 1e-5);
      body += 0.34 * line(off, 0.9) * (0.35 + 0.65 * v_look.y);
      body *= smoothstep(0.0, 0.06, 1.0 - abs(v));
    }
    light = body + u_material.y * fold * (0.35 + 0.65 * v_look.y) + body * edge * 0.9 +
            u_material.z * line(rim, 1.3) * (0.4 + 0.6 * v_look.y);
    light *= smoothstep(0.0, 1.2, rim);
  }
  light *= v_look.x * u_gain;
  // Only the brightest folds turn white.
  vec3 c = mix(u_light, vec3(1.0), clamp(light * 0.75 - 0.10, 0.0, 0.7));
  color = vec4(c * min(light, 1.0), 1.0);
}
