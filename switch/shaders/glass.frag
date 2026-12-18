#version 300 es
// Frosted glass. The blurred picture behind the pane is bent near the rim, as
// a thick edge would, then tinted and lit from above.
precision highp float;
in vec2 vUV;
in vec4 vColor;        // rgb tint, a = opacity of the whole pane
out vec4 color;
uniform sampler2D u_texture;  // blurred scene
uniform vec2 u_viewport;
uniform vec4 u_pane;    // size in pixels, corner radius, bevel in pixels
uniform vec2 u_glass;   // tint strength, rim light
float sdf(vec2 p) {
  vec2 q = abs(p) - u_pane.xy * 0.5 + u_pane.z;
  return min(max(q.x, q.y), 0.0) + length(max(q, 0.0)) - u_pane.z;
}
void main() {
  vec2 p = (vUV - 0.5) * u_pane.xy;
  float d = sdf(p);
  float cover = clamp(0.5 - d, 0.0, 1.0);
  if (cover <= 0.0) discard;
  vec2 n = vec2(sdf(p + vec2(1.0, 0.0)) - sdf(p - vec2(1.0, 0.0)),
                sdf(p + vec2(0.0, 1.0)) - sdf(p - vec2(0.0, 1.0)));
  n /= max(length(n), 1e-4);
  float rim = clamp(1.0 + d / u_pane.w, 0.0, 1.0);
  vec2 bend = -n * rim * rim * u_pane.w * 1.5;
  vec2 at = vec2(gl_FragCoord.x + bend.x, gl_FragCoord.y - bend.y) / u_viewport;
  vec3 c = texture(u_texture, clamp(at, 0.0, 1.0)).rgb;
  c = mix(c, vColor.rgb, u_glass.x);
  c += 0.05 * (1.0 - vUV.y);
  float up = 0.5 - 0.5 * n.y;                    // 1 on the top edge
  float hair = clamp(1.6 + d, 0.0, 1.0);         // the last pixel and a half
  c += u_glass.y * (hair * (0.12 + 0.50 * up) + 0.10 * rim * rim * up);
  color = vec4(c, cover * vColor.a);
}
