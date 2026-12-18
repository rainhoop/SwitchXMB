#version 300 es
// Translucent cloth. Every sheet is a strip: x runs along the screen, v across
// the cloth. The strip slowly turns around its own axis, so it opens wide,
// closes to an edge and folds over itself. The same surface carries the
// sparks (u_spark = 1), which is why they always ride on the cloth.
precision highp float;
precision highp int;

uniform float u_time;
uniform float u_aspect;
uniform vec4 u_shape;   // centre, spread between sheets, amplitude, half width
uniform vec4 u_motion;  // twist along x, curl, wave frequency, hang (hills)
uniform vec2 u_spark;   // 1 = sparks, size in NDC
uniform vec3 u_grid;    // columns, rows, sheets

out vec3 v_turn;   // projected width, hidden depth, v
out vec4 v_look;   // sheet strength, travelling light, spark alpha, spark softness
out vec2 v_corner;

float centre(float x, float s) {
  float t = u_time, f = u_motion.z;
  return u_shape.x + (s - 0.5 * (u_grid.z - 1.0)) * u_shape.y +
         u_shape.z * (0.52 * sin(x * 1.75 * f + t * 0.19 + s * 1.9) +
                      0.28 * sin(x * 3.1 * f - t * 0.145 + s * 4.1) +
                      0.20 * sin(x * 0.8 * f + t * 0.083 + s * 2.6));
}

// y of the cloth and the direction it has across v (screen, depth).
vec3 cloth(float x, float v, float s) {
  float t = u_time;
  if (u_motion.w > 0.0) {  // hills: a crest with the slope hanging below it
    float y = centre(x, s) - (v + 1.0) * u_motion.w;
    return vec3(y, -u_motion.w, 0.0);
  }
  float turn = x * u_motion.x + 0.55 * sin(x * 1.3 - t * 0.11 + s) + t * 0.10 + s * 1.35;
  float width = u_shape.w * (0.72 + 0.28 * sin(x * 1.5 + t * 0.13 + s * 2.3));
  float phase = v * 2.3 + x * 1.9 + t * 0.21 + s * 1.7;
  float y = centre(x, s) + width * (v * cos(turn) + u_motion.y * sin(phase));
  return vec3(y, width * (cos(turn) + u_motion.y * 2.3 * cos(phase)),
              width * (abs(sin(turn)) + 0.22));
}

float hash(float n) { return fract(sin(n) * 43758.5453); }

void main() {
  v_corner = vec2(0.0);
  if (u_spark.x > 0.5) {
    float id = float(gl_InstanceID);
    vec2 c = vec2(gl_VertexID == 1 || gl_VertexID == 3 || gl_VertexID == 5 ? 1.0 : -1.0,
                  gl_VertexID == 2 || gl_VertexID == 4 || gl_VertexID == 5 ? 1.0 : -1.0);
    float r0 = hash(id * 1.17 + 0.3), r1 = hash(id * 2.31 + 1.7), r2 = hash(id * 3.73 + 4.1);
    float x = fract(r0 + u_time * (0.004 + 0.010 * r1)) * 2.3 - 1.15;
    float v = (r1 * 2.0 - 1.0) * 1.15;
    vec3 p = cloth(x, v, floor(r2 * u_grid.z));
    float drift = (r2 * r2 - 0.25) * 0.20 + 0.03 * sin(u_time * (0.3 + r0) + id);
    float depth = hash(id * 5.9 + 2.0);
    float size = u_spark.y * (0.35 + 1.5 * depth * depth * depth);
    gl_Position = vec4(x + c.x * size, p.x + drift + c.y * size * u_aspect, 0.0, 1.0);
    float twinkle = 0.5 + 0.5 * sin(u_time * (0.7 + 2.0 * r1) + id * 2.4);
    v_corner = c;
    v_turn = vec3(0.0);
    v_look = vec4(0.0, 0.0, twinkle * twinkle * (1.0 - 0.6 * depth) *
                                smoothstep(1.15, 0.9, abs(x)), depth);
    return;
  }
  int columns = int(u_grid.x);
  float x = float(gl_VertexID % columns) / (u_grid.x - 1.0) * 2.1 - 1.05;
  float v = float(gl_VertexID / columns) / (u_grid.y - 1.0) * 2.0 - 1.0;
  float s = float(gl_InstanceID);
  vec3 p = cloth(x, v, s);
  // A steep cloth looks wider on a vertical cut than it is.
  float slope = (cloth(x + 0.01, v, s).x - p.x) * 100.0 / u_aspect;
  float square = 1.0 / sqrt(1.0 + slope * slope);
  gl_Position = vec4(x, p.x, 0.0, 1.0);
  v_turn = vec3(p.y * square, p.z, v);
  float light = 0.62 + 0.38 * sin(x * 2.1 - u_time * 0.23 + s * 2.2);
  v_look = vec4(1.0 - 0.16 * s, light, 0.0, 0.0);
}
