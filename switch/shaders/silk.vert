#version 300 es
// A sheer cloth in three dimensions. Every sheet is a strip: u runs along the
// screen, v across the cloth. The cross-section is a wavy line that slowly
// turns around the strip's axis, so the cloth opens, closes and folds over
// itself. The fragment shader only needs the surface normal: light gathers
// where the cloth is seen edge-on. The same surface carries the sparks
// (u_spark.x = 1), which is why they always ride on it.
precision highp float;
precision highp int;

uniform float u_time;
uniform float u_aspect;
uniform vec4 u_shape;   // centre, spread between sheets, amplitude, half width
uniform vec4 u_motion;  // twist along u, fold depth, wave frequency, folds across v
uniform vec4 u_form;    // how much the ends open, kind (see wave_look), facets, softness
uniform vec3 u_spark;   // 1 = sparks, size in NDC, 1 = petals
uniform vec3 u_grid;    // columns, rows, sheets

out vec3 v_normal;
out vec4 v_look;   // v, travelling light, spark alpha, spark softness
out vec2 v_corner;

float centre(float x, float s) {
  float t = u_time, f = u_motion.z;
  return u_shape.x + (s - 0.5 * (u_grid.z - 1.0)) * u_shape.y +
         u_shape.z * (0.58 * sin(x * 1.45 * f - t * 0.21 + s * 2.1) +
                      0.27 * sin(x * 2.7 * f + t * 0.16 + s * 4.3) +
                      0.15 * sin(x * 4.3 * f - t * 0.27 + s * 1.2));
}

// Screen x, screen y (both in half screen heights) and depth.
vec3 cloth(float u, float v, float s) {
  float t = u_time;
  if (u_form.y > 1.5) return vec3(u * u_aspect, 0.0, 0.0);
  if (u_form.y > 0.5) {  // a hanging curtain that folds sideways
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
  float c = cos(turn), d = sin(turn);
  return vec3(u * u_aspect, centre(u, s) + a * c - b * d, a * d + b * c);
}

// Surface of one layer of the swell. u_motion.w sharpens the crests (dunes).
float swell(float x, float s) {
  float t = u_time, f = u_motion.z;
  float w = 0.60 * sin(x * 1.7 * f - t * (0.20 + 0.05 * s) + s * 2.3) + 0.28 * sin(x * 3.1 * f + t * 0.17 + s * 4.1) +
            0.12 * sin(x * 6.3 * f - t * 0.31 + s * 1.9);
  float ridge = abs(sin(x * 0.95 * f + s * 1.7 - t * 0.05 + 0.25 * sin(x * 1.9 + s)));
  w = mix(w, 1.0 - 2.0 * pow(ridge + 1e-4, 0.75), u_motion.w);
  return u_shape.x - s * u_shape.y + u_shape.z * (1.0 + 0.25 * s) * w;
}

// Height of the land under the grid: flat in the middle, hills at the sides.
float land(float x, float z) {
  float side = smoothstep(1.6, 6.5, abs(x));
  float h = 0.5 + 0.5 * sin(x * 1.3 + 0.6 * sin(z * 0.7)) * sin(z * 0.9 + x * 0.4);
  return side * h * 1.7;
}

float hash(float n) { return fract(sin(n) * 43758.5453); }

void main() {
  v_corner = vec2(0.0);
  if (u_spark.x > 0.5) {
    float id = float(gl_InstanceID);
    vec2 c = vec2(gl_VertexID == 1 || gl_VertexID == 3 || gl_VertexID == 5 ? 1.0 : -1.0,
                  gl_VertexID == 2 || gl_VertexID == 4 || gl_VertexID == 5 ? 1.0 : -1.0);
    float r0 = hash(id * 1.17 + 0.3), r1 = hash(id * 2.31 + 1.7), r2 = hash(id * 3.73 + 4.1);
    float depth = hash(id * 5.9 + 2.0);
    bool crowd = hash(id * 7.7 + 0.9) < 0.45;  // these gather where the cloth comes closest
    float life = fract(r0 + u_time * (0.006 + 0.012 * r1));
    float u = crowd ? -1.04 + 0.62 * life * life : life * 2.3 - 1.15;
    if (u_spark.z > 0.5) {  // petals drift down from the right and turn as they fall
      if (gl_InstanceID >= 64) {
        gl_Position = vec4(2.0, 2.0, 0.0, 1.0);
        v_normal = vec3(0.0);
        v_look = vec4(0.0);
        return;
      }
      float fall = fract(r0 + u_time * (0.016 + 0.020 * depth));
      float x = r1 * 2.9 - 0.9 - fall * 1.1 + 0.07 * sin(u_time * (0.5 + r2) + id);
      float y = 1.15 - 2.3 * fall + 0.04 * sin(u_time * 0.9 + id * 2.0);
      float turn = id + u_time * (0.4 + 0.7 * r2), flip = cos(u_time * (0.6 + r1) + id * 1.7);
      vec2 q = vec2(c.x * (0.25 + 0.75 * abs(flip)), c.y) * (0.017 + 0.040 * depth * depth);
      q = mat2(cos(turn), sin(turn), -sin(turn), cos(turn)) * q;
      gl_Position = vec4(x + q.x / u_aspect, y + q.y, 0.0, 1.0);
      v_corner = c;
      v_normal = vec3(0.0, 0.0, 0.6 + 0.4 * flip);
      v_look = vec4(0.0, 0.0, mix(0.9, 0.5, depth * depth), 2.0);
      return;
    }
    vec3 p = cloth(u, (r1 * 2.0 - 1.0) * 1.05, floor(r2 * u_grid.z));
    if (u_form.y > 2.5) p.y = u_shape.x + 0.03 + r1 * 1.1;  // stars over the plane
    else if (u_form.y > 1.5) p.y = swell(p.x, floor(r2 * u_grid.z)) + 0.04 + 0.16 * r1;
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
  float u = float(gl_VertexID % columns) / (u_grid.x - 1.0) * 2.4 - 1.2;
  float v = float(gl_VertexID / columns) / (u_grid.y - 1.0) * 2.0 - 1.0;
  float s = float(gl_InstanceID);
  if (u_form.y > 2.5) {  // a plane in perspective that comes towards the viewer
    float z = 1.0 / mix(1.0, 0.045, pow(0.5 * (v + 1.0), 0.55));
    float side = u * 1.1 * u_aspect, x = side * z;
    float go = z + u_time * 0.55;
    float y = u_shape.x + (land(x, go) * u_shape.z - u_shape.w) / z;
    gl_Position = vec4(side / u_aspect, y, 0.0, 1.0);
    v_normal = vec3(x, go, land(x, go));
    v_look = vec4(1.0 / z, 1.0, 0.0, s);
    return;
  }
  if (u_form.y > 1.5) {
    float x = u * u_aspect, top = swell(x, s);
    float y = mix(min(-1.1, top - 0.1), top, 1.0 - pow(0.5 * (1.0 - v), 1.6));
    gl_Position = vec4(u, y, 0.0, 1.0);
    v_normal = vec3((swell(x + 0.01, s) - top) / 0.01, 0.0, 1.0);
    v_look = vec4(top - y, 0.5 + 0.5 * sin(u * 2.1 - u_time * 0.23 + s * 2.2), 0.0, s);
    return;
  }
  if (u_form.z > 0.0) {  // every triangle of a coarse net is a flat piece
    vec2 cells = vec2(u_form.z, 6.0);  // 8 x 8 squares of the net each
    vec2 at = vec2((u + 1.2) / 2.4, 0.5 * (v + 1.0)) * cells;
    vec2 cell = min(floor(at + 1e-3), cells - 1.0), in_cell = at - cell;
    bool lower = in_cell.x + in_cell.y < 1.0;
    vec2 a = cell + (lower ? vec2(0.0) : vec2(1.0));
    vec2 b = cell + vec2(1.0, 0.0), c = cell + vec2(0.0, 1.0);
    vec3 pa = cloth(a.x / cells.x * 2.4 - 1.2, a.y / cells.y * 2.0 - 1.0, s);
    vec3 pb = cloth(b.x / cells.x * 2.4 - 1.2, b.y / cells.y * 2.0 - 1.0, s);
    vec3 pc = cloth(c.x / cells.x * 2.4 - 1.2, c.y / cells.y * 2.0 - 1.0, s);
    float wb = lower ? in_cell.x : 1.0 - in_cell.y, wc = lower ? in_cell.y : 1.0 - in_cell.x;
    vec3 p = pa * (1.0 - wb - wc) + pb * wb + pc * wc;
    v_normal = p;  // the fragment shader takes the slope from it
    gl_Position = vec4(p.x / u_aspect, p.y, 0.0, 1.0);
    v_look = vec4(v, 0.5 + 0.5 * sin(u * 2.4 - u_time * 0.31 + s * 2.2), 0.0, s);
    return;
  }
  const float e = 0.004;
  vec3 p = cloth(u, v, s);
  v_normal = cross(cloth(u + e, v, s) - p, cloth(u, v + e, s) - p) / (e * e);
  gl_Position = vec4(p.x / u_aspect, p.y, 0.0, 1.0);
  float light = 0.5 + 0.5 * sin(u * 2.4 - u_time * 0.31 + s * 2.2 + v * 0.8);
  if (u_form.y > 0.5) light = u;  // the curtain draws its rays along u
  v_look = vec4(v, light, 0.0, s);
}
