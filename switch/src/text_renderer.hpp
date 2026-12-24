#pragma once

#include <GLES3/gl3.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_SIZES_H
#include <hb.h>

#include <cstdint>
#include <memory>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "quad_batch.hpp"

// UTF-8 text through HarfBuzz shaping and FreeType rasterization into one
// 2048x2048 R8 atlas.
//
// Font chain: a font from romfs and the Switch shared fonts (pl:u), the chosen
// one first; the others cover the codepoints it lacks. Styles are created
// at init; shape_line() performs all HarfBuzz/FreeType work once, and
// draw_line() only appends prebuilt quads. Steady-state rendering therefore
// does no shaping, no allocations and no glyph uploads.
class TextRenderer {
 public:
  TextRenderer() = default;
  ~TextRenderer();

  TextRenderer(const TextRenderer&) = delete;
  TextRenderer& operator=(const TextRenderer&) = delete;

  // `program` must be quad.vert + text.frag and `batch` must already be
  // initialized; both stay owned by the caller.
  bool init(QuadBatch& batch, GLuint program, GLint viewport_location,
            GLint atlas_location);
  void shutdown();

  // Primary romfs font plus shared-font fallbacks at one pixel size.
  // `all_shared` also adds Chinese Simplified/Traditional and Korean to the
  // chain; otherwise only the Standard shared font is used.
  int add_style(int pixel_size, bool all_shared);

  // Shapes and rasterizes once, caches the draw list, returns a line id or -1.
  // The view does not need to be null-terminated; there is no 1 KiB limit.
  int shape_line(int style, std::string_view utf8);

  // Once before the texts of a frame: new letters reach the atlas together.
  // The driver makes a block of memory for every upload, however small.
  void new_frame();
  // False while its letters wait for the next frame: too many new ones at once.
  bool line_ready(int line);

  void begin(int drawable_width, int drawable_height);
  void draw_line(int line, float x, float baseline, float scale, float r,
                 float g, float b, float a);
  void end();

  bool ready() const { return program_ != 0 && atlas_ != 0; }

  // The font texts are drawn with: 1 the shared font of the console (close to
  // the PS3 one), 0 and 2.. the bundled ones. first_font() is for init().
  static void first_font(int choice);
  // Later on: true when the font is another one now; the caller then drops its
  // line ids and calls reset(). Styles stay valid.
  bool use_font(int choice);

  // The line table or the glyph atlas is nearly exhausted: the caller drops
  // its line ids and calls reset() between frames.
  [[nodiscard]] bool nearly_full() const {
    return atlas_full_ || line_count_ > kMaxLines - 128;
  }
  // Forgets every shaped line and cached glyph. Styles stay valid.
  void reset();

  // Width of a shaped line at its native pixel size (no extra scale).
  [[nodiscard]] float line_width(int line) const {
    return line >= 0 && line < line_count_ ? lines_[line].width : 0.0f;
  }

 private:
  static constexpr int kMaxFonts = 5;
  static constexpr int kMaxStyles = 18;
  static constexpr int kMaxLines = 2048;
  static constexpr int kAtlasSize = 2048;
  static constexpr int kMaxGlyphSize = 192;

  struct Font {
    const char* label = nullptr;
    FT_Face face = nullptr;
    std::shared_ptr<std::vector<unsigned char>> file;  // of a bundled one, as long as the face is open
  };

  struct Style {
    int pixel_size = 0;
    bool rare = false;  // also Chinese and Korean, loaded when needed
    int font_count = 0;
    int font_indices[kMaxFonts] = {};
    hb_font_t* hb[kMaxFonts] = {};
    // Each its own: a size that is set anew makes FreeType prepare the font again.
    FT_Size sizes[kMaxFonts] = {};
  };

  struct CachedGlyph {
    float u0 = 0.0f;
    float v0 = 0.0f;
    float u1 = 0.0f;
    float v1 = 0.0f;
    int width = 0;
    int height = 0;
    int bearing_x = 0;
    int bearing_y = 0;
    bool has_bitmap = false;
  };

  struct LineGlyph {
    float u0, v0, u1, v1;
    float x, y, width, height;
  };

  struct Line {
    int style = -1;
    float width = 0.0f;
    unsigned int letters = 0;  // in the atlas once sent_ has come this far
    std::vector<LineGlyph> glyphs;
  };

  bool init_fonts();
  bool init_shared_fonts();
  bool load_bundled(int choice, Font& out);
  static void drop_fonts(Style& style);
  void order_fonts(Style& style);
  bool init_atlas();
  int add_style_internal(int pixel_size, bool all_shared);
  int select_font(Style& style, uint32_t codepoint);
  bool add_font_to_style(Style& style, int index);
  bool load_rare_fonts();
  const CachedGlyph* cached_glyph(int style_index, int font_slot,
                                  uint32_t glyph_id);
  bool rasterize_glyph(int font_index, FT_Size size, uint32_t glyph_id,
                       CachedGlyph& out);
  bool allocate_region(int width, int height, int& x, int& y);
  void send_letters();
  bool upload_bitmap(const FT_Bitmap& bitmap, int atlas_x, int atlas_y);

  QuadBatch* batch_ = nullptr;
  GLuint program_ = 0;
  GLint viewport_location_ = -1;
  GLint atlas_location_ = -1;
  GLuint atlas_ = 0;

  FT_Library library_ = nullptr;
  Font fonts_[kMaxFonts];
  int font_count_ = 0;
  bool pl_initialized_ = false;
  int choice_ = 0;
  int next_shared_ = 0;  // the fonts of the console loaded so far

  Style styles_[kMaxStyles];
  int style_count_ = 0;

  Line lines_[kMaxLines];
  int line_count_ = 0;

  std::unordered_map<uint64_t, CachedGlyph> glyph_cache_;
  // New letters of one shelf side by side, as wide as the atlas.
  static constexpr int kMaxUploads = 4;  // in one frame, more wait for the next
  std::vector<unsigned char> upload_buffer_;
  int wait_x0_ = 0;  // what of the shelf has not been sent, empty when x0 == x1
  int wait_x1_ = 0;
  int wait_y_ = 0;
  int wait_height_ = 0;
  unsigned int sent_ = 0;
  int uploads_ = 0;
  int shelf_x_ = 0;
  int shelf_y_ = 0;
  int shelf_height_ = 0;
  bool warned_pixel_mode_ = false;
  bool atlas_full_ = false;
};
