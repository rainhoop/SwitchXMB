#include "quad_batch.hpp"

#include "log.hpp"

#include <cmath>
#include <cstddef>

namespace {

constexpr int kVerticesPerQuad = 6;

}  // namespace

QuadBatch::~QuadBatch() {
  shutdown();
}

bool QuadBatch::init(int max_quads) {
  shutdown();

  if (max_quads <= 0) {
    return false;
  }

  capacity_vertices_ = max_quads * kVerticesPerQuad;
  vertices_.resize(static_cast<std::size_t>(capacity_vertices_));

  glGenVertexArrays(1, &vao_);
  glGenBuffers(1, &vbo_);
  if (vao_ == 0 || vbo_ == 0) {
    log_line("[OpenXMB] quad batch: glGenVertexArrays/glGenBuffers failed");
    shutdown();
    return false;
  }

  glBindVertexArray(vao_);
  glBindBuffer(GL_ARRAY_BUFFER, vbo_);
  glBufferData(GL_ARRAY_BUFFER,
               static_cast<GLsizeiptr>(vertices_.size() *
                                       sizeof(OverlayVertex)),
               nullptr, GL_DYNAMIC_DRAW);

  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(OverlayVertex),
                        reinterpret_cast<const void*>(
                            offsetof(OverlayVertex, x)));
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(OverlayVertex),
                        reinterpret_cast<const void*>(
                            offsetof(OverlayVertex, u)));
  glEnableVertexAttribArray(2);
  glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(OverlayVertex),
                        reinterpret_cast<const void*>(
                            offsetof(OverlayVertex, r)));

  glBindVertexArray(0);
  glBindBuffer(GL_ARRAY_BUFFER, 0);

  const GLenum error = glGetError();
  if (error != GL_NO_ERROR) {
    log_line("[OpenXMB] quad batch: glGetError after init: 0x%04x", error);
    shutdown();
    return false;
  }

  log_line("[OpenXMB] quad batch: %d quads / %d vertices / %zu bytes, one "
           "dynamic VBO",
           max_quads, capacity_vertices_,
           vertices_.size() * sizeof(OverlayVertex));
  return true;
}

void QuadBatch::shutdown() {
  if (vbo_ != 0) {
    glDeleteBuffers(1, &vbo_);
    vbo_ = 0;
  }
  if (vao_ != 0) {
    glDeleteVertexArrays(1, &vao_);
    vao_ = 0;
  }
  vertices_.clear();
  vertices_.shrink_to_fit();
  capacity_vertices_ = 0;
  vertex_count_ = 0;
}

void QuadBatch::begin() {
  vertex_count_ = 0;
}

bool QuadBatch::add_quad(float x, float y, float width, float height, float u0,
                         float v0, float u1, float v1, float r, float g,
                         float b, float a, float rotation_radians) {
  if (vertex_count_ + kVerticesPerQuad > capacity_vertices_) {
    if (!overflow_logged_) {
      log_line("[OpenXMB] quad batch overflow: capacity %d vertices, dropping "
               "quad",
               capacity_vertices_);
      overflow_logged_ = true;
    }
    return false;
  }

  OverlayVertex* v = &vertices_[static_cast<std::size_t>(vertex_count_)];
  if (rotation_radians == 0.0f) {
    const float x1 = x + width;
    const float y1 = y + height;

    v[0] = {x, y, u0, v0, r, g, b, a};
    v[1] = {x1, y, u1, v0, r, g, b, a};
    v[2] = {x, y1, u0, v1, r, g, b, a};
    v[3] = {x1, y, u1, v0, r, g, b, a};
    v[4] = {x1, y1, u1, v1, r, g, b, a};
    v[5] = {x, y1, u0, v1, r, g, b, a};
  } else {
    const float cx = x + width * 0.5f;
    const float cy = y + height * 0.5f;
    const float hw = width * 0.5f;
    const float hh = height * 0.5f;
    const float c = std::cos(rotation_radians);
    const float s = std::sin(rotation_radians);

    const auto corner = [&](float lx, float ly) {
      return OverlayVertex{
          cx + lx * c - ly * s,
          cy + lx * s + ly * c,
          0.0f,
          0.0f,
          r,
          g,
          b,
          a,
      };
    };

    OverlayVertex tl = corner(-hw, -hh);
    OverlayVertex tr = corner(hw, -hh);
    OverlayVertex br = corner(hw, hh);
    OverlayVertex bl = corner(-hw, hh);
    tl.u = u0; tl.v = v0;
    tr.u = u1; tr.v = v0;
    br.u = u1; br.v = v1;
    bl.u = u0; bl.v = v1;

    v[0] = tl;
    v[1] = tr;
    v[2] = bl;
    v[3] = tr;
    v[4] = br;
    v[5] = bl;
  }

  vertex_count_ += kVerticesPerQuad;
  return true;
}

void QuadBatch::flush() {
  if (vertex_count_ == 0 || !valid()) {
    return;
  }

  glBindVertexArray(vao_);
  glBindBuffer(GL_ARRAY_BUFFER, vbo_);
  glBufferSubData(GL_ARRAY_BUFFER, 0,
                  static_cast<GLsizeiptr>(vertex_count_ *
                                          sizeof(OverlayVertex)),
                  vertices_.data());
  glDrawArrays(GL_TRIANGLES, 0, vertex_count_);
  glBindVertexArray(0);
  vertex_count_ = 0;
}
