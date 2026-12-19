#version 300 es
// Picture times colour, as most themes of the PS3 want it; one lamp for those
// that ask for light.
precision highp float;
in vec2 vUV;
in vec3 vNormal;
in vec3 vPlace;
out vec4 color;
uniform sampler2D u_texture;
uniform vec4 u_color;
uniform float u_cut;       // 1 = the picture's own transparency counts
uniform vec4 u_lamp;       // place, w = 0: no lamp
uniform vec3 u_light;
void main() {
  vec4 c = texture(u_texture, vUV);
  c.a = mix(1.0, c.a, u_cut);
  c *= u_color;
  if (c.a < 0.004) discard;
  if (u_lamp.w > 0.5) {
    float n = max(dot(normalize(vNormal), normalize(u_lamp.xyz - vPlace)), 0.0);
    c.rgb *= min(u_light * n + 0.3, vec3(1.25));
  }
  color = c;
}
