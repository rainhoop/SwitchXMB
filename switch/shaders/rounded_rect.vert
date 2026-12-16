#version 300 es
precision highp float;

// Rounded rectangle / border quad. One quad covers the whole shape; the
// fragment shader evaluates the signed distance field, so no corner geometry
// is generated here.
//
// Positions are in drawable pixels with the origin at the top-left, matching
// quad.vert and the rest of the Switch overlay.

layout(location = 0) in vec2 a_position;
layout(location = 1) in vec2 a_uv;
layout(location = 2) in vec4 a_color;
layout(location = 3) in vec4 a_border_color;
layout(location = 4) in vec4 a_params;  // half width, half height, radius, border width

uniform vec2 u_viewport;

out vec2 vUV;
out vec4 vColor;
out vec4 vBorderColor;
out vec4 vParams;

void main() {
    vec2 ndc = vec2(a_position.x / u_viewport.x * 2.0 - 1.0,
                    1.0 - a_position.y / u_viewport.y * 2.0);
    gl_Position = vec4(ndc, 0.0, 1.0);
    vUV = a_uv;
    vColor = a_color;
    vBorderColor = a_border_color;
    vParams = a_params;
}
