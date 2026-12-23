#include "text_renderer.hpp"

#include "log.hpp"

#ifndef XMB_HEADLESS
#include <switch.h>
#endif

#include <hb-ft.h>
#include FT_MULTIPLE_MASTERS_H

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>

namespace {

int g_first_font = 0;

struct Bundled {
  const char* path;
  const char* name;
};
// In the order of the setting; 1 is the font of the console, with Play as its
// spare. All have Latin with accents and Cyrillic with the Ukrainian letters.
constexpr Bundled kBundled[] = {
    {"romfs:/fonts/Play-Regular.ttf", "Play"},
    {"romfs:/fonts/Play-Regular.ttf", "Play"},
    {"romfs:/fonts/Exo2.ttf", "Exo 2"},
    {"romfs:/fonts/Rubik.ttf", "Rubik"},
    {"romfs:/fonts/Montserrat.ttf", "Montserrat"},
    {"romfs:/fonts/Comfortaa.ttf", "Comfortaa"},
    {"romfs:/fonts/Jura.ttf", "Jura"},
    {"romfs:/fonts/FiraSans-Regular.ttf", "Fira Sans"},
};
constexpr int kBundledCount = static_cast<int>(std::size(kBundled));

// Minimal UTF-8 decoder. Invalid sequences become U+FFFD and advance one byte.
void decode_utf8(const char* text, uint32_t& codepoint, int& bytes) {
  const unsigned char* s = reinterpret_cast<const unsigned char*>(text);
  const unsigned char c = s[0];

  const auto is_continuation = [](unsigned char value) {
    return (value & 0xC0u) == 0x80u;
  };

  if (c < 0x80u) {
    codepoint = c;
    bytes = 1;
    return;
  }
  if ((c & 0xE0u) == 0xC0u && is_continuation(s[1])) {
    codepoint = (static_cast<uint32_t>(c & 0x1Fu) << 6) |
                static_cast<uint32_t>(s[1] & 0x3Fu);
    bytes = 2;
    if (codepoint >= 0x80u) {
      return;
    }
  } else if ((c & 0xF0u) == 0xE0u && is_continuation(s[1]) &&
             is_continuation(s[2])) {
    codepoint = (static_cast<uint32_t>(c & 0x0Fu) << 12) |
                (static_cast<uint32_t>(s[1] & 0x3Fu) << 6) |
                static_cast<uint32_t>(s[2] & 0x3Fu);
    bytes = 3;
    if (codepoint >= 0x800u) {
      return;
    }
  } else if ((c & 0xF8u) == 0xF0u && is_continuation(s[1]) &&
             is_continuation(s[2]) && is_continuation(s[3])) {
    codepoint = (static_cast<uint32_t>(c & 0x07u) << 18) |
                (static_cast<uint32_t>(s[1] & 0x3Fu) << 12) |
                (static_cast<uint32_t>(s[2] & 0x3Fu) << 6) |
                static_cast<uint32_t>(s[3] & 0x3Fu);
    bytes = 4;
    if (codepoint >= 0x10000u && codepoint <= 0x10FFFFu) {
      return;
    }
  }

  codepoint = 0xFFFDu;
  bytes = 1;
}

}  // namespace

TextRenderer::~TextRenderer() { shutdown(); }

void TextRenderer::first_font(int choice) {
  g_first_font = std::clamp(choice, 0, kBundledCount - 1);
}

bool TextRenderer::load_bundled(int choice, Font& out) {
  const Bundled& font = kBundled[choice];
  // As a whole: read from the card piece by piece, a line of new letters takes
  // thousands of reads.
  auto file = std::make_shared<std::vector<unsigned char>>();
  if (std::FILE* from = std::fopen(font.path, "rb"); from != nullptr) {
    std::setvbuf(from, nullptr, _IONBF, 0);
    std::fseek(from, 0, SEEK_END);
    const long size = std::ftell(from);
    std::fseek(from, 0, SEEK_SET);
    if (size > 0) file->resize(static_cast<std::size_t>(size));
    if (std::fread(file->data(), 1, file->size(), from) != file->size()) file->clear();
    std::fclose(from);
  }
  FT_Face face = nullptr;
  const FT_Error error = FT_New_Memory_Face(library_, file->data(), static_cast<FT_Long>(file->size()), 0, &face);
  if (error != 0) {
    log_line("[gfx] text: %s (%zu bytes) failed: %d", font.path, file->size(), error);
    return false;
  }
  // Some are variable fonts that start at a thin weight: take the regular one.
  FT_MM_Var* axes = nullptr;
  if (FT_Get_MM_Var(face, &axes) == 0) {
    FT_Fixed weight[1] = {400 * 65536L};
    if (axes->num_axis == 1 && FT_Set_Var_Design_Coordinates(face, 1, weight) != 0) {
      log_line("[gfx] text: %s stays at its own weight", font.name);
    }
    FT_Done_MM_Var(library_, axes);
  }
  out.label = font.name;
  out.face = face;
  out.file = std::move(file);
  log_line("[gfx] text: font '%s': glyphs=%ld upem=%d", font.name, static_cast<long>(face->num_glyphs),
           face->units_per_EM);
  return true;
}

// While their faces are still open.
void TextRenderer::drop_fonts(Style& style) {
  for (int slot = 0; slot < style.font_count; ++slot) {
    if (style.hb[slot] != nullptr) hb_font_destroy(style.hb[slot]);
    if (style.sizes[slot] != nullptr) FT_Done_Size(style.sizes[slot]);
    style.hb[slot] = nullptr;
    style.sizes[slot] = nullptr;
  }
  style.font_count = 0;
}

// Slot 0 of the fonts is the bundled one, slot 1 the standard one of the console.
void TextRenderer::order_fonts(Style& style) {
  drop_fonts(style);
  const bool console = choice_ == 1 && font_count_ > 1;
  const int last = style.rare ? font_count_ : std::min(font_count_, 2);
  for (int index = 0; index < last; ++index) {
    (void)add_font_to_style(style, console && index < 2 ? 1 - index : index);
  }
}

bool TextRenderer::use_font(int choice) {
  choice = std::clamp(choice, 0, kBundledCount - 1);
  if (!ready() || choice == choice_) return false;
  Font font;
  if (!load_bundled(choice, font)) {
    choice_ = choice;  // not again every frame
    return false;
  }
  for (Style& style : styles_) drop_fonts(style);  // they hold on to the old face
  FT_Done_Face(fonts_[0].face);
  fonts_[0] = font;
  choice_ = choice;
  for (int index = 0; index < style_count_; ++index) order_fonts(styles_[index]);
  return true;
}

void TextRenderer::reset() {
  if (wait_x1_ > wait_x0_) send_letters();  // leaves the buffer clean
  for (int index = 0; index < line_count_; ++index) {
    lines_[index].glyphs.clear();
    lines_[index].width = 0.0f;
  }
  line_count_ = 0;
  glyph_cache_.clear();
  shelf_x_ = 0;
  shelf_y_ = 0;
  shelf_height_ = 0;
  atlas_full_ = false;
}

bool TextRenderer::init(QuadBatch& batch, GLuint program,
                        GLint viewport_location, GLint atlas_location) {
  shutdown();

  if (!batch.valid()) {
    log_line("[gfx] text: quad batch is not initialized");
    return false;
  }
  if (program == 0 || viewport_location < 0 || atlas_location < 0) {
    log_line("[gfx] text: text program is not ready");
    return false;
  }

  batch_ = &batch;
  program_ = program;
  viewport_location_ = viewport_location;
  atlas_location_ = atlas_location;

  if (!init_fonts()) {
    return false;
  }
  if (!init_atlas()) {
    return false;
  }

  glyph_cache_.reserve(512);
  upload_buffer_.assign(static_cast<std::size_t>(kMaxGlyphSize + 2) *
                        static_cast<std::size_t>(kAtlasSize), 0);
  wait_x0_ = wait_x1_ = wait_height_ = 0;

  log_line("[gfx] text renderer ready: atlas %dx%d R8, %d font(s)",
           kAtlasSize, kAtlasSize, font_count_);
  return true;
}

void TextRenderer::shutdown() {
  if (atlas_ != 0) {
    glDeleteTextures(1, &atlas_);
    atlas_ = 0;
  }

  for (Style& style : styles_) drop_fonts(style);
  style_count_ = 0;

  for (Font& font : fonts_) {
    if (font.face != nullptr) {
      FT_Done_Face(font.face);
      font.face = nullptr;
    }
    font.file.reset();
    font.label = nullptr;
  }
  font_count_ = 0;
  next_shared_ = 0;

  if (library_ != nullptr) {
    FT_Done_FreeType(library_);
    library_ = nullptr;
  }
#ifndef XMB_HEADLESS
  if (pl_initialized_) {
    plExit();
    pl_initialized_ = false;
  }
#endif

  glyph_cache_.clear();
  glyph_cache_.rehash(0);
  upload_buffer_.clear();
  upload_buffer_.shrink_to_fit();
  for (Line& line : lines_) {
    line.glyphs.clear();
    line.glyphs.shrink_to_fit();
    line.style = -1;
    line.width = 0.0f;
  }
  line_count_ = 0;
  shelf_x_ = 0;
  shelf_y_ = 0;
  shelf_height_ = 0;
  batch_ = nullptr;
  program_ = 0;
  viewport_location_ = -1;
  atlas_location_ = -1;
}

bool TextRenderer::init_fonts() {
  if (FT_Init_FreeType(&library_) != 0) {
    log_line("[gfx] text: FT_Init_FreeType failed");
    library_ = nullptr;
    return false;
  }

  FT_Int major = 0;
  FT_Int minor = 0;
  FT_Int patch = 0;
  FT_Library_Version(library_, &major, &minor, &patch);
  log_line("[gfx] FreeType: %d.%d.%d", major, minor, patch);
  log_line("[gfx] HarfBuzz: %s", hb_version_string());

  choice_ = g_first_font;
  if (!load_bundled(choice_, fonts_[0]) && !load_bundled(0, fonts_[0])) {
    FT_Done_FreeType(library_);
    library_ = nullptr;
    return false;
  }

  font_count_ = 1;
  init_shared_fonts();
  return true;
}

bool TextRenderer::init_shared_fonts() {
#ifdef XMB_HEADLESS
  // The Linux harness has no pl: service. Load a system CJK face instead so
  // the Cyrillic/CJK and long-line scenes exercise the same fallback chain.
  const char* path = std::getenv("XMB_TEST_CJK_FONT");
  if (path == nullptr || path[0] == '\0') {
    path = "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc";
  }
  FT_Face face = nullptr;
  const FT_Error error = FT_New_Face(library_, path, 0, &face);
  if (error != 0) {
    log_line("[gfx] text: test fallback '%s' unavailable: %d", path,
             error);
    return false;
  }
  fonts_[font_count_].label = "test Noto CJK";
  fonts_[font_count_].face = face;
  ++font_count_;
  log_line("[gfx] text: test fallback '%s' loaded: glyphs=%ld upem=%d",
           path, static_cast<long>(face->num_glyphs), face->units_per_EM);
  return true;
#else
  if (!pl_initialized_) {
    const Result init_result = plInitialize(PlServiceType_User);
    log_line("[gfx] text: plInitialize(PlServiceType_User): 0x%08x",
             init_result);
    if (R_FAILED(init_result)) {
      return false;
    }
    pl_initialized_ = true;
  }

  const PlSharedFontType types[] = {
      PlSharedFontType_Standard,
      PlSharedFontType_ChineseSimplified,
      PlSharedFontType_ChineseTraditional,
      PlSharedFontType_KO,
  };
  const char* labels[] = {
      "shared Standard",
      "shared ChineseSimplified",
      "shared ChineseTraditional",
      "shared KO",
  };

  // The standard one now. Chinese and Korean take a while and are fetched when
  // a text needs them, see load_rare_fonts().
  const int from = next_shared_;
  const int to = from == 0 ? 1 : 4;
  next_shared_ = to;
  for (int index = from; index < to && font_count_ < kMaxFonts; ++index) {
    PlFontData data{};
    const Result result = plGetSharedFontByType(&data, types[index]);
    if (R_FAILED(result) || data.address == nullptr || data.size == 0) {
      log_line("[gfx] text: %s unavailable: rc=0x%08x addr=%p size=%u",
               labels[index], result, data.address, data.size);
      continue;
    }

    FT_Face face = nullptr;
    const FT_Error error = FT_New_Memory_Face(
        library_, static_cast<const FT_Byte*>(data.address),
        static_cast<FT_Long>(data.size), 0, &face);
    if (error != 0) {
      log_line("[gfx] text: FT_New_Memory_Face(%s) failed: %d",
               labels[index], error);
      continue;
    }

    fonts_[font_count_].label = labels[index];
    fonts_[font_count_].face = face;
    ++font_count_;
    log_line("[gfx] text: %s loaded: %u bytes, glyphs=%ld upem=%d",
             labels[index], data.size, static_cast<long>(face->num_glyphs),
             face->units_per_EM);
  }

  log_line("[gfx] text: %d font(s) in fallback chain", font_count_);
  return font_count_ > 1;
#endif
}

bool TextRenderer::init_atlas() {
  glGenTextures(1, &atlas_);
  if (atlas_ == 0) {
    log_line("[gfx] text: glGenTextures failed");
    return false;
  }

  glBindTexture(GL_TEXTURE_2D, atlas_);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

  std::vector<unsigned char> zeros(
      static_cast<std::size_t>(kAtlasSize) * static_cast<std::size_t>(kAtlasSize),
      0);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, kAtlasSize, kAtlasSize, 0, GL_RED,
               GL_UNSIGNED_BYTE, zeros.data());
  glBindTexture(GL_TEXTURE_2D, 0);

  const GLenum error = glGetError();
  if (error != GL_NO_ERROR) {
    log_line("[gfx] text: GL error after atlas creation: 0x%04x", error);
    glDeleteTextures(1, &atlas_);
    atlas_ = 0;
    return false;
  }

  log_line("[gfx] text: atlas %dx%d R8 allocated (%d bytes)", kAtlasSize,
           kAtlasSize, kAtlasSize * kAtlasSize);
  return true;
}

int TextRenderer::add_style(int pixel_size, bool all_shared) {
  return add_style_internal(pixel_size, all_shared);
}

bool TextRenderer::add_font_to_style(Style& style, int index) {
  if (style.font_count >= kMaxFonts) return false;
  FT_Face face = fonts_[index].face;
  FT_Size size = nullptr;
  if (FT_New_Size(face, &size) != 0 || FT_Activate_Size(size) != 0 ||
      FT_Set_Pixel_Sizes(face, 0, static_cast<FT_UInt>(style.pixel_size)) != 0) {
    log_line("[gfx] text: size %d of %s failed", style.pixel_size,
             fonts_[index].label);
    if (size != nullptr) FT_Done_Size(size);
    return false;
  }
  hb_font_t* hb_font = hb_ft_font_create_referenced(face);
  if (hb_font == nullptr) {
    log_line("[gfx] text: hb_ft_font_create_referenced(%s) failed",
             fonts_[index].label);
    FT_Done_Size(size);
    return false;
  }
  hb_font_set_scale(hb_font, style.pixel_size * 64, style.pixel_size * 64);
  style.font_indices[style.font_count] = index;
  style.hb[style.font_count] = hb_font;
  style.sizes[style.font_count] = size;
  ++style.font_count;
  return true;
}

int TextRenderer::add_style_internal(int pixel_size, bool all_shared) {
  if (pixel_size <= 0 || style_count_ >= kMaxStyles) {
    log_line("[gfx] text: cannot add style size=%d (styles=%d)",
             pixel_size, style_count_);
    return -1;
  }

  Style& style = styles_[style_count_];
  style.pixel_size = pixel_size;
  style.rare = all_shared;

  order_fonts(style);

  if (style.font_count == 0) {
    log_line("[gfx] text: style size=%d has no usable font", pixel_size);
    return -1;
  }

  char chain[256] = {};
  std::size_t used = 0;
  for (int index = 0; index < style.font_count; ++index) {
    const char* label = fonts_[style.font_indices[index]].label;
    const int written = std::snprintf(chain + used, sizeof(chain) - used,
                                      "%s%s", index == 0 ? "" : " + ", label);
    if (written <= 0 ||
        used + static_cast<std::size_t>(written) >= sizeof(chain)) {
      break;
    }
    used += static_cast<std::size_t>(written);
  }

  log_line("[gfx] text: style %d size=%d chain=[%s]", style_count_,
           pixel_size, chain);
  return style_count_++;
}

bool TextRenderer::load_rare_fonts() {
#ifdef XMB_HEADLESS
  return false;
#else
  if (!pl_initialized_ || next_shared_ >= 4) return false;
  const int before = font_count_;
  init_shared_fonts();
  for (int style = 0; style < style_count_; ++style) {
    if (!styles_[style].rare) continue;
    for (int index = before; index < font_count_; ++index) (void)add_font_to_style(styles_[style], index);
  }
  return font_count_ > before;
#endif
}

int TextRenderer::select_font(Style& style, uint32_t codepoint) {
  for (int slot = 0; slot < style.font_count; ++slot) {
    const FT_Face face = fonts_[style.font_indices[slot]].face;
    if (FT_Get_Char_Index(face, codepoint) != 0) {
      return slot;
    }
  }
  if (style.rare && codepoint >= 0x1100 && load_rare_fonts()) return select_font(style, codepoint);
  return 0;
}

int TextRenderer::shape_line(int style_index, std::string_view utf8) {
  if (style_index < 0 || style_index >= style_count_ || utf8.empty() ||
      line_count_ >= kMaxLines) {
    log_line("[gfx] text: shape_line rejected (style=%d, lines=%d)",
             style_index, line_count_);
    return -1;
  }

  Style& style = styles_[style_index];

  const auto length = utf8.size();
  std::vector<uint32_t> codepoints;
  std::vector<int> byte_offsets;
  std::vector<int> slots;
  codepoints.reserve(length);
  byte_offsets.reserve(length + 1);
  slots.reserve(length);

  std::size_t offset = 0;
  while (offset < length) {
    uint32_t codepoint = 0;
    int bytes = 1;
    decode_utf8(utf8.data() + offset, codepoint, bytes);
    byte_offsets.push_back(static_cast<int>(offset));
    codepoints.push_back(codepoint);
    slots.push_back(select_font(style, codepoint));
    offset += static_cast<std::size_t>(bytes);
  }
  byte_offsets.push_back(static_cast<int>(offset));

  Line& line = lines_[line_count_];
  line.style = style_index;
  line.width = 0.0f;
  line.glyphs.clear();
  line.glyphs.reserve(codepoints.size());

  hb_buffer_t* buffer = hb_buffer_create();
  if (buffer == nullptr) {
    log_line("[gfx] text: hb_buffer_create failed");
    return -1;
  }

  float pen_x = 0.0f;
  std::size_t start = 0;
  while (start < codepoints.size()) {
    std::size_t end = start + 1;
    while (end < codepoints.size() && slots[end] == slots[start]) {
      ++end;
    }

    const int slot = slots[start];
    const int run_length = byte_offsets[end] - byte_offsets[start];

    hb_buffer_clear_contents(buffer);
    hb_buffer_add_utf8(buffer, utf8.data() + byte_offsets[start], run_length, 0,
                       run_length);
    hb_buffer_guess_segment_properties(buffer);
    FT_Activate_Size(style.sizes[slot]);  // HarfBuzz asks it for advances
    hb_shape(style.hb[slot], buffer, nullptr, 0);

    unsigned int glyph_count = 0;
    const hb_glyph_info_t* infos =
        hb_buffer_get_glyph_infos(buffer, &glyph_count);
    const hb_glyph_position_t* positions =
        hb_buffer_get_glyph_positions(buffer, &glyph_count);

    for (unsigned int index = 0; index < glyph_count; ++index) {
      const uint32_t glyph_id = infos[index].codepoint;
      const float advance =
          static_cast<float>(positions[index].x_advance) / 64.0f;
      const CachedGlyph* glyph = cached_glyph(style_index, slot, glyph_id);
      if (glyph != nullptr && glyph->has_bitmap) {
        const float glyph_x =
            pen_x + static_cast<float>(positions[index].x_offset) / 64.0f +
            static_cast<float>(glyph->bearing_x);
        const float glyph_y =
            -static_cast<float>(positions[index].y_offset) / 64.0f -
            static_cast<float>(glyph->bearing_y);
        line.glyphs.push_back(
            {glyph->u0, glyph->v0, glyph->u1, glyph->v1, glyph_x, glyph_y,
             static_cast<float>(glyph->width),
             static_cast<float>(glyph->height)});
      }
      pen_x += advance;
    }

    start = end;
  }

  hb_buffer_destroy(buffer);
  line.width = pen_x;
  line.letters = wait_x1_ > wait_x0_ ? sent_ + 1 : sent_;

  return line_count_++;
}

const TextRenderer::CachedGlyph* TextRenderer::cached_glyph(
    int style_index, int font_slot, uint32_t glyph_id) {
  const Style& style = styles_[style_index];
  const int font_index = style.font_indices[font_slot];
  const uint64_t key = (static_cast<uint64_t>(font_index) << 48) |
                       (static_cast<uint64_t>(style.pixel_size) << 32) |
                       static_cast<uint64_t>(glyph_id);

  const auto cached = glyph_cache_.find(key);
  if (cached != glyph_cache_.end()) {
    return &cached->second;
  }

  CachedGlyph glyph;
  rasterize_glyph(font_index, style.sizes[font_slot], glyph_id, glyph);
  const auto inserted = glyph_cache_.emplace(key, glyph);
  return &inserted.first->second;
}

bool TextRenderer::rasterize_glyph(int font_index, FT_Size size,
                                   uint32_t glyph_id, CachedGlyph& out) {
  out = {};

  FT_Face face = fonts_[font_index].face;
  if (FT_Activate_Size(size) != 0) {
    return false;
  }
  if (FT_Load_Glyph(face, glyph_id, FT_LOAD_RENDER | FT_LOAD_TARGET_NORMAL) !=
      0) {
    log_line("[gfx] text: FT_Load_Glyph(font=%s, gid=%u) failed",
             fonts_[font_index].label, glyph_id);
    return false;
  }

  const FT_GlyphSlot slot = face->glyph;
  out.bearing_x = slot->bitmap_left;
  out.bearing_y = slot->bitmap_top;

  const FT_Bitmap& bitmap = slot->bitmap;
  if (bitmap.width == 0 || bitmap.rows == 0) {
    return true;
  }
  if (bitmap.width > kMaxGlyphSize || bitmap.rows > kMaxGlyphSize) {
    log_line("[gfx] text: glyph %u too large (%dx%d)", glyph_id,
             bitmap.width, bitmap.rows);
    return false;
  }

  int atlas_x = 0;
  int atlas_y = 0;
  if (!allocate_region(bitmap.width + 2, bitmap.rows + 2, atlas_x, atlas_y)) {
    atlas_full_ = true;
    return false;
  }
  if (!upload_bitmap(bitmap, atlas_x, atlas_y)) {
    return false;
  }

  out.width = bitmap.width;
  out.height = bitmap.rows;
  out.u0 = static_cast<float>(atlas_x + 1) / static_cast<float>(kAtlasSize);
  out.v0 = static_cast<float>(atlas_y + 1) / static_cast<float>(kAtlasSize);
  out.u1 = static_cast<float>(atlas_x + 1 + bitmap.width) /
           static_cast<float>(kAtlasSize);
  out.v1 = static_cast<float>(atlas_y + 1 + bitmap.rows) /
           static_cast<float>(kAtlasSize);
  out.has_bitmap = true;
  return true;
}

bool TextRenderer::allocate_region(int width, int height, int& x, int& y) {
  if (width <= 0 || height <= 0 || width > kAtlasSize ||
      height > kAtlasSize) {
    return false;
  }

  if (shelf_x_ + width > kAtlasSize) {
    shelf_y_ += shelf_height_ + 1;
    shelf_x_ = 0;
    shelf_height_ = 0;
  }
  if (shelf_y_ + height > kAtlasSize) {
    return false;
  }

  x = shelf_x_;
  y = shelf_y_;
  shelf_x_ += width + 1;
  shelf_height_ = std::max(shelf_height_, height);
  return true;
}

bool TextRenderer::upload_bitmap(const FT_Bitmap& bitmap, int atlas_x,
                                 int atlas_y) {
  const int width = bitmap.width;
  const int height = bitmap.rows;
  if (bitmap.pitch < 0) {
    log_line("[gfx] text: negative FT_Bitmap pitch is not supported");
    return false;
  }

  if (wait_x1_ > wait_x0_ && wait_y_ != atlas_y) send_letters();  // a new shelf
  if (wait_x1_ == wait_x0_) {
    wait_x0_ = atlas_x;
    wait_y_ = atlas_y;
    wait_height_ = 0;
  }
  wait_x1_ = atlas_x + width + 2;
  wait_height_ = std::max(wait_height_, height + 2);

  constexpr std::size_t row_stride = kAtlasSize;
  unsigned char* staging = upload_buffer_.data() + atlas_x;

  for (int row = 0; row < height; ++row) {
    const unsigned char* source =
        static_cast<const unsigned char*>(bitmap.buffer) +
        static_cast<std::ptrdiff_t>(row) * bitmap.pitch;
    unsigned char* destination =
        staging + static_cast<std::size_t>(row + 1) * row_stride + 1;

    if (bitmap.pixel_mode == FT_PIXEL_MODE_GRAY) {
      std::memcpy(destination, source, static_cast<std::size_t>(width));
    } else if (bitmap.pixel_mode == FT_PIXEL_MODE_MONO) {
      for (int column = 0; column < width; ++column) {
        const unsigned char mask =
            static_cast<unsigned char>(0x80u >> (column & 7));
        destination[column] =
            (source[column >> 3] & mask) != 0 ? 255 : 0;
      }
    } else {
      if (!warned_pixel_mode_) {
        log_line("[gfx] text: unsupported FT bitmap pixel mode %d",
                 bitmap.pixel_mode);
        warned_pixel_mode_ = true;
      }
      return false;
    }
  }

  return true;
}

void TextRenderer::send_letters() {
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, atlas_);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, kAtlasSize);
  glTexSubImage2D(GL_TEXTURE_2D, 0, wait_x0_, wait_y_, wait_x1_ - wait_x0_,
                  wait_height_, GL_RED, GL_UNSIGNED_BYTE,
                  upload_buffer_.data() + wait_x0_);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
  std::memset(upload_buffer_.data(), 0,
              static_cast<std::size_t>(wait_height_) * kAtlasSize);
  wait_x0_ = wait_x1_ = wait_height_ = 0;
  ++sent_;
  ++uploads_;
}

void TextRenderer::new_frame() {
  if (ready() && wait_x1_ > wait_x0_) send_letters();
  uploads_ = 0;
}

bool TextRenderer::line_ready(int line) {
  if (line < 0 || line >= line_count_) return false;
  // Signed, as the count may start again from zero.
  if (static_cast<int>(lines_[line].letters - sent_) <= 0) return true;
  if (uploads_ >= kMaxUploads) return false;
  send_letters();
  return true;
}

void TextRenderer::begin(int drawable_width, int drawable_height) {
  if (!ready() || batch_ == nullptr || drawable_width <= 0 ||
      drawable_height <= 0) {
    return;
  }

  glUseProgram(program_);
  glUniform2f(viewport_location_, static_cast<float>(drawable_width),
              static_cast<float>(drawable_height));
  glUniform1i(atlas_location_, 0);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, atlas_);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  batch_->begin();
}

void TextRenderer::draw_line(int line, float x, float baseline, float scale,
                             float r, float g, float b, float a) {
  if (line < 0 || line >= line_count_ || batch_ == nullptr) {
    return;
  }

  for (const LineGlyph& glyph : lines_[line].glyphs) {
    batch_->add_quad(x + glyph.x * scale, baseline + glyph.y * scale,
                     glyph.width * scale, glyph.height * scale, glyph.u0,
                     glyph.v0, glyph.u1, glyph.v1, r, g, b, a);
  }
}

void TextRenderer::end() {
  if (batch_ == nullptr) {
    return;
  }
  batch_->flush();
  glBindTexture(GL_TEXTURE_2D, 0);
  glDisable(GL_BLEND);
}
