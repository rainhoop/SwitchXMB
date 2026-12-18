#version 300 es
// Light through sheer cloth. A ray crosses more of the cloth the flatter it
// meets it, so the path length is 1 / |n.z|: open cloth is almost invisible
// and folds gather into bright soft lines.
precision highp float;

uniform vec3 u_light;    // colour of the cloth
uniform vec4 u_material; // density, strength, hem, threads
uniform float u_gain;
uniform highp float u_time;
uniform vec3 u_form;     // flare, kind, softness

in vec3 v_normal;
in vec4 v_look;
in vec2 v_corner;
out vec4 color;

void main() {
  if (v_look.z > 0.0) {  // spark: a sharp point, or a soft disc when it is near
    float r = length(v_corner);
    float point = smoothstep(1.0, 0.0, r);
    float disc = smoothstep(1.0, 0.78, r);
    float a = mix(point * point, disc, smoothstep(0.1, 0.5, v_look.w)) * v_look.z * u_gain;
    color = vec4(mix(u_light, vec3(1.0), 0.72) * a, 1.0);
    return;
  }
  float v = v_look.x;
  vec3 n = v_normal;
  n /= max(length(n), 1e-9);
  float facing = abs(n.z);
  float path = 1.0 / max(facing, 0.045);
  path = mix(path, min(path, 2.2), u_form.z);  // soft cloth has no bright folds
  float density = u_material.x;
  float light;
  if (u_form.y > 0.5) {  // curtain: bright hem, rays fading upwards
    float up = 0.5 * (v + 1.0);
    float u = v_look.y;
    float rays = 0.62 + 0.22 * sin(u * 61.0 + 2.0 * sin(u * 9.0 + u_time * 0.21)) +
                 0.16 * sin(u * 143.0 - u_time * 0.5);
    light = (1.0 - exp(-density * min(path, 7.0))) * mix(1.0, rays, smoothstep(0.0, 0.25, up)) *
            exp(-up * 2.6) * smoothstep(0.0, 0.05, up) * smoothstep(1.0, 0.6, up);
    light *= 0.65 + 0.35 * sin(u * 3.1 - u_time * 0.27 + v_look.w * 2.0);
    color = vec4(mix(u_light, u_light.brg, 0.45 * up) * min(light * u_material.y * u_gain, 1.0), 1.0);
    return;
  } else {
    float hem = 1.0 - abs(v);
    float px = max(fwidth(v), 1e-5);
    if (u_material.w > 0.0) {  // threads instead of a closed cloth
      float at = v * u_material.w;
      float off = abs(fract(at) - 0.5) / max(fwidth(at), 1e-5);
      density = density * 0.25 + density * 5.0 * exp(-off * off * 1.4);
    }
    // The hem is a little thicker, like a seam, and never a drawn line.
    density *= 1.0 + u_material.z * exp(-hem * 16.0);
    light = (1.0 - exp(-density * path)) * smoothstep(0.0, 1.5, hem / px) * smoothstep(0.0, 0.05 + 0.95 * u_form.z, hem + 0.012);
  }
  light *= u_material.y * (0.55 + 0.45 * v_look.y) * u_gain / (1.0 + 0.25 * v_look.w);
  // Only the brightest folds turn white.
  vec3 c = mix(u_light, vec3(1.0), smoothstep(0.35, 1.0, light) * 0.65);
  color = vec4(c * min(light, 1.0), 1.0);
}
