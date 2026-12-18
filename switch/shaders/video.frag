#version 300 es
// Decoded video: three planes of BT.709 limited-range YUV. The picture fills
// the box (the longer side is cut) and may have round corners.
precision highp float;
in vec2 vUV;
in vec4 vColor;
out vec4 color;
uniform sampler2D u_y;
uniform sampler2D u_u;
uniform sampler2D u_v;
uniform vec2 u_part;  // visible share of the picture
uniform vec3 u_box;   // size in pixels, corner radius
void main() {
  vec2 at = (vUV - 0.5) * u_part + 0.5;
  float y = 1.1644 * (texture(u_y, at).r - 0.0627);
  float u = texture(u_u, at).r - 0.5020;
  float v = texture(u_v, at).r - 0.5020;
  vec3 c = vec3(y + 1.7927 * v, y - 0.2132 * u - 0.5329 * v, y + 2.1124 * u);
  vec2 q = abs(vUV - 0.5) * u_box.xy - u_box.xy * 0.5 + u_box.z;
  float d = min(max(q.x, q.y), 0.0) + length(max(q, 0.0)) - u_box.z;
  float cover = u_box.z > 0.0 ? clamp(0.5 - d, 0.0, 1.0) : 1.0;
  color = vec4(clamp(c, 0.0, 1.0) * vColor.rgb, vColor.a * cover);
}
