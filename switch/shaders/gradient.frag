#version 300 es
// The backdrop: a lit floor rising into a darker sky, plus one broad soft
// light. A little noise hides the steps of an 8-bit gradient.
precision highp float;
in vec2 vUV;
out vec4 color;
uniform vec3 u_top;
uniform vec3 u_bottom;
uniform float u_time;
void main() {
  float tilt = (vUV.x - 0.5) * 0.14 * sin(u_time * 0.05);
  float h = clamp(vUV.y + tilt, 0.0, 1.0);
  vec3 c = mix(u_top, u_bottom, h * h * (2.2 - 1.2 * h));
  vec2 p = (vUV - vec2(0.30 + 0.08 * sin(u_time * 0.07), 1.12)) * vec2(0.9, 1.0);
  c += u_bottom * 0.30 * exp(-dot(p, p) * 3.2);
  float n = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
  color = vec4(c + (n - 0.5) / 190.0, 1.0);
}
