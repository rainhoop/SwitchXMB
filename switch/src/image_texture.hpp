#pragma once

#include <cstdint>
#include <vector>

// Decoded RGBA8 pixels. The renderer owns the GPU upload; this loader is
// backend-neutral and uses the same SDL2_image path as step 4.
struct ImagePixels {
  std::vector<std::uint8_t> rgba;
  int width = 0;
  int height = 0;
  bool no_memory = false;  // why it is empty
};

// The screen a picture has to fill.
struct ScreenSize {
  int width = 0;
  int height = 0;
};

// Decodes `path` (for example "romfs:/icons/xmb_icon_040.png") to tightly packed
// RGBA8. Returns false and leaves `out` empty on failure. PNG and JPEG are read
// row by row: with `max_size` a much larger picture is averaged on the way. With
// `screen` the result has exactly that size, the picture covers it and what
// sticks out is cut off. The memory `out.rgba` already has is used again.
bool load_image_pixels(const char* path, ImagePixels& out, int max_size = 0, ScreenSize screen = {});
