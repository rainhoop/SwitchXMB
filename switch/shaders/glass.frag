#version 300 es
// Frosted pane: the blurred picture behind it under a thin tint. The launcher
// draws the light edges itself, the way PS3 menus have them.
precision highp float;
in vec2 vUV;
in vec4 vColor;        // rgb tint, a = opacity of the whole pane
out vec4 color;
uniform sampler2D u_texture;  // blurred scene
uniform vec2 u_viewport;
uniform float u_tint;
void main() {
  vec3 c = texture(u_texture, gl_FragCoord.xy / u_viewport).rgb;
  color = vec4(mix(c, vColor.rgb, u_tint), vColor.a);
}
