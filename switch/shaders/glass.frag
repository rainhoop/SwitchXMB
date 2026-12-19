#version 300 es
// Liquid glass: a pane with a rounded edge that works as a lens. Its middle is
// flat and shows the slightly blurred picture behind it. Towards the edge the
// surface falls off and bends the light by Snell's law, red less than blue, so
// the picture is squeezed there. A thin rim catches light from the top left
// and, from inside, at the opposite corner.
precision highp float;
in vec2 vUV;
in vec4 vColor;        // rgb tint, a = opacity of the whole pane
out vec4 color;
uniform sampler2D u_texture;  // blurred picture behind the pane
uniform sampler2D u_sharp;    // and as it is
uniform vec2 u_viewport;
uniform vec4 u_size;   // half width, half height of the pane, width of the shadow around it, one unit of the layout
uniform vec4 u_shape;  // radius, width of the lens, thickness, how frosted
uniform float u_tint;

const float kIndex = 1.45;

vec3 behind(vec2 at, float frost) {
  vec2 uv = clamp(at / u_viewport, vec2(0.001), vec2(0.999));
  return mix(texture(u_sharp, uv).rgb, texture(u_texture, uv).rgb, frost);
}

void main() {
  vec2 p = (vUV - 0.5) * 2.0 * (u_size.xy + u_size.z);
  vec2 q = abs(p) - u_size.xy + u_shape.x;
  float d = min(max(q.x, q.y), 0.0) + length(max(q, 0.0)) - u_shape.x;
  float cover = clamp(0.5 - d, 0.0, 1.0);
  float shade = 0.0;
  if (u_size.z > 0.0) {
    float away = clamp(1.0 - max(d, 0.0) / u_size.z, 0.0, 1.0);
    shade = 0.30 * away * away * away;
  }
  if (cover <= 0.0) {
    if (shade * vColor.a < 0.003) discard;
    color = vec4(0.0, 0.0, 0.0, shade * vColor.a);
    return;
  }
  vec2 corner = max(q, 0.0);
  vec2 n = dot(corner, corner) > 0.0001 ? normalize(corner) : (q.x > q.y ? vec2(1.0, 0.0) : vec2(0.0, 1.0));
  n *= vec2(p.x < 0.0 ? -1.0 : 1.0, p.y < 0.0 ? -1.0 : 1.0);

  float t = clamp(-d / u_shape.y, 0.0, 1.0);  // 0 at the edge, 1 where the pane is flat
  float u = 1.0 - t;
  vec3 c;
  if (u > 0.0) {
    float u2 = u * u;
    float rest = max(1.0 - u2 * u2, 0.02);
    float height = sqrt(sqrt(rest));             // a squircle
    float slope = u2 * u / (height * height * height);
    float sine = slope / sqrt(1.0 + slope * slope);
    float turn = asin(sine) - asin(sine / kIndex);
    float shift = min(tan(turn) * (height * u_shape.y + u_shape.z), u_shape.y * 2.2);
    vec2 way = vec2(-n.x, n.y) * shift;          // gl_FragCoord counts from below
    float frost = u_shape.w * smoothstep(0.0, 0.8, t);
    c.r = behind(gl_FragCoord.xy + way * 0.93, frost).r;
    c.g = behind(gl_FragCoord.xy + way, frost).g;
    c.b = behind(gl_FragCoord.xy + way * 1.07, frost).b;
  } else {
    c = behind(gl_FragCoord.xy, u_shape.w);
  }
  float grey = dot(c, vec3(0.299, 0.587, 0.114));
  c = max(mix(vec3(grey), c, 1.28), 0.0);
  c = mix(c, vColor.rgb, u_tint);

  float facing = dot(n, vec2(-0.55, -0.835));
  // light gathers along the lens on the lit side, the far one is a little darker
  c += 0.16 * u * u * max(facing, 0.0);
  c *= 1.0 - 0.16 * u * u * max(-facing, 0.0);
  float rim = 1.0 - smoothstep(0.6 * u_size.w, 2.4 * u_size.w, -d);
  float spark = facing * facing;
  c = mix(c, vec3(1.0), rim * (0.22 + 0.70 * spark * (facing > 0.0 ? 1.0 : 0.7)));

  float a = cover + (1.0 - cover) * shade;
  color = vec4(c * cover / a, a * vColor.a);
}
