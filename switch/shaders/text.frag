#version 300 es
precision highp float;

// Glyph quad from the R8 coverage atlas. The red channel is the FreeType
// anti-aliased coverage; the vertex colour supplies tint and opacity.

in vec2 vUV;
in vec4 vColor;

uniform sampler2D u_texture;

out vec4 fragColor;

void main() {
    float coverage = texture(u_texture, vUV).r;
    fragColor = vec4(vColor.rgb, vColor.a * coverage);
}
