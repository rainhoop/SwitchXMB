#version 300 es
precision highp float;

// Liquid-glass icon, ported from AuroreEngine shaders/image_renderer.glass.frag
// (commit 52c724e), glassIcon() path.
//
// The material texture is the prebaked RGBA image from assets/shell/normalmaps:
// R = body light, G = white gloss, B = opacity, A = silhouette coverage.
// All bevel, lighting and translucency work is baked offline, so the shader
// only recombines it with what is already on screen.
//
// The desktop version converts the sampled background to sRGB
// (linear_to_srgb) and converts the result back (srgb_to_linear) for an sRGB
// attachment; those two conversions cancel out. This port samples a plain
// RGBA8 non-sRGB FBO and writes the result directly, which is the same
// display-referred value.

uniform sampler2D u_material;
uniform sampler2D u_background;
// Drawable size (not the background texture size): gl_FragCoord is in
// framebuffer pixels, so dividing by the drawable size gives the normalized
// position inside the visible frame. The background FBO may be smaller than
// the drawable when the render scale is below 1.0, and mixing the two sizes
// shifted/scaled the refracted background (visible as a rim on the icons).
uniform vec2 u_viewport;
// Declared for parity with the desktop (icon_amb.png / texenv.png). The pinned
// AuroreEngine shader does not sample them, so the compiler drops them and the
// backend tolerates a -1 location.
uniform sampler2D u_ambient;
uniform sampler2D u_environment;

in vec2 vUV;
in vec4 vColor;

out vec4 fragColor;

void main() {
    vec4 material = texture(u_material, vUV);
    if (material.a < (1.0 / 255.0)) {
        discard;
    }

    vec2 screen = gl_FragCoord.xy / u_viewport;
    vec3 background = texture(u_background, screen).rgb;

    vec3 tint = vColor.rgb;
    float alpha = vColor.a;

    vec3 surface = material.r * tint + material.g;
    float opacity = clamp(max(material.b, max(surface.r, max(surface.g, surface.b))), 0.0, 1.0);
    float coverage = clamp(material.a * alpha, 0.0, 1.0);
    vec3 result = background * (1.0 - opacity * coverage) +
                  min(surface, vec3(opacity)) * coverage;

    fragColor = vec4(result, 1.0);
}
