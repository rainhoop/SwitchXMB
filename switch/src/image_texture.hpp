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

// The screen a picture has to fill; what is larger than that is scaled down.
struct ScreenSize {
  int width = 0;
  int height = 0;
};

// Decodes `path` (for example "romfs:/icons/xmb_icon_040.png"), converts it to
// ABGR8888/RGBA8 and returns tightly packed pixels. Returns false and leaves
// `out` empty on failure. With `max_size` a much larger picture is scaled down
// row by row, so that it never exists twice in memory.
bool load_image_pixels(const char* path, ImagePixels& out, int max_size = 0, ScreenSize screen = {});
