#include "image_file.hpp"

#include <csetjmp>
#include <cstring>
#include <vector>

#include <jpeglib.h>
#include <png.h>

// Both libraries report errors with longjmp. Every function that calls them
// therefore sets its own return point and has nothing to destroy.

namespace xmb {
namespace {

constexpr std::size_t kBuffer = 64u << 10;  // the card dislikes small reads

struct JpegError {
  jpeg_error_mgr base;
  std::jmp_buf jump;
};
[[noreturn]] void jpeg_failed(j_common_ptr info) {
  std::longjmp(reinterpret_cast<JpegError*>(info->err)->jump, 1);
}
void jpeg_quiet(j_common_ptr) {}
void png_quiet(png_structp, png_const_charp) {}

}  // namespace

struct ImageFile::Impl {
  std::FILE* file = nullptr;
  std::vector<char> buffer;
  png_structp png = nullptr;
  png_infop info = nullptr;
  jpeg_decompress_struct jpeg{};
  JpegError error{};
  bool is_jpeg = false;
  bool started = false;
  int factor = 1;

  bool open_png(int& width, int& height) {
    png = png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, png_quiet);
    if (png == nullptr) return false;
    info = png_create_info_struct(png);
    if (info == nullptr) return false;
    if (setjmp(png_jmpbuf(png))) return false;
    png_init_io(png, file);
    png_read_info(png, info);
    width = static_cast<int>(png_get_image_width(png, info));
    height = static_cast<int>(png_get_image_height(png, info));
    if (png_get_interlace_type(png, info) != PNG_INTERLACE_NONE) return false;
    png_set_expand(png);
    png_set_strip_16(png);
    png_set_gray_to_rgb(png);
    png_set_filler(png, 0xFF, PNG_FILLER_AFTER);
    png_read_update_info(png, info);
    return png_get_rowbytes(png, info) == static_cast<std::size_t>(width) * 4u;
  }

  bool open_jpeg(int& width, int& height) {
    jpeg.err = jpeg_std_error(&error.base);
    error.base.error_exit = jpeg_failed;
    error.base.output_message = jpeg_quiet;
    if (setjmp(error.jump)) return false;
    jpeg_create_decompress(&jpeg);
    is_jpeg = true;
    jpeg_stdio_src(&jpeg, file);
    jpeg_read_header(&jpeg, TRUE);
    if (jpeg.jpeg_color_space == JCS_CMYK || jpeg.jpeg_color_space == JCS_YCCK) return false;
    width = static_cast<int>(jpeg.image_width);
    height = static_cast<int>(jpeg.image_height);
    jpeg.out_color_space = JCS_EXT_RGBA;
    return true;
  }

  bool shrink_jpeg(int by, int& width, int& height) {
    if (setjmp(error.jump)) return false;
    jpeg.scale_num = 1;
    jpeg.scale_denom = static_cast<unsigned>(by);
    jpeg_calc_output_dimensions(&jpeg);
    width = static_cast<int>(jpeg.output_width);
    height = static_cast<int>(jpeg.output_height);
    return true;
  }

  bool next_png(std::uint8_t* rgba) {
    if (setjmp(png_jmpbuf(png))) return false;
    png_read_row(png, rgba, nullptr);
    return true;
  }

  bool next_jpeg(std::uint8_t* rgba) {
    if (setjmp(error.jump)) return false;
    if (!started) {
      started = true;
      jpeg_start_decompress(&jpeg);
    }
    JSAMPROW row = rgba;
    return jpeg_read_scanlines(&jpeg, &row, 1) == 1;
  }

  ~Impl() {
    if (png != nullptr) png_destroy_read_struct(&png, info != nullptr ? &info : nullptr, nullptr);
    if (is_jpeg) jpeg_destroy_decompress(&jpeg);
    if (file != nullptr) std::fclose(file);
  }
};

ImageFile::ImageFile() = default;
ImageFile::~ImageFile() = default;

bool ImageFile::open(const char* path) {
  impl_ = std::make_unique<Impl>();
  impl_->buffer.resize(kBuffer);
  impl_->file = std::fopen(path, "rb");
  if (impl_->file == nullptr) return false;
  std::setvbuf(impl_->file, impl_->buffer.data(), _IOFBF, impl_->buffer.size());
  std::uint8_t head[4]{};
  if (std::fread(head, 1, sizeof(head), impl_->file) != sizeof(head)) return false;
  std::rewind(impl_->file);
  const bool png = std::memcmp(head, "\x89PNG", 4) == 0;
  if (!png && (head[0] != 0xFF || head[1] != 0xD8)) return false;
  const bool good = png ? impl_->open_png(width_, height_) : impl_->open_jpeg(width_, height_);
  return good && width_ > 0 && height_ > 0 && width_ <= 16384 && height_ <= 16384;
}

bool ImageFile::shrink(int factor) {
  return impl_->is_jpeg && !impl_->started && impl_->shrink_jpeg(factor, width_, height_);
}

bool ImageFile::next(std::uint8_t* rgba) {
  return impl_->is_jpeg ? impl_->next_jpeg(rgba) : impl_->next_png(rgba);
}

namespace {

bool write_rows(png_structp png, png_infop info, std::FILE* file, int width, int height, const std::uint8_t* rgba) {
  if (setjmp(png_jmpbuf(png))) return false;
  png_init_io(png, file);
  png_set_compression_level(png, 2);
  png_set_filter(png, PNG_FILTER_TYPE_BASE, PNG_FILTER_SUB);
  png_set_IHDR(png, info, static_cast<png_uint_32>(width), static_cast<png_uint_32>(height), 8, PNG_COLOR_TYPE_RGBA,
               PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
  png_write_info(png, info);
  for (int y = 0; y < height; ++y) {
    png_write_row(png, rgba + static_cast<std::size_t>(y) * static_cast<std::size_t>(width) * 4u);
  }
  png_write_end(png, info);
  return true;
}

}  // namespace

bool write_png(const std::string& path, int width, int height, const std::uint8_t* rgba) {
  std::vector<char> buffer(kBuffer);
  std::FILE* file = std::fopen(path.c_str(), "wb");
  if (file == nullptr) return false;
  std::setvbuf(file, buffer.data(), _IOFBF, buffer.size());
  png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, png_quiet);
  png_infop info = png != nullptr ? png_create_info_struct(png) : nullptr;
  bool good = info != nullptr && write_rows(png, info, file, width, height, rgba);
  if (png != nullptr) png_destroy_write_struct(&png, info != nullptr ? &info : nullptr);
  good = std::fclose(file) == 0 && good;
  if (!good) std::remove(path.c_str());
  return good;
}

}  // namespace xmb
