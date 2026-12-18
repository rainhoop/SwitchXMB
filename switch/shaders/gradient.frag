#version 300 es
// The backdrop: light comes from the lower left, the upper right stays dark,
// and broad soft clouds drift along the floor. A little noise hides the steps
// of an 8-bit gradient.
precision highp float;
in vec2 vUV;
out vec4 color;
uniform vec3 u_top;
uniform vec3 u_bottom;
uniform float u_time;
void main() {
  float x = vUV.x, y = vUV.y, t = u_time;
  float h = clamp(y * 0.92 + (0.5 - x) * 0.30 + 0.02, 0.0, 1.0);
  vec3 c = mix(u_top, u_bottom, smoothstep(0.0, 1.0, h) * 0.86);
  float floor_light = smoothstep(0.45, 1.05, y + 0.06 * sin(x * 3.0 + t * 0.06));
  float cloud = 0.5 + 0.5 * sin(x * 3.6 + 1.9 - t * 0.05 + 1.5 * sin(y * 2.6 + t * 0.04));
  c += u_bottom * floor_light * (0.06 + 0.16 * cloud) * (1.15 - 0.6 * x);
  c *= 1.0 - 0.28 * smoothstep(0.35, 1.1, x) * smoothstep(0.7, 0.0, y);
  float n = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
  color = vec4(c + (n - 0.5) / 190.0, 1.0);
}
