#version 300 es
// A model in the 3D scene of a theme.
precision highp float;
layout(location = 0) in vec3 a_position;
layout(location = 1) in vec3 a_normal;
layout(location = 2) in vec2 a_uv;
uniform mat4 u_view;   // camera and lens
uniform mat4 u_model;
uniform vec4 u_uv;     // offset, scale
out vec2 vUV;
out vec3 vNormal;
out vec3 vPlace;
void main() {
  vec4 place = u_model * vec4(a_position, 1.0);
  vPlace = place.xyz;
  vNormal = mat3(u_model) * a_normal;
  vUV = a_uv * u_uv.zw + u_uv.xy;
  gl_Position = u_view * place;
}
