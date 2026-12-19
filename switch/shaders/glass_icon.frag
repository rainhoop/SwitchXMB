#version 300 es
// An icon cast in glass. Its shape is the alpha of the picture; rings of
// samples around a point tell how near the edge is and where it lies. There
// the light bends and gathers, the middle is milky and lets the waves through.
precision highp float;
in vec2 vUV;
in vec4 vColor;        // rgb colour of the glass, a = opacity
out vec4 color;
uniform sampler2D u_texture;  // blurred picture behind the icon
uniform sampler2D u_sharp;    // and as it is
uniform sampler2D u_shape;
uniform vec2 u_viewport;
uniform vec4 u_size;   // width and height of the icon, the margin around it, width of the bevel

float shape(vec2 p) {  // pixels from the top left corner of the icon
  vec2 uv = p / u_size.xy;
  vec2 inside = step(vec2(0.0), uv) * step(uv, vec2(1.0));
  return texture(u_shape, uv).a * inside.x * inside.y;
}

void main() {
  vec2 p = vUV * (u_size.xy + 2.0 * u_size.z) - u_size.z;
  float body = shape(p);
  float shadow = 0.0;
  vec2 pull = vec2(0.0);
  float near = 0.0;
  for (int i = 0; i < 8; ++i) {
    float turn = 0.7853982 * float(i) + 0.3926991;
    vec2 way = vec2(cos(turn), sin(turn));
    float one = shape(p + way * u_size.w * 0.5);
    float two = shape(p + way * u_size.w);
    pull += way * (one + two);
    near += one + two;
    shadow += shape(p - vec2(0.0, u_size.w * 0.7) + way * u_size.w * 0.9);
  }
  near = 1.0 - near / 16.0;  // 0 deep inside, about a half at a straight edge
  shadow *= 0.125 * 0.34;
  if (body < 0.004 && shadow * vColor.a < 0.004) discard;

  float steep = smoothstep(0.02, 0.5, near);
  vec2 n = -pull / max(length(pull), 0.001) * steep;  // out of the shape
  vec2 bend = vec2(-n.x, n.y) * steep * u_size.w * 4.0;
  vec2 at = gl_FragCoord.xy;
  vec2 low = vec2(0.001), high = vec2(0.999);
  vec3 c;
  c.r = texture(u_sharp, clamp((at + bend * 0.9) / u_viewport, low, high)).r;
  c.g = texture(u_sharp, clamp((at + bend) / u_viewport, low, high)).g;
  c.b = texture(u_sharp, clamp((at + bend * 1.1) / u_viewport, low, high)).b;
  c = mix(texture(u_texture, clamp(at / u_viewport, low, high)).rgb, c, 0.75 + 0.25 * steep);

  float down = clamp(p.y / u_size.y, 0.0, 1.0);
  c = mix(c * 1.12, vColor.rgb, mix(0.46, 0.20, smoothstep(0.05, 0.95, down)));
  float facing = dot(n, vec2(-0.45, -0.893));
  c += 0.34 * max(facing, 0.0) * steep;
  c *= 1.0 - 0.22 * max(-facing, 0.0);
  float rim = smoothstep(0.34, 0.56, near);
  c = mix(c, vec3(1.0), rim * (0.36 + 0.64 * max(facing, 0.0) + 0.46 * max(-facing, 0.0)));

  float a = body + (1.0 - body) * shadow;
  color = vec4(clamp(c, 0.0, 1.0) * body / a, a * vColor.a);
}
