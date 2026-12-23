#pragma once

// How the menu leaves for a game and comes back: every icon and row has a way
// of its own. Only arithmetic, in units of the layout (1920x1080).

#include <algorithm>
#include <array>
#include <cmath>

namespace xmb::flight {

enum Kind { kNone, kPast, kLine, kTunnel, kCascade, kTrains, kKinds };
inline constexpr std::array<std::array<float, 2>, kKinds> kSeconds{
    {{0.0f, 0.0f}, {1.15f, 1.1f}, {1.5f, 1.25f}, {1.2f, 1.1f}, {1.15f, 1.05f}, {1.4f, 1.2f}}};

inline constexpr float kX = 960.0f, kY = 504.0f;  // they fly around this point
inline constexpr float kLineX = 555.0f, kLineY = 574.5f, kLineStep = 810.0f / 11.0f;
inline constexpr int kLineParts = 11;

enum class Part { icon, row, chosen, bar, cover };
struct Spot {
  Part part = Part::row;
  int order = 0;       // later ones leave later, 0..9
  int turn = 0;        // the same, from left to right and down
  int slot = 0;        // its place on the line
  float train = 0.0f;  // the same for the sides
  float side = 1.0f;   // which one: -1 left, 1 right
};
struct Way {
  float scale = 1.0f, x = 0.0f, y = 0.0f, alpha = 1.0f;  // around the middle of the part
};

inline float io(float x) { return x * x * (3.0f - 2.0f * x); }
inline float in(float x) { return x * x * x; }
inline float out(float x) { return 1.0f - (1.0f - x) * (1.0f - x) * (1.0f - x); }
inline float span(float t, float a, float b) { return std::clamp((t - a) / (b - a), 0.0f, 1.0f); }
inline float settle(float x) { return 1.0f + 2.1f * (x - 1.0f) * (x - 1.0f) * (x - 1.0f) + 1.1f * (x - 1.0f) * (x - 1.0f); }

// `n` counts from the category in the middle.
inline Spot icon(int n) {
  constexpr std::array<int, 6> kOrder{4, 1, 8, 3, 6, 2};
  const int place = std::clamp(n + 2, 0, 5);
  return {Part::icon, kOrder[static_cast<std::size_t>(((n + 2) % 6 + 6) % 6)], place, place, static_cast<float>(place), -1.0f};
}
// `n` counts from the chosen row or cover, below and to the right is positive.
inline Spot row(int n) {
  if (n == 0) return {Part::chosen, 6, 6, 0, 0.0f, 1.0f};
  const int far = std::abs(n) - 1;
  return {Part::row, std::max(0, 7 - 2 * far), n < 0 ? 3 : std::min(8, 4 + far), 6 + far % 5,
          n < 0 ? 2.0f : 3.0f + 1.3f * static_cast<float>(std::min(far, 3)), 1.0f};
}
// Covers in one row: they part to both sides, the outer ones first.
inline Spot beside(int n) {
  Spot spot = row(n);
  if (n == 0) return spot;
  const int far = std::min(std::abs(n), 7);
  spot.turn = std::clamp(4 + n, 0, 8);
  spot.slot = std::clamp(5 + n, 0, kLineParts - 1);
  spot.train = 0.8f * static_cast<float>(7 - far);
  spot.side = n < 0 ? -1.0f : 1.0f;
  return spot;
}
inline Spot tile(int column, int line, int across) {  // counted from the chosen line
  const int middle = across / 2;
  Spot spot = row(std::max(std::abs(line), 1));
  spot.order = std::max(0, 7 - 2 * std::abs(line) - std::abs(column - middle) / 2);
  spot.turn = std::min(8, 1 + column + std::max(0, line));
  spot.slot = std::min(kLineParts - 1, column * kLineParts / std::max(1, across));
  spot.train = static_cast<float>(column < middle ? column : across - 1 - column);
  spot.side = column < middle ? -1.0f : 1.0f;
  return spot;
}
inline constexpr Spot kBar{Part::bar, 3, 7, 0, 1.0f, 1.0f};
inline constexpr Spot kCover{Part::cover, 9, 9, 0, 1.0f, 1.0f};

struct Show {
  int kind = kNone;
  bool home = false;  // back to the menu
  float t = 0.0f;

  bool on() const { return kind != kNone; }
  float length() const { return kSeconds[static_cast<std::size_t>(kind)][home ? 1 : 0]; }

  // How dark the background is behind the parts of the menu.
  float ground() const {
    switch (kind) {
      case kPast: return home ? 1.0f - io(span(t, 0.0f, 0.75f)) : 0.8f * io(span(t, 0.2f, 0.9f));
      case kLine: return home ? 1.0f - io(span(t, 0.35f, 1.0f)) : 0.92f * io(span(t, 0.15f, 0.85f));
      case kTunnel: return home ? 1.0f - io(span(t, 0.0f, 0.75f)) : 0.85f * io(span(t, 0.2f, 0.9f));
      case kCascade: return home ? 1.0f - io(span(t, 0.0f, 0.6f)) : 0.75f * io(span(t, 0.25f, 0.9f));
      case kTrains: return 0.85f * centre();
      default: return 0.0f;
    }
  }
  // Black over everything.
  float curtain() const {
    switch (kind) {
      case kPast: return home ? 0.0f : io(span(t, 0.85f, 1.12f));
      case kLine: return home ? 1.0f - io(span(t, 0.0f, 0.12f)) : io(span(t, 1.2f, 1.47f));
      case kTunnel: return home ? 0.0f : io(span(t, 0.9f, 1.17f));
      case kCascade: return home ? 0.0f : io(span(t, 0.82f, 1.1f));
      case kTrains: return home ? 1.0f - io(span(t, 0.0f, 0.25f)) : io(span(t, 1.1f, 1.37f));
      default: return 0.0f;
    }
  }
  // kTrains: how far the chosen game is on its way to the middle.
  float centre() const { return home ? 1.0f - io(span(t, 0.1f, 0.6f)) : io(span(t, 0.42f, 0.88f)); }
  // The name of the game in the middle.
  float title() const {
    if (kind == kTrains) return io(span(centre(), 0.55f, 1.0f));
    if (kind == kLine) return home ? 1.0f - io(span(t, 0.12f, 0.45f)) : io(span(t, 0.5f, 0.9f));
    return 0.0f;
  }
  // kLine: how much of a part has become a piece of the line.
  float gathered(int slot) const {
    const float j = static_cast<float>(slot);
    if (!home) return span(t, j * 0.03f, j * 0.03f + 0.52f);
    return 1.0f - span(t, 0.22f + (10.0f - j) * 0.03f, 0.76f + (10.0f - j) * 0.03f);
  }

  // Where the part with its middle at x, y is now.
  Way of(const Spot& spot, float x, float y) const {
    Way way;
    const auto from_centre = [&](float grow) {
      way.scale = 1.0f + grow;
      way.x = (x - kX) * grow;
      way.y = (y - kY) * grow;
    };
    const auto bright = [&](float m, float most, float speed) {
      if (spot.part == Part::icon) way.alpha *= 1.0f + std::min(most, m * speed);
    };
    switch (kind) {
      case kPast: {
        const float start = static_cast<float>(home ? 11 - spot.order : spot.order) * (home ? 0.03f : 0.032f);
        const float m = home ? 0.8f * (1.0f - out(span(t, start, start + 0.72f))) : in(span(t, start, start + 0.72f));
        from_centre(1.9f * m);
        way.alpha = home ? io(span(t, start, start + 0.4f)) : 1.0f - io(span(m, 0.12f, 0.8f));
        if (!home) bright(m, 0.9f, 5.0f);
        break;
      }
      case kTunnel: {
        // Rows turn together: apart they would cross each other.
        const int order = spot.part == Part::icon || spot.part == Part::cover ? spot.order : 4;
        const float start = static_cast<float>(home ? 11 - order : order) * (home ? 0.03f : 0.032f);
        const float m = home ? 0.85f * (1.0f - out(span(t, start, start + 0.75f))) : in(span(t, start, start + 0.75f));
        const float grow = 1.0f + 1.7f * m;
        const float c = std::cos(1.5f * m) * grow, s = std::sin(1.5f * m) * grow;
        way.scale = grow;
        way.x = kX + (x - kX) * c - (y - kY) * s - x;
        way.y = kY + (x - kX) * s + (y - kY) * c - y;
        way.alpha = home ? io(span(t, start, start + 0.4f)) : 1.0f - io(span(m, 0.15f, 0.85f));
        bright(m, 0.9f, 5.0f);
        break;
      }
      case kCascade: {
        const float start = static_cast<float>(spot.turn) * 0.045f + (home ? 0.05f : 0.0f);
        const float m = span(t, start, start + (home ? 0.5f : 0.42f));
        way.y = home ? (1.0f - settle(m)) * 450.0f : in(m) * 645.0f;
        way.scale = home ? 1.0f : 1.0f - 0.12f * m;
        way.alpha = home ? io(span(m, 0.0f, 0.5f)) : 1.0f - io(span(m, 0.35f, 1.0f));
        break;
      }
      case kLine: {
        if (spot.part != Part::icon && spot.part != Part::row) {
          way.alpha = home ? io(span(t, 0.7f, 1.1f)) : 1.0f - io(span(t, 0.0f, 0.35f));
          break;
        }
        const float m = gathered(spot.slot);
        const float k = io(m);
        way.x = (kLineX + (static_cast<float>(spot.slot) + 0.5f) * kLineStep - x) * k;
        way.y = (kLineY - y) * k - std::sin(k * 3.1415927f) * 60.0f;
        way.scale = 1.0f - 0.93f * k;
        way.alpha = 1.0f - io(span(m, 0.72f, 1.0f));
        bright(k, 0.8f, 0.8f);
        break;
      }
      case kTrains: {
        if (spot.part == Part::chosen) break;  // see centre()
        const float k = spot.train * 0.045f;
        const float m = home ? 1.0f - out(span(t, 0.3f + k, 0.8f + k)) : in(span(t, k, k + 0.45f));
        if (spot.part == Part::bar || spot.part == Part::cover) {
          way.alpha = 1.0f - io(span(m, 0.0f, 0.6f));
          break;
        }
        way.x = spot.side * m * 1725.0f;
        way.alpha = 1.0f - io(span(m, 0.5f, 1.0f));
        bright(m, 0.8f, 4.0f);
        break;
      }
      default: break;
    }
    return way;
  }
};

}  // namespace xmb::flight
