#include "qrc.hpp"

#include <cstdio>
#include <cstring>
#include <set>

extern "C" {
#include "puff.h"
}

namespace openxmb::switch_port {
namespace {

constexpr std::uint32_t be32(std::span<const std::uint8_t> d, std::size_t o) {
  return (static_cast<std::uint32_t>(d[o]) << 24) |
         (static_cast<std::uint32_t>(d[o + 1]) << 16) |
         (static_cast<std::uint32_t>(d[o + 2]) << 8) |
         static_cast<std::uint32_t>(d[o + 3]);
}

bool read_file(const std::string& path, std::vector<std::uint8_t>& out,
               std::string& error) {
  std::FILE* f = std::fopen(path.c_str(), "rb");
  if (f == nullptr) {
    error = "cannot open " + path;
    return false;
  }
  if (std::fseek(f, 0, SEEK_END) != 0) {
    std::fclose(f);
    error = "cannot seek " + path;
    return false;
  }
  const long size = std::ftell(f);
  if (size <= 0 || size > (64L << 20)) {
    std::fclose(f);
    error = "bad size " + std::to_string(size);
    return false;
  }
  std::rewind(f);
  out.resize(static_cast<std::size_t>(size));
  const std::size_t got = std::fread(out.data(), 1, out.size(), f);
  std::fclose(f);
  if (got != out.size()) {
    error = "short read " + path;
    return false;
  }
  return true;
}

std::string cstr(std::span<const std::uint8_t> d, std::size_t o,
                 std::size_t limit) {
  std::string s;
  if (o >= limit) {
    return s;
  }
  while (o < limit && d[o] != 0) {
    s.push_back(static_cast<char>(d[o]));
    ++o;
  }
  return s;
}

}  // namespace

bool qrc_archive::load(const std::string& path, qrc_archive& out,
                       std::string& error) {
  std::vector<std::uint8_t> bytes;
  if (!read_file(path, bytes, error)) {
    return false;
  }
  return parse(std::move(bytes), out, error);
}

bool qrc_archive::parse(std::vector<std::uint8_t> bytes, qrc_archive& out,
                        std::string& error) {
  out = {};
  if (bytes.size() >= 8 && std::memcmp(bytes.data(), "QRCC", 4) == 0) {
    const std::uint32_t inflated_size = be32(bytes, 4);
    if (inflated_size == 0 || inflated_size > (256U << 20)) {
      error = "QRCC: bad uncompressed size";
      return false;
    }
    // The payload is a zlib stream (RFC 1950): two header bytes, deflate
    // data, then an Adler-32. puff() reads raw deflate, so skip the header.
    std::size_t payload = 8;
    std::size_t payload_size = bytes.size() - 8;
    if (payload_size >= 2) {
      const unsigned cmf = bytes[payload];
      const unsigned flg = bytes[payload + 1];
      if ((cmf & 0x0f) == 8 && ((cmf << 8) | flg) % 31 == 0 &&
          (flg & 0x20) == 0) {
        payload += 2;
        payload_size -= 2;
      }
    }
    std::vector<std::uint8_t> inflated(inflated_size);
    unsigned long dest_len = inflated_size;
    unsigned long src_len = static_cast<unsigned long>(payload_size);
    const int rc =
        puff(inflated.data(), &dest_len, bytes.data() + payload, &src_len);
    if (rc != 0) {
      error = "QRCC: inflate error " + std::to_string(rc);
      return false;
    }
    inflated.resize(dest_len);
    bytes = std::move(inflated);
  }
  if (bytes.size() < 0x38 || std::memcmp(bytes.data(), "QRCF", 4) != 0) {
    error = "not a QRC container";
    return false;
  }

  const std::uint32_t tree_off = be32(bytes, 8);
  const std::uint32_t ids_off = be32(bytes, 0x10);
  const std::uint32_t names_off = be32(bytes, 0x18);
  const std::uint32_t data_off = be32(bytes, 0x30);

  std::set<std::uint32_t> seen;
  struct walker {
    std::span<const std::uint8_t> d;
    std::uint32_t tree_off;
    std::uint32_t ids_off;
    std::uint32_t names_off;
    std::uint32_t data_off;
    std::string* error;
    qrc_archive* out;
    std::set<std::uint32_t>* seen;

    bool run(std::int64_t rel, int depth) {
      if (depth > 64) {
        *error = "qrc: tree too deep";
        return false;
      }
      while (rel != -1) {
        const auto rel_u = static_cast<std::uint32_t>(rel);
        if (tree_off + rel_u + 24 > d.size()) {
          *error = "qrc: tree node out of range";
          return false;
        }
        const std::uint32_t o = tree_off + rel_u;
        if (!seen->insert(o).second) {
          *error = "qrc: tree links loop";
          return false;
        }
        const std::uint32_t name = be32(d, o);
        const std::uint32_t nattr = be32(d, o + 4);
        const auto next = static_cast<std::int32_t>(be32(d, o + 16));
        const auto first = static_cast<std::int32_t>(be32(d, o + 20));
        std::string id;
        bool has_src = false;
        std::uint32_t off = 0;
        std::uint32_t size = 0;
        for (std::uint32_t i = 0; i < nattr; ++i) {
          const std::size_t ao = o + 28 + 16ULL * i;
          if (ao + 16 > d.size()) {
            *error = "qrc: attribute out of range";
            return false;
          }
          const std::string an =
              cstr(d, names_off + be32(d, ao), d.size());
          if (an == "id") {
            const std::size_t at = ids_off + be32(d, ao + 8);
            if (at + 4 < d.size()) {
              id = cstr(d, at + 4, d.size());
            }
          } else if (an == "src") {
            has_src = true;
            off = be32(d, ao + 8);
            size = be32(d, ao + 12);
          }
        }
        const bool is_file =
            cstr(d, names_off + name, d.size()) == "file";
        if (is_file && has_src && !id.empty()) {
          if (static_cast<std::uint64_t>(data_off) + off + size > d.size()) {
            *error = "qrc: payload out of range";
            return false;
          }
          out->files_[id] = {data_off + off, size};
          out->order_.push_back(id);
        }
        if (first != -1 && !run(first, depth + 1)) {
          return false;
        }
        rel = next;
      }
      return true;
    }
  };
  walker w{bytes, tree_off, ids_off, names_off, data_off, &error, &out, &seen};
  if (!w.run(0, 0)) {
    out = {};
    return false;
  }
  out.bytes_ = std::move(bytes);
  if (out.order_.empty()) {
    error = "qrc: no files";
    out = {};
    return false;
  }
  return true;
}

bool qrc_archive::contains(std::string_view id) const {
  return files_.find(std::string(id)) != files_.end();
}

std::span<const std::uint8_t> qrc_archive::file(std::string_view id) const {
  const auto it = files_.find(std::string(id));
  if (it == files_.end()) {
    return {};
  }
  return std::span<const std::uint8_t>(bytes_.data() + it->second.offset,
                                       it->second.size);
}

std::string qrc_archive::text(std::string_view id) const {
  const auto f = file(id);
  return std::string(reinterpret_cast<const char*>(f.data()), f.size());
}

}  // namespace openxmb::switch_port
