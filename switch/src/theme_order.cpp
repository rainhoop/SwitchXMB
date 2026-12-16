#include "theme_order.hpp"

#include "log.hpp"

#include <algorithm>
#include <array>

namespace openxmb::switch_port {
namespace {

[[nodiscard]] bool ordered_ok(std::span<const theme_draw> draws) noexcept {
  bool seen_overlay = false;
  for (std::size_t index = 0; index < draws.size(); ++index) {
    if (!draws[index].depth) {
      seen_overlay = true;
      continue;
    }
    // A depth-tested triangle after a non-depth one would be hidden by the
    // painter order, which is exactly what the sort must prevent.
    if (seen_overlay) {
      return false;
    }
  }

  for (std::size_t index = 1; index < draws.size(); ++index) {
    const theme_draw &previous = draws[index - 1];
    const theme_draw &current = draws[index];
    if (previous.depth == current.depth &&
        previous.distance < current.distance) {
      return false;
    }
  }
  return true;
}

[[nodiscard]] bool same_order(std::span<const theme_draw> actual,
                              std::span<const float> expected_distances,
                              std::span<const bool> expected_depth) noexcept {
  if (actual.size() != expected_distances.size() ||
      actual.size() != expected_depth.size()) {
    return false;
  }
  for (std::size_t index = 0; index < actual.size(); ++index) {
    if (actual[index].distance != expected_distances[index] ||
        actual[index].depth != expected_depth[index]) {
      return false;
    }
  }
  return true;
}

} // namespace

void sort_theme_draws(std::span<theme_draw> draws) noexcept {
  if (draws.size() < 2) {
    return;
  }
  std::stable_sort(draws.begin(), draws.end(),
                   [](const theme_draw &left, const theme_draw &right) {
                     return left.distance > right.distance;
                   });
  std::stable_partition(draws.begin(), draws.end(),
                        [](const theme_draw &draw) { return draw.depth; });
}

bool theme_order_self_test() noexcept {
  bool ok = true;

  // Far-to-near within the depth-tested group; the non-depth overlay moves
  // last even though it is the second farthest triangle.
  std::array<theme_draw, 5> draws = {{
      {3.0f, false, true},
      {9.0f, false, false},
      {1.0f, false, true},
      {3.0f, true, true},
      {7.0f, false, true},
  }};
  sort_theme_draws(draws);
  // Depth-tested group far to near first (7, 3, 3, 1), then the non-depth
  // overlay even though it is the farthest triangle (9).
  const std::array<float, 5> expected_distances = {7.0f, 3.0f, 3.0f, 1.0f,
                                                   9.0f};
  const std::array<bool, 5> expected_depth = {true, true, true, true, false};
  const bool order_ok = same_order(draws, expected_distances, expected_depth);
  log_line("[OpenXMB] theme order: far->near %s, overlay last %s",
           order_ok ? "ok" : "MISMATCH",
           draws.back().distance == 9.0f ? "ok" : "MISMATCH");
  ok = order_ok && draws.back().distance == 9.0f && ok;

  // Equal distances keep their original relative order (stable sort).
  std::array<theme_draw, 3> ties = {{
      {4.0f, false, true},
      {4.0f, true, true},
      {4.0f, false, true},
  }};
  sort_theme_draws(ties);
  const bool ties_ok = ties[0].additive == false && ties[1].additive == true &&
                       ties[2].additive == false;
  log_line("[OpenXMB] theme order: stable ties %s", ties_ok ? "ok" : "MISMATCH");
  ok = ties_ok && ok;

  // The output must satisfy the invariants for any input permutation.
  std::array<theme_draw, 4> mixed = {{
      {2.0f, false, true},
      {2.0f, false, false},
      {8.0f, false, false},
      {8.0f, false, true},
  }};
  sort_theme_draws(mixed);
  const bool invariants_ok = ordered_ok(mixed);
  log_line("[OpenXMB] theme order: invariants %s",
           invariants_ok ? "ok" : "MISMATCH");
  ok = invariants_ok && ok;

  log_line("[OpenXMB] theme draw order self-test: %s", ok ? "ok" : "FAILED");
  return ok;
}

} // namespace openxmb::switch_port
