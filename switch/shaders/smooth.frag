#version 300 es
// Smooths the stair steps that MSAA leaves on long, nearly flat wave edges.
// The idea is that of FXAA (Timothy Lottes): find the edge a pixel sits on,
// walk along it to both ends and shift the sample towards the other side by
// how far away the nearer end is. Only the waves go through this pass.
precision highp float;
in vec2 vUV;
out vec4 color;
uniform sampler2D u_texture;
uniform vec2 u_step;  // size of one texel

float luma(vec2 uv) { return dot(textureLod(u_texture, uv, 0.0).rgb, vec3(0.299, 0.587, 0.114)); }

void main() {
  vec2 uv = vec2(vUV.x, 1.0 - vUV.y);
  vec4 here = textureLod(u_texture, uv, 0.0);
  float m = dot(here.rgb, vec3(0.299, 0.587, 0.114));
  float n = luma(uv + vec2(0.0, u_step.y)), s = luma(uv - vec2(0.0, u_step.y));
  float e = luma(uv + vec2(u_step.x, 0.0)), w = luma(uv - vec2(u_step.x, 0.0));
  float low = min(m, min(min(n, s), min(e, w)));
  float high = max(m, max(max(n, s), max(e, w)));
  float range = high - low;
  color = here;
  if (range < max(0.012, high * 0.045)) return;

  float ne = luma(uv + u_step), sw = luma(uv - u_step);
  float nw = luma(uv + vec2(-u_step.x, u_step.y)), se = luma(uv + vec2(u_step.x, -u_step.y));
  float flat_edge = abs(nw + sw - 2.0 * w) + 2.0 * abs(n + s - 2.0 * m) + abs(ne + se - 2.0 * e);
  float tall_edge = abs(nw + ne - 2.0 * n) + 2.0 * abs(w + e - 2.0 * m) + abs(sw + se - 2.0 * s);
  bool flat_one = flat_edge >= tall_edge;

  float a = flat_one ? s : w, b = flat_one ? n : e;
  float down = abs(a - m), up = abs(b - m);
  float side = flat_one ? u_step.y : u_step.x;
  if (down >= up) side = -side;
  float middle = 0.5 * (m + (down >= up ? a : b));
  float gradient = 0.25 * max(down, up);

  vec2 at = uv + (flat_one ? vec2(0.0, side * 0.5) : vec2(side * 0.5, 0.0));
  vec2 along = flat_one ? vec2(u_step.x, 0.0) : vec2(0.0, u_step.y);
  vec2 left = at, right = at;
  float end_left = 0.0, end_right = 0.0;
  bool done_left = false, done_right = false;
  float stride = 1.0;
  for (int i = 0; i < 9; ++i) {
    if (!done_left) {
      left -= along * stride;
      end_left = luma(left) - middle;
      done_left = abs(end_left) >= gradient;
    }
    if (!done_right) {
      right += along * stride;
      end_right = luma(right) - middle;
      done_right = abs(end_right) >= gradient;
    }
    if (done_left && done_right) break;
    if (i > 2) stride = i > 5 ? 4.0 : 2.0;
  }
  float to_left = flat_one ? at.x - left.x : at.y - left.y;
  float to_right = flat_one ? right.x - at.x : right.y - at.y;
  bool nearer_left = to_left < to_right;
  // Only the end where the edge steps away from this pixel moves it.
  bool steps = ((nearer_left ? end_left : end_right) < 0.0) != (m - middle < 0.0);
  float shift = steps ? 0.5 - min(to_left, to_right) / (to_left + to_right) : 0.0;

  // Thin bright folds: blend by how much the pixel stands out of its surroundings.
  float mean = (2.0 * (n + s + e + w) + ne + nw + se + sw) / 12.0;
  float alone = smoothstep(0.0, 1.0, clamp(abs(mean - m) / range, 0.0, 1.0));
  shift = max(shift, alone * alone * 0.6);
  color = textureLod(u_texture, uv + (flat_one ? vec2(0.0, side * shift) : vec2(side * shift, 0.0)), 0.0);
}
