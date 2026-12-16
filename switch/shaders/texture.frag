#version 300 es
precision highp float;

// RGBA8 image with straight (non-premultiplied) alpha, tinted by the vertex
// colour. Used for the PNG icon quads in step 4a.

in vec2 vUV;
in vec4 vColor;

uniform sampler2D u_texture;

out vec4 fragColor;

void main() {
    fragColor = texture(u_texture, vUV) * vColor;
}
