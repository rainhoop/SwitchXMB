#version 300 es
precision highp float;

// Overlay quad (PNG icons and, from step 4b, glyphs).
// Positions are in drawable pixels with the origin at the top-left, matching
// SDL and the row order of decoded PNG pixels.

layout(location = 0) in vec2 a_position;
layout(location = 1) in vec2 a_uv;
layout(location = 2) in vec4 a_color;

uniform vec2 u_viewport;

out vec2 vUV;
out vec4 vColor;

void main() {
    vec2 ndc = vec2(a_position.x / u_viewport.x * 2.0 - 1.0,
                    1.0 - a_position.y / u_viewport.y * 2.0);
    gl_Position = vec4(ndc, 0.0, 1.0);
    vUV = a_uv;
    vColor = a_color;
}
