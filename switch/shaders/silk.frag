#version 300 es
// Light through sheer cloth. A ray crosses more of the cloth the flatter it
// meets it, so the path length is 1 / |n.z|: open cloth is almost invisible
// and folds gather into bright soft lines.
precision highp float;

uniform vec3 u_light;    // colour of the cloth
uniform vec4 u_material; // density, strength, hem, threads
uniform float u_gain;
uniform highp float u_time;
uniform vec4 u_form;     // flare, kind, facets, softness

in vec3 v_normal;
in vec4 v_look;
in vec2 v_corner;
out vec4 color;

void main() {
  if (v_look.z > 0.0 && v_look.w > 1.5) {  // petal: a drop with a notch at its wide end
    vec2 q = v_corner;
    float wide = 0.62 * sqrt(max(0.0, 1.0 - q.y * q.y)) * (0.80 + 0.35 * q.y);
    float edge = min(wide - abs(q.x), length(q - vec2(0.0, 1.02)) - 0.24);
    float a = smoothstep(0.0, 0.10, edge) * v_look.z * u_gain * (0.75 + 0.25 * q.y);
    color = vec4(mix(u_light, vec3(1.0), 0.45) * a * v_normal.z, 1.0);
    return;
  }
  if (v_look.z > 0.0) {  // spark: a sharp point, or a soft disc when it is near
    float r = length(v_corner);
    float point = smoothstep(1.0, 0.0, r);
    float disc = smoothstep(1.0, 0.78, r);
    float a = mix(point * point, disc, smoothstep(0.1, 0.5, v_look.w)) * v_look.z * u_gain;
    color = vec4(mix(u_light, vec3(1.0), 0.72) * a, 1.0);
    return;
  }
  if (u_form.y > 2.5) {  // the grid: lines at whole numbers, fainter far away
    vec2 at = v_normal.xy, w = max(fwidth(at), vec2(1e-5));
    vec2 off = abs(fract(at - 0.5) - 0.5) / w;
    vec2 seen = 1.0 - smoothstep(vec2(0.15), vec2(0.55), w);
    vec2 core = exp(-off * off * 0.8) * seen, halo = exp(-off * 0.32) * 0.22 * seen;
    float near = v_look.x;
    float a = (max(core.x, core.y) + max(halo.x, halo.y)) * smoothstep(0.045, 0.22, near) * u_material.y;
    a += u_material.x * (0.4 + v_normal.z) * smoothstep(0.0, 0.3, near);
    vec3 c = mix(u_light, vec3(1.0), 0.45 * max(core.x, core.y) * near);
    color = vec4(c * min(a * u_gain, 1.0), 1.0);
    return;
  }
  if (u_form.y > 1.5) {  // swell: a bright crest, light sinking below it
    float d = v_look.x, slope = v_normal.x;
    float px = max(fwidth(d), 1e-5);
    float crest = exp(-d * mix(70.0, 34.0, u_form.w)) * (0.35 + 0.65 * v_look.y);
    float body = u_material.x * exp(-d * u_material.z) * (0.62 + 0.38 * clamp(slope * 2.2, -1.0, 1.0));
    float a = crest * 0.75 + body;
    if (u_material.w > 0.0) {  // fine lines follow the surface downwards
      float at = d * u_material.w + 0.35 * sin(d * 9.0 + v_look.y * 4.0 - u_time * 0.2);
      float off = abs(fract(at) - 0.5) / max(fwidth(at), 1e-5);
      a += 0.30 * exp(-off * off * 0.9) * exp(-d * 4.2) * v_look.y;
    }
    a *= smoothstep(0.0, 1.5, d / px) * u_material.y * u_gain;
    color = vec4(mix(u_light, vec3(1.0), smoothstep(0.5, 1.1, a) * 0.6) * min(a, 1.0), 1.0);
    return;
  }
  float v = v_look.x;
  vec3 n = v_normal;
  if (u_form.z > 0.0) n = cross(dFdx(v_normal), dFdy(v_normal));
  n /= max(length(n), 1e-9);
  float facing = abs(n.z);
  float path = 1.0 / max(facing, 0.045);
  path = mix(path, min(path, 2.2), u_form.w);  // soft cloth has no bright folds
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
    light = (1.0 - exp(-density * path)) * smoothstep(0.0, 1.5, hem / px) * smoothstep(0.0, 0.05 + 0.95 * u_form.w, hem + 0.012);
    if (u_form.z > 0.0) {  // flat pieces catch the light one by one
      light *= 0.22 + 1.5 * pow(0.5 + 0.5 * sin(dot(n * sign(n.z + 1e-6), vec3(5.3, 8.1, 3.7))), 1.6);
    }
  }
  light *= u_material.y * (0.55 + 0.45 * v_look.y) * u_gain / (1.0 + 0.25 * v_look.w);
  // Only the brightest folds turn white.
  vec3 c = mix(u_light, vec3(1.0), smoothstep(0.35, 1.0, light) * 0.65);
  color = vec4(c * min(light, 1.0), 1.0);
}
