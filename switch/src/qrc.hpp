// Sony QRCC/QRCF archive reader (the container of lines.qrc). Only what the
// wave needs: the user supplies the archive, the engine reads its files at
// startup and never writes or ships them.
#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace openxmb::switch_port {

class qrc_archive {
 public:
  // Reads and inflates `path`. On failure `error` says why and the archive is
  // left empty.
  static bool load(const std::string& path, qrc_archive& out,
                   std::string& error);

  [[nodiscard]] bool contains(std::string_view id) const;
  // Empty when missing (callers check contains() first).
  [[nodiscard]] std::span<const std::uint8_t> file(std::string_view id) const;
  [[nodiscard]] std::string text(std::string_view id) const;
  [[nodiscard]] const std::vector<std::string>& ids() const { return order_; }
  [[nodiscard]] bool empty() const { return order_.empty(); }

 private:
  struct entry {
    std::uint32_t offset = 0;
    std::uint32_t size = 0;
  };

  static bool parse(std::vector<std::uint8_t> bytes, qrc_archive& out,
                    std::string& error);

  std::vector<std::uint8_t> bytes_;
  std::unordered_map<std::string, entry> files_;
  std::vector<std::string> order_;
};

}  // namespace openxmb::switch_port
