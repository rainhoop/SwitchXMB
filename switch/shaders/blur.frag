#version 300 es
// One direction of a Gaussian blur; bilinear taps read two texels at once.
precision highp float;
in vec2 vUV;
out vec4 color;
uniform sampler2D u_texture;
uniform vec2 u_step;    // one texel along the blur direction
uniform float u_radius; // texels
void main() {
  vec2 uv = vec2(vUV.x, 1.0 - vUV.y);
  vec4 sum = texture(u_texture, uv);
  float total = 1.0;
  float sigma = max(u_radius * 0.5, 0.5);
  for (float i = 1.5; i <= u_radius; i += 2.0) {
    float w = 2.0 * exp(-0.5 * i * i / (sigma * sigma));
    sum += w * (texture(u_texture, uv + u_step * i) + texture(u_texture, uv - u_step * i));
    total += 2.0 * w;
  }
  color = sum / total;
}
