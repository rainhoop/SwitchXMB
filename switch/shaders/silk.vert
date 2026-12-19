#version 300 es
// A sheer cloth in three dimensions. Every sheet is a strip: u runs along the
// screen, v across the cloth. The cross-section is a wavy line that slowly
// turns around the strip's axis, so the cloth opens, closes and folds over
// itself. Swells travel along it and gusts come and go. The cloth is seen in
// perspective: what comes closer is larger. The same surface carries the sparks
// (u_spark.x = 1), which is why they always ride on it.
precision highp float;
precision highp int;

uniform float u_time;
uniform float u_aspect;
uniform vec4 u_shape;   // centre, spread between sheets, amplitude, half width
uniform vec4 u_motion;  // twist along u, fold depth, wave frequency, folds across v
uniform vec3 u_form;    // how much the ends open, kind (see wave_look), softness
uniform vec2 u_spark;   // 1 = sparks, size in NDC
uniform vec3 u_grid;    // columns, rows, sheets

out vec3 v_normal;
out vec4 v_look;   // v, travelling light, spark alpha, spark softness (cloth: sheet)
out vec2 v_place;  // u, depth towards the viewer
out vec2 v_corner;

float centre(float x, float s) {
  float t = u_time, f = u_motion.z;
  return u_shape.x + (s - 0.5 * (u_grid.z - 1.0)) * u_shape.y +
         u_shape.z * (0.58 * sin(x * 1.45 * f - t * 0.21 + s * 2.1) +
                      0.27 * sin(x * 2.7 * f + t * 0.16 + s * 4.3) +
                      0.15 * sin(x * 4.3 * f - t * 0.27 + s * 1.2));
}

// Wind: calm and lively stretches that run along the cloth.
float gust(float u, float s) {
  return 0.62 + 0.38 * sin(u * 1.1 - u_time * 0.37 + s * 1.9) * sin(u * 0.43 + u_time * 0.11 + s);
}

// Screen x, screen y (both in half screen heights) and depth.
vec3 cloth(float u, float v, float s) {
  float t = u_time;
  if (u_form.y > 0.5 && u_form.y < 1.5) {  // a hanging curtain that folds sideways
    float a = u * 6.0 + t * 0.17 + s * 2.4, b = u * 14.0 - t * 0.23 + s * 1.1;
    float x = u * u_aspect + u_motion.y * (0.34 * sin(a) + 0.13 * sin(b)) + v * 0.07;
    float z = u_motion.y * (0.42 * cos(a) + 0.15 * cos(b));
    float tall = u_shape.w * (0.75 + 0.25 * sin(u * 2.3 + t * 0.19 + s * 3.0));
    return vec3(x, centre(u, s) + 0.06 * sin(a) + (v + 1.0) * tall, z);
  }
  float open = 1.0 + u_form.x * (u * u * (u < 0.0 ? 1.5 : 0.7)) + 0.22 * sin(u * 2.2 + t * 0.14 + s * 2.3);
  float turn = u * u_motion.x + 0.75 * sin(u * 1.5 - t * 0.17 + s * 1.3) + 0.35 * sin(t * 0.09 + s) + 0.9 + s * 0.8;
  float ripple = v * 3.14159 * u_motion.w;
  float a = u_shape.w * open * v;
  float b = u_shape.w * u_motion.y * (sin(ripple + u * 2.1 + t * 0.26 + s * 1.7) +
                                      0.38 * sin(ripple * 1.9 - u * 3.3 - t * 0.19 + s * 3.1));
  if (u_form.y > 1.5) {  // a smooth veil, seen without perspective
    float q = cos(turn), w = sin(turn);
    return vec3(u * u_aspect, centre(u, s) + a * q - b * w, a * w + b * q);
  }
  // Creases run slantwise over the cloth, strongest where the wind is.
  float wind = gust(u, s);
  b += u_shape.w * 0.115 * wind * (1.0 - 0.7 * u_form.z) *
       (sin(u * 7.3 - t * 0.83 + v * 2.6 + s * 2.0) + 0.55 * sin(u * 12.1 - t * 1.21 - v * 3.9 + s));
  float c = cos(turn), d = sin(turn);
  float swell = 0.13 * wind * sin(u * 2.6 - t * 0.52 + s * 1.4);  // towards the viewer and back
  return vec3(u * u_aspect, centre(u, s) + a * c - b * d + swell * 0.35, a * d + b * c + swell);
}

float hash(float n) { return fract(sin(n) * 43758.5453); }

// The eye stands 2.6 half screens away from the cloth.
vec2 seen(vec3 p) { return u_form.y > 1.5 ? p.xy : p.xy * (2.6 / max(2.6 - p.z, 1.2)); }

void main() {
  v_corner = vec2(0.0);
  v_place = vec2(0.0);
  if (u_spark.x > 0.5) {
    float id = float(gl_InstanceID);
    vec2 c = vec2(gl_VertexID == 1 || gl_VertexID == 3 || gl_VertexID == 5 ? 1.0 : -1.0,
                  gl_VertexID == 2 || gl_VertexID == 4 || gl_VertexID == 5 ? 1.0 : -1.0);
    float r0 = hash(id * 1.17 + 0.3), r1 = hash(id * 2.31 + 1.7), r2 = hash(id * 3.73 + 4.1);
    float depth = hash(id * 5.9 + 2.0);
    bool crowd = hash(id * 7.7 + 0.9) < 0.45;  // these gather where the cloth comes closest
    float life = fract(r0 + u_time * (0.006 + 0.012 * r1));
    float u = crowd ? -1.04 + 0.62 * life * life : life * 2.3 - 1.15;
    vec3 p = cloth(u, (r1 * 2.0 - 1.0) * 1.05, floor(r2 * u_grid.z));
    p.xy = seen(p);
    float stray = r2 * r2 * r2 - 0.12;
    p.y += (crowd ? 0.10 : 0.34) * stray + 0.02 * sin(u_time * (0.3 + r0) + id);
    float near = crowd ? 1.0 - life : 0.25;
    float size = u_spark.y * (0.35 + 0.35 * r1 + 3.4 * near * depth * depth * depth);
    gl_Position = vec4((p.x + c.x * size * u_aspect) / u_aspect, p.y + c.y * size * u_aspect, 0.0, 1.0);
    float twinkle = 0.5 + 0.5 * sin(u_time * (0.8 + 2.4 * r1) + id * 2.4);
    v_corner = c;
    v_normal = vec3(0.0, 0.0, 1.0);
    float soft = near * depth * depth;
    v_look = vec4(0.0, 0.0, (0.25 + 0.75 * twinkle * twinkle) * mix(1.0, 0.30, soft) *
                                smoothstep(0.0, 0.12, life) * smoothstep(1.0, 0.8, life) + 1e-4, soft);
    return;
  }
  int columns = int(u_grid.x);
  float u = float(gl_VertexID % columns) / (u_grid.x - 1.0) * 2.6 - 1.3;
  float v = float(gl_VertexID / columns) / (u_grid.y - 1.0) * 2.0 - 1.0;
  float s = float(gl_InstanceID);
  const float e = 0.004;
  vec3 p = cloth(u, v, s);
  v_normal = cross(cloth(u + e, v, s) - p, cloth(u, v + e, s) - p) / (e * e);
  vec2 at = seen(p);
  gl_Position = vec4(at.x / u_aspect, at.y, 0.0, 1.0);
  v_place = vec2(u, p.z);
  float light = 0.5 + 0.5 * sin(u * 2.4 - u_time * 0.31 + s * 2.2 + v * 0.8);
  if (u_form.y > 0.5 && u_form.y < 1.5) light = u;  // the curtain draws its rays along u
  v_look = vec4(v, light, 0.0, s);
}
