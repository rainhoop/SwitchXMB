#version 300 es
precision highp float;

out vec2 vUV;

// Fullscreen triangle from gl_VertexID, no vertex buffer.
// The desktop shaders were authored for Vulkan, whose NDC has +Y down and
// whose framebuffer origin is top-left. GL's NDC has +Y up, so flip V here to
// keep uv.y = 0 at the top of the screen, exactly as the Vulkan path sees it.
void main() {
    vec2 position = vec2(
        (gl_VertexID == 2) ? 3.0 : -1.0,
        (gl_VertexID == 1) ? 3.0 : -1.0);
    vUV = vec2((position.x + 1.0) * 0.5,
               1.0 - (position.y + 1.0) * 0.5);
    gl_Position = vec4(position, 0.0, 1.0);
}
