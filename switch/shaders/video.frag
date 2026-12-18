#version 300 es
// Decoded video: three planes of BT.709 limited-range YUV.
precision highp float;
in vec2 vUV;
in vec4 vColor;
out vec4 color;
uniform sampler2D u_y;
uniform sampler2D u_u;
uniform sampler2D u_v;
void main() {
  float y = 1.1644 * (texture(u_y, vUV).r - 0.0627);
  float u = texture(u_u, vUV).r - 0.5020;
  float v = texture(u_v, vUV).r - 0.5020;
  vec3 c = vec3(y + 1.7927 * v, y - 0.2132 * u - 0.5329 * v, y + 2.1124 * u);
  color = vec4(clamp(c, 0.0, 1.0) * vColor.rgb, vColor.a);
}
