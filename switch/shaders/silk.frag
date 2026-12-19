#version 300 es
// Sheer cloth lit from above. Two things make it: the light that passes
// through (a ray crosses more cloth the flatter it meets it, 1 / |n.z|, so
// folds gather into soft lines) and the light that falls on it, which gives
// every fold a lit and a shaded side and a gloss that slides with the motion.
// Output is premultiplied: the alpha takes some of the background away, so the
// shaded sides are really darker than what is behind them.
precision highp float;

uniform vec3 u_light;    // colour of the cloth
uniform vec4 u_material; // density, strength, hem, threads
uniform float u_gain;
uniform highp float u_time;
uniform vec3 u_form;     // flare, kind, softness

in vec3 v_normal;
in vec4 v_look;
in vec2 v_corner;
in vec2 v_place;
out vec4 color;

void main() {
  if (v_look.z > 0.0) {  // spark: a sharp point, or a soft disc when it is near
    float r = length(v_corner);
    float point = smoothstep(1.0, 0.0, r);
    float disc = smoothstep(1.0, 0.78, r);
    float a = mix(point * point, disc, smoothstep(0.1, 0.5, v_look.w)) * v_look.z * u_gain;
    color = vec4(mix(u_light, vec3(1.0), 0.72) * a, a);
    return;
  }
  float v = v_look.x;
  vec3 n = v_normal;
  n /= max(length(n), 1e-9);
  float back = n.z < 0.0 ? 1.0 : 0.0;
  if (back > 0.5) n = -n;
  float facing = n.z;
  float path = 1.0 / max(facing, 0.045);
  path = mix(path, min(path, 2.2), u_form.z);  // soft cloth has no bright folds
  float density = u_material.x;
  float near = clamp(0.5 + 1.1 * v_place.y, 0.0, 1.0);

  // The light wanders a little, so a still fold does not stay the same.
  vec3 sun = normalize(vec3(-0.42 + 0.22 * sin(u_time * 0.13), 0.74, 0.50 + 0.12 * sin(u_time * 0.17)));
  // Seen edge-on, sheer cloth shows both its sides at once: no jump where a
  // fold turns over.
  float side = smoothstep(0.0, 0.42, facing);
  float lit = mix(0.35 * abs(dot(n, sun)), dot(n, sun), side);
  float wrap = clamp(0.5 + 0.5 * lit, 0.0, 1.0);
  wrap *= wrap;
  float gloss = max(dot(n, normalize(sun + vec3(0.0, 0.0, 1.0))), 0.0) * mix(0.8, 1.0, side);
  float g4 = gloss * gloss; g4 *= g4;
  float g16 = g4 * g4; g16 *= g16;
  float g64 = g16 * g16; g64 *= g64;

  if (u_form.y > 1.5) {  // veil: only the light that passes through
    float rim = 1.0 - abs(v);
    float a = 1.0 - exp(-density * (1.0 + u_material.z * exp(-rim * 16.0)) * path);
    a *= smoothstep(0.0, 1.5, rim / max(fwidth(v), 1e-5)) * smoothstep(0.0, 0.05 + 0.95 * u_form.z, rim + 0.012);
    a *= u_material.y * (0.55 + 0.45 * v_look.y) * u_gain / (1.0 + 0.25 * v_look.w);
    color = vec4(mix(u_light, vec3(1.0), smoothstep(0.35, 1.0, a) * 0.65) * min(a, 1.0), 1.0);
    return;
  }
  if (u_form.y > 0.5) {  // curtain: bright hem, rays fading upwards
    float up = 0.5 * (v + 1.0);
    float u = v_look.y;
    float rays = 0.62 + 0.22 * sin(u * 61.0 + 2.0 * sin(u * 9.0 + u_time * 0.21)) +
                 0.16 * sin(u * 143.0 - u_time * 0.5);
    float light = (1.0 - exp(-density * min(path, 7.0))) * mix(1.0, rays, smoothstep(0.0, 0.25, up)) *
                  exp(-up * 2.6) * smoothstep(0.0, 0.05, up) * smoothstep(1.0, 0.6, up);
    // Its folds: one side of each is in the light, the near ones are brighter.
    light *= (0.45 + 0.95 * smoothstep(-0.9, 0.9, n.x * (back > 0.5 ? -1.0 : 1.0))) * (0.60 + 0.65 * near);
    light *= 0.65 + 0.35 * sin(u * 3.1 - u_time * 0.27 + v_look.w * 2.0);
    float a = min(light * u_material.y * u_gain, 1.0);
    color = vec4(mix(u_light, u_light.brg, 0.45 * up) * a, 0.75 * a);
    return;
  }
  float hem = 1.0 - abs(v);
  float px = max(fwidth(v), 1e-5);
  float lines = 1.0;
  if (u_material.w > 0.0) {  // threads instead of a closed cloth
    float at = v * u_material.w;
    float off = abs(fract(at) - 0.5) / max(fwidth(at), 1e-5);
    lines = exp(-off * off * 1.4);
    density = density * 0.25 + density * 5.0 * lines;
    lines = 0.15 + 0.85 * lines;
  }
  // The hem is a little thicker, like a seam, and never a drawn line.
  density *= 1.0 + u_material.z * exp(-hem * 16.0);
  float edge = smoothstep(0.0, 1.5, hem / px) * smoothstep(0.0, 0.05 + 0.95 * u_form.z, hem + 0.012);
  float through = 1.0 - exp(-density * path);
  float travelling = 0.62 + 0.38 * v_look.y;
  float strength = u_material.y * u_gain * (0.72 + 0.45 * near) / (1.0 + 0.22 * v_look.w);

  float body = through * (0.46 + 1.55 * wrap) * (1.0 - 0.18 * back * side);
  float shine = (0.24 * g16 + 0.42 * g64) * (1.0 - 0.75 * u_form.z) * lines * (1.0 - 0.45 * back * side);
  float light = (body * travelling + shine * (0.35 + 0.65 * v_look.y)) * strength * edge;
  light = 1.0 - exp(-1.12 * light);  // bright folds keep their shape instead of burning out
  // How much of the background the cloth hides: more where it is turned away.
  float shade = edge * lines * min(u_gain, 1.0) * (0.02 + 0.25 * (1.0 - wrap)) *
                (0.35 + 0.65 * min(through * 2.2, 1.0)) * (1.0 - 0.8 * u_form.z);
  vec3 c = mix(u_light, vec3(1.0), smoothstep(0.30, 0.95, light) * 0.60);
  color = vec4(c * light, min(max(light * 0.85, 0.0) + shade * (1.0 - light), 1.0));
}
