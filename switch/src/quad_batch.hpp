#pragma once

#include <GLES3/gl3.h>

#include <vector>

// Interleaved position/UV/colour vertex used by both the PNG quads and the
// glyph quads.
struct OverlayVertex {
  float x;
  float y;
  float u;
  float v;
  float r;
  float g;
  float b;
  float a;
};

// One preallocated dynamic VBO. Callers add quads and flush once per texture.
// Vertices are written directly into reserved storage; no allocations happen
// in steady state.
class QuadBatch {
 public:
  QuadBatch() = default;
  ~QuadBatch();

  QuadBatch(const QuadBatch&) = delete;
  QuadBatch& operator=(const QuadBatch&) = delete;

  bool init(int max_quads);
  void shutdown();

  void begin();
  // Rotation is clockwise around the quad centre and defaults to the axis
  // aligned fast path used by step 4.
  bool add_quad(float x, float y, float width, float height, float u0,
                float v0, float u1, float v1, float r, float g, float b,
                float a, float rotation_radians = 0.0f);
  void flush();

  int pending_vertices() const { return vertex_count_; }
  bool valid() const { return vao_ != 0 && vbo_ != 0; }

 private:
  GLuint vao_ = 0;
  GLuint vbo_ = 0;
  std::vector<OverlayVertex> vertices_;
  int capacity_vertices_ = 0;
  int vertex_count_ = 0;
  bool overflow_logged_ = false;
};
