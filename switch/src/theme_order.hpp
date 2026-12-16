#pragma once

#include <cstddef>
#include <span>

// Painter's-algorithm ordering for the desktop theme triangles.
//
// Desktop (raf_runtime.cpp) projects theme triangles, sorts them by camera
// distance with std::stable_sort(distance descending) and then renders them
// into a pass that has a D32Sfloat depth attachment; every draw carries a
// `depth` flag that switches the depth test off for overlay effects.
//
// The Switch port has no depth buffer (SDL_GL_DEPTH_SIZE = 0 and
// glDisable(GL_DEPTH_TEST)), so the same result is produced by drawing the
// already-sorted list back to front:
//   1) every draw with depth test on, farthest first;
//   2) then every draw that the desktop rendered with the depth test off, so
//      those stay on top of the scene.
// Ties keep their original order (stable), exactly like raf_runtime.
//
// Limitation: per-triangle ordering cannot resolve two triangles that
// intersect each other; the desktop depth test resolves them per fragment.
// That case is accepted and documented in PORTING_NOTES.md.

namespace openxmb::switch_port {

struct theme_draw {
  // Camera-space distance, larger means farther from the camera.
  float distance = 0.0f;
  // Additive blend (kept for the future theme renderer; it does not affect
  // ordering, matching raf_runtime which sorts purely by distance).
  bool additive = false;
  // false when the desktop rendered this triangle with the depth test off.
  bool depth = true;
};

// Stable reordering: depth-tested draws far to near, then non-depth draws far
// to near.
void sort_theme_draws(std::span<theme_draw> draws) noexcept;

// Verifies the ordering invariants on a synthetic set. Result is logged at
// startup; a failure does not stop rendering (no theme path uses this yet).
[[nodiscard]] bool theme_order_self_test() noexcept;

} // namespace openxmb::switch_port
