// See rsx_cg.hpp. Port of moyou's rsx/cgbinary.cpp + rsx/glsl.cpp (MIT).
#include "rsx_cg.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <unordered_map>

namespace openxmb::switch_port::rsx {
namespace {

constexpr std::uint32_t cg_c = 2178;

// ---------------------------------------------------------------- byte access
std::uint32_t be32(std::span<const std::uint8_t> d, std::size_t o) {
  if (o + 4 > d.size()) {
    throw format_error("CgBinary: read past end of data");
  }
  return (static_cast<std::uint32_t>(d[o]) << 24) |
         (static_cast<std::uint32_t>(d[o + 1]) << 16) |
         (static_cast<std::uint32_t>(d[o + 2]) << 8) |
         static_cast<std::uint32_t>(d[o + 3]);
}

std::uint32_t be16(std::span<const std::uint8_t> d, std::size_t o) {
  if (o + 2 > d.size()) {
    throw format_error("CgBinary: read past end of data");
  }
  return (static_cast<std::uint32_t>(d[o]) << 8) |
         static_cast<std::uint32_t>(d[o + 1]);
}

// Fragment program microcode words are stored with their 16-bit halves swapped.
std::uint32_t fpword(std::span<const std::uint8_t> uc, std::size_t o) {
  const std::uint32_t v = be32(uc, o);
  return (v << 16) | (v >> 16);
}

std::string cstr(std::span<const std::uint8_t> d, std::size_t o) {
  if (o == 0 || o >= d.size()) {
    return {};
  }
  std::size_t e = o;
  while (e < d.size() && d[e] != 0) {
    ++e;
  }
  if (e >= d.size()) {
    throw format_error("CgBinary: unterminated string");
  }
  std::string s;
  s.reserve(e - o);
  for (std::size_t i = o; i < e; ++i) {
    s.push_back(static_cast<char>(d[i]));
  }
  return s;
}

constexpr std::uint32_t bits(std::uint32_t v, int lo, int n) {
  return (v >> lo) & ((1U << n) - 1U);
}

float as_float(std::uint32_t u) {
  float f = 0.0F;
  std::memcpy(&f, &u, sizeof(f));
  return f;
}

// ------------------------------------------------------------------- tables
constexpr std::array<const char*, 26> vp_vec{
    "NOP", "MOV", "MUL", "ADD", "MAD", "DP3", "DPH", "DP4", "DST",
    "MIN", "MAX", "SLT", "SGE", "ARL", "FRC", "FLR", "SEQ", "SFL",
    "SGT", "SLE", "SNE", "STR", "SSG", "?17", "?18", "TXL"};

constexpr std::array<const char*, 21> vp_sca{
    "NOP", "MOV", "RCP", "RCC", "RSQ", "EXP", "LOG", "LIT", "BRA", "BRI", "CAL",
    "CLI", "RET", "LG2", "EX2", "SIN", "COS", "BRB", "CLB", "PSH", "POP"};

constexpr std::array<const char*, 16> vp_in{"ATTR0",  "ATTR1",  "ATTR2",
                                             "ATTR3",  "ATTR4",  "ATTR5",
                                             "ATTR6",  "ATTR7",  "ATTR8",
                                             "ATTR9",  "ATTR10", "ATTR11",
                                             "ATTR12", "ATTR13", "ATTR14",
                                             "ATTR15"};

constexpr std::array<const char*, 16> vp_out{
    "HPOS",      "COL0",      "COL1",      "BFC0",     "BFC1",
    "FOGC",      "PSIZE",     "TEXCOORD0", "TEXCOORD1", "TEXCOORD2",
    "TEXCOORD3", "TEXCOORD4", "TEXCOORD5", "TEXCOORD6", "TEXCOORD7",
    "TEXCOORD8"};

constexpr std::array<const char*, 70> fp_ops{
    "NOP",  "MOV",  "MUL",  "ADD",  "MAD",  "DP3",  "DP4",   "DST",  "MIN",
    "MAX",  "SLT",  "SGE",  "SLE",  "SGT",  "SNE",  "SEQ",   "FRC",  "FLR",
    "KIL",  "PK4",  "UP4",  "DDX",  "DDY",  "TEX",  "TXP",   "TXD",  "RCP",
    "RSQ",  "EX2",  "LG2",  "LIT",  "LRP",  "STR",  "SFL",   "COS",  "SIN",
    "PK2",  "UP2",  "POW",  "PKB",  "UPB",  "PK16", "UP16",  "BEM",  "PKG",
    "UPG",  "DP2A", "TXL",  "?48",  "TXB",  "?50",  "TEXBEM","TXPBEM","BEMLUM",
    "REFL", "TIMESWTEX", "DP2", "NRM", "DIV", "DIVSQ", "LIF", "FENCT",
    "FENCB", "?63", "BRK", "CAL", "IFE", "LOOP", "REP", "RET"};

constexpr std::array<const char*, 15> fp_in{
    "WPOS", "COL0", "COL1", "FOGC", "TEX0", "TEX1", "TEX2", "TEX3",
    "TEX4", "TEX5", "TEX6", "TEX7", "TEX8", "TEX9", "SSA"};

constexpr std::array<float, 8> fp_scale{1.0F,  2.0F,  4.0F,  8.0F,
                                        1.0F,  0.5F,  0.25F, 0.125F};

constexpr const char* c_swz = "xyzw";

bool is_vp_flow(std::string_view op) {
  return op == "BRA" || op == "BRI" || op == "CAL" || op == "CLI" ||
         op == "RET" || op == "BRB" || op == "CLB" || op == "PSH" ||
         op == "POP";
}

bool is_fp_flow(std::string_view op) {
  return op == "IFE" || op == "LOOP" || op == "REP" || op == "BRK" ||
         op == "CAL" || op == "RET";
}

std::optional<std::string> fp_in_res(std::string_view r) {
  if (r == "WPOS") {
    return "WPOS";
  }
  if (r == "COL0") {
    return "COLOR0";
  }
  if (r == "COL1") {
    return "COLOR1";
  }
  if (r == "FOGC") {
    return "FOGCOORD";
  }
  if (r.size() == 4 && r[0] == 'T' && r[1] == 'E' && r[2] == 'X' &&
      r[3] >= '0' && r[3] <= '9') {
    return std::string("TEXCOORD") + r[3];
  }
  return std::nullopt;
}

int type_width(std::int32_t t) {
  switch (t) {
    case 1045:
    case 1091:
    case 1031:
      return 1;
    case 1046:
    case 1032:
      return 2;
    case 1047:
    case 1033:
      return 3;
    default:
      return 4;
  }
}

int type_rows(std::int32_t t) {
  switch (t) {
    case 1061:
    case 1062:
    case 1063:
    case 1064:
      return 4;
    case 1057:
    case 1058:
    case 1059:
    case 1060:
      return 3;
    default:
      return 1;
  }
}

std::string cg_res_name(std::uint32_t res, std::int32_t idx) {
  if (res == cg_c) {
    return "c[" + std::to_string(idx) + "]";
  }
  if (res >= 2048 && res <= 2063) {
    return "TEXUNIT" + std::to_string(res - 2048);
  }
  if (res >= 2113 && res <= 2128) {
    return "ATTR" + std::to_string(res - 2113);
  }
  if (res >= 3220 && res <= 3227) {
    return "TEXCOORD" + std::to_string(res - 3220);
  }
  switch (res) {
    case 2243:
      return "HPOS";
    case 2245:
      return "COL0";
    case 2757:
      return "COLOR0";
    case 2758:
      return "COLOR1";
    case 2369:
      return "PSIZE";
    case 2373:
      return "POSITION0";
    case 2241:
      return "FOGCOORD";
    case 3239:
      return "WPOS";
    case 3256:
      return "(embedded)";
    default:
      return "res" + std::to_string(res) + "[" + std::to_string(idx) + "]";
  }
}

using varying_map = std::map<std::string, std::string>;

varying_map varying_by_res(const program& prog, std::int32_t direction) {
  varying_map m;
  for (const parameter& p : prog.params) {
    if (p.variability == 4101 && p.direction == direction) {
      m[cg_res_name(static_cast<std::uint32_t>(p.resource), p.res_index)] =
          p.name;
    }
  }
  return m;
}

// --------------------------------------------------------------- number text
// printf("%.<p>g") with the JS toExponential/toFixed behaviour of rsx.js.
std::string fmt_g(float value, int p) {
  if (std::isnan(value)) {
    return "nan";
  }
  if (!std::isfinite(value)) {
    return value > 0.0F ? "inf" : "-inf";
  }
  if (value == 0.0F) {
    return std::signbit(value) ? "-0" : "0";
  }
  // Normalise the value through the same round trip the control word does,
  // then let printf produce p significant digits. JavaScript's matching
  // toExponential/toFixed pair yields the same digits for these ranges.
  std::array<char, 64> buf{};
  std::snprintf(buf.data(), buf.size(), "%.*g", p, static_cast<double>(value));
  std::string s(buf.data());
  if (s.find('.') == std::string::npos && s.find('e') == std::string::npos) {
    s += ".0";
  }
  return s;
}

std::string flit(float value) {
  if (std::isnan(value)) {
    return "0.0";
  }
  std::string s = fmt_g(value, 9);
  if (s.find("inf") != std::string::npos) {
    return value > 0.0F ? "3.4e38" : "-3.4e38";
  }
  if (s.find('.') == std::string::npos && s.find('e') == std::string::npos) {
    s += ".0";
  }
  return s;
}

std::string ident(std::string_view name) {
  std::string s(name);
  for (char& c : s) {
    const bool keep = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') ||
                      (c >= 'a' && c <= 'z') || c == '_';
    if (!keep) {
      c = '_';
    }
  }
  const std::size_t b = s.find_first_not_of('_');
  if (b == std::string::npos) {
    return "unnamed";
  }
  std::size_t e = s.size() - 1;
  while (s[e] == '_') {
    --e;
  }
  return s.substr(b, e - b + 1);
}

std::string swz(const std::array<int, 4>& s) {
  std::string out;
  out.reserve(4);
  for (int c : s) {
    out.push_back(c_swz[c]);
  }
  return out;
}

std::string vec4lit(const std::array<float, 4>& values) {
  return "vec4(" + flit(values[0]) + ", " + flit(values[1]) + ", " +
         flit(values[2]) + ", " + flit(values[3]) + ")";
}

std::string glsl_type(std::int32_t t) {
  switch (t) {
    case 1045:
    case 1091:
    case 1031:
      return "float";
    case 1046:
    case 1032:
      return "vec2";
    case 1047:
    case 1033:
      return "vec3";
    case 1048:
    case 1034:
      return "vec4";
    case 1064:
      return "mat4";
    default:
      return "vec4";
  }
}

std::string sampler_type(std::int32_t t) {
  return t == 1067 ? "sampler3D" : t == 1069 ? "samplerCube" : "sampler2D";
}

std::vector<std::string> header(bool gl330, bool fp) {
  if (gl330) {
    return {"#version 330 core"};
  }
  std::vector<std::string> h{"#version 300 es", "precision highp float;",
                             "precision highp int;"};
  if (fp) {
    h.push_back("precision highp sampler2D;");
  }
  return h;
}

// ------------------------------------------------------------------ decode
struct source {
  enum class kind { temp, in, constant, bad } k = kind::bad;
  bool fp16 = false;
  int reg = 0;
  std::array<int, 4> swz{0, 1, 2, 3};
  bool neg = false;
  bool abs = false;
  int pmod = 0;
  std::string in_reg;
  bool indexed = false;
  int addr_reg = 0;
  int addr_swz = 0;
};

struct dest {
  enum class kind { out, temp, cc, addr } k = kind::temp;
  int value = 0;
};

struct instruction {
  int index = 0;
  int offset = 0;
  std::string vec_op;
  std::string sca_op;
  std::string op;
  std::array<source, 3> srcs;
  std::array<dest, 3> vec_dst;
  int vec_dst_count = 0;
  std::array<dest, 3> sca_dst;
  int sca_dst_count = 0;
  std::string vmask;
  std::string smask;
  std::string mask;
  bool sat = false;
  bool end = false;
  bool has_dst = false;
  bool set_cc = false;
  bool has_const = false;
  bool cond_reg = false;
  int tex = 0;
  int cond = 7;
  int cc_sel = 0;
  int cc_reg = 0;
  int prec = 0;
  int scale = 0;
  int dst_reg = 0;
  char dst_file = 'R';
  std::array<int, 4> cond_swz{0, 1, 2, 3};
  std::array<int, 4> cc_swz{0, 1, 2, 3};
  std::array<float, 4> konst{0.0F, 0.0F, 0.0F, 0.0F};
  std::string const_name;
};

std::vector<instruction> decode_vp(const program& prog) {
  const auto uc = prog.ucode;
  if (uc.size() % 4 != 0) {
    throw format_error("VP ucode size is not a multiple of 4");
  }
  std::vector<instruction> insts;
  for (std::size_t i = 0; i < uc.size() / 16; ++i) {
    const std::uint32_t d0 = be32(uc, 16 * i);
    const std::uint32_t d1 = be32(uc, 16 * i + 4);
    const std::uint32_t d2 = be32(uc, 16 * i + 8);
    const std::uint32_t d3 = be32(uc, 16 * i + 12);
    const std::array<std::uint32_t, 3> src_raw{
        bits(d2, 23, 9) | (bits(d1, 0, 8) << 9), bits(d2, 6, 17),
        bits(d3, 21, 11) | (bits(d2, 0, 6) << 11)};
    const std::array<bool, 3> absf{bits(d0, 21, 1) != 0, bits(d0, 22, 1) != 0,
                                   bits(d0, 23, 1) != 0};
    instruction ins;
    ins.index = static_cast<int>(i);
    for (int k = 0; k < 3; ++k) {
      const std::uint32_t s = src_raw[k];
      const std::uint32_t rt = bits(s, 0, 2);
      source src;
      src.k = rt == 1   ? source::kind::temp
              : rt == 2 ? source::kind::in
              : rt == 3 ? source::kind::constant
                        : source::kind::bad;
      src.reg = rt == 1   ? static_cast<int>(bits(s, 2, 6))
                : rt == 2 ? static_cast<int>(bits(d1, 8, 4))
                          : static_cast<int>(bits(d1, 12, 10));
      src.swz = {static_cast<int>(bits(s, 14, 2)),
                 static_cast<int>(bits(s, 12, 2)),
                 static_cast<int>(bits(s, 10, 2)),
                 static_cast<int>(bits(s, 8, 2))};
      src.neg = bits(s, 16, 1) != 0;
      src.abs = absf[static_cast<std::size_t>(k)];
      src.indexed = bits(d3, 1, 1) != 0;
      src.addr_reg = static_cast<int>(bits(d0, 24, 1));
      src.addr_swz = static_cast<int>(bits(d0, 0, 2));
      ins.srcs[static_cast<std::size_t>(k)] = src;
    }
    const std::uint32_t vo = bits(d1, 22, 5);
    const std::uint32_t so = bits(d1, 27, 5);
    ins.vec_op = vo < vp_vec.size() ? vp_vec[vo] : "?";
    ins.sca_op = so < vp_sca.size() ? vp_sca[so] : "?";
    for (int c = 0; c < 4; ++c) {
      if (bits(d3, 16 - c, 1) != 0) {
        ins.vmask.push_back(c_swz[c]);
      }
      if (bits(d3, 20 - c, 1) != 0) {
        ins.smask.push_back(c_swz[c]);
      }
    }
    const bool vec_result = bits(d0, 30, 1) != 0;
    const std::uint32_t dst_out = bits(d3, 2, 5);
    const bool cc_upd = bits(d0, 14, 1) != 0 || bits(d0, 29, 1) != 0;
    const int cc_sel = static_cast<int>(bits(d0, 25, 1));
    const auto dsts = [&](bool is_sca) {
      std::array<dest, 3> out{};
      int count = 0;
      const std::uint32_t tmp =
          is_sca ? bits(d3, 7, 6) : bits(d0, 15, 6);
      const bool is_res = is_sca ? !vec_result : vec_result;
      if (is_res && dst_out != 0x1f) {
        if (dst_out >= vp_out.size()) {
          throw format_error("VP: invalid output register");
        }
        out[static_cast<std::size_t>(count++)] = {dest::kind::out,
                                                  static_cast<int>(dst_out)};
      }
      if (tmp != 0x3f) {
        const dest::kind kind =
            (!is_sca && ins.vec_op == "ARL") ? dest::kind::addr
                                             : dest::kind::temp;
        out[static_cast<std::size_t>(count++)] = {kind,
                                                  static_cast<int>(tmp)};
      }
      if (cc_upd) {
        out[static_cast<std::size_t>(count++)] = {dest::kind::cc, cc_sel};
      }
      return std::pair{out, count};
    };
    auto [vec_dst, vec_count] = dsts(false);
    ins.vec_dst = vec_dst;
    ins.vec_dst_count = vec_count;
    auto [sca_dst, sca_count] = dsts(true);
    ins.sca_dst = sca_dst;
    ins.sca_dst_count = sca_count;
    ins.sat = bits(d0, 26, 1) != 0;
    ins.tex = static_cast<int>(bits(d2, 8, 2));
    ins.cond = bits(d0, 13, 1) != 0 ? static_cast<int>(bits(d0, 10, 3)) : 7;
    ins.cc_sel = cc_sel;
    ins.cc_swz = {static_cast<int>(bits(d0, 8, 2)),
                  static_cast<int>(bits(d0, 6, 2)),
                  static_cast<int>(bits(d0, 4, 2)),
                  static_cast<int>(bits(d0, 2, 2))};
    ins.end = bits(d3, 0, 1) != 0;
    insts.push_back(std::move(ins));
    if (bits(d3, 0, 1) != 0) {
      break;
    }
  }
  return insts;
}

std::vector<instruction> decode_fp(const program& prog) {
  std::unordered_map<std::uint32_t, std::string> emb;
  for (const parameter& p : prog.params) {
    for (std::uint32_t o : p.embedded) {
      emb[o] = p.name;
    }
  }
  const auto uc = prog.ucode;
  std::vector<instruction> insts;
  std::size_t off = 0;
  while (off + 16 <= uc.size()) {
    const std::uint32_t dst = fpword(uc, off);
    const std::array<std::uint32_t, 3> s{fpword(uc, off + 4),
                                         fpword(uc, off + 8),
                                         fpword(uc, off + 12)};
    const std::uint32_t opcode = bits(dst, 24, 6) | (bits(s[1], 31, 1) << 6);
    instruction ins;
    ins.offset = static_cast<int>(off);
    ins.op = opcode < fp_ops.size() ? fp_ops[opcode]
                                    : "?" + std::to_string(opcode);
    ins.has_const =
        !is_fp_flow(ins.op) &&
        (bits(s[0], 0, 2) == 2 || bits(s[1], 0, 2) == 2 ||
         bits(s[2], 0, 2) == 2);
    if (ins.has_const) {
      for (int k = 0; k < 4; ++k) {
        ins.konst[static_cast<std::size_t>(k)] =
            as_float(fpword(uc, off + 16 + 4 * static_cast<std::size_t>(k)));
      }
      const auto it = emb.find(static_cast<std::uint32_t>(off + 16));
      if (it != emb.end()) {
        ins.const_name = it->second;
      }
    }
    const std::uint32_t attr = bits(dst, 13, 4);
    for (int k = 0; k < 3; ++k) {
      const std::uint32_t x = s[static_cast<std::size_t>(k)];
      const std::uint32_t rt = bits(x, 0, 2);
      source src;
      src.k = rt == 0   ? source::kind::temp
              : rt == 1 ? source::kind::in
              : rt == 2 ? source::kind::constant
                        : source::kind::bad;
      src.fp16 = bits(x, 8, 1) != 0;
      src.reg = static_cast<int>(bits(x, 2, 6));
      src.swz = {static_cast<int>(bits(x, 9, 2)),
                 static_cast<int>(bits(x, 11, 2)),
                 static_cast<int>(bits(x, 13, 2)),
                 static_cast<int>(bits(x, 15, 2))};
      src.neg = bits(x, 17, 1) != 0;
      src.abs = (k == 0 ? bits(x, 29, 1) : bits(x, 18, 1)) != 0;
      src.pmod = static_cast<int>(bits(s[1], 19 + 3 * k, 3));
      if (rt == 1) {
        src.in_reg = attr < fp_in.size() ? fp_in[attr]
                                         : "IN" + std::to_string(attr);
      }
      ins.srcs[static_cast<std::size_t>(k)] = src;
    }
    for (int c = 0; c < 4; ++c) {
      if (bits(dst, 9 + c, 1) != 0) {
        ins.mask.push_back(c_swz[c]);
      }
    }
    ins.has_dst = bits(dst, 30, 1) == 0;
    ins.dst_file = bits(dst, 7, 1) != 0 ? 'H' : 'R';
    ins.dst_reg = static_cast<int>(bits(dst, 1, 6));
    ins.set_cc = bits(dst, 8, 1) != 0;
    ins.cc_reg = static_cast<int>(bits(s[0], 30, 1));
    ins.sat = bits(dst, 31, 1) != 0;
    ins.prec = static_cast<int>(bits(dst, 22, 2));
    ins.scale = static_cast<int>(bits(s[1], 28, 3));
    ins.tex = static_cast<int>(bits(dst, 17, 4));
    ins.cond = static_cast<int>(bits(s[0], 18, 1) |
                                (bits(s[0], 19, 1) << 1) |
                                (bits(s[0], 20, 1) << 2));
    ins.cond_reg = bits(s[0], 31, 1) != 0;
    ins.cond_swz = {static_cast<int>(bits(s[0], 21, 2)),
                    static_cast<int>(bits(s[0], 23, 2)),
                    static_cast<int>(bits(s[0], 25, 2)),
                    static_cast<int>(bits(s[0], 27, 2))};
    ins.end = bits(dst, 0, 1) != 0;
    off += ins.has_const ? 32 : 16;
    insts.push_back(std::move(ins));
    if (bits(dst, 0, 1) != 0) {
      break;
    }
  }
  return insts;
}

// ---------------------------------------------------------------- constants
struct const_slot {
  bool literal = false;
  std::array<float, 4> values{0.0F, 0.0F, 0.0F, 0.0F};
  std::string name;
};

std::map<int, const_slot> vp_const_map(const program& prog) {
  std::map<int, const_slot> cmap;
  for (const parameter& p : prog.params) {
    if (static_cast<std::uint32_t>(p.resource) != cg_c || p.res_index < 0 ||
        !p.referenced) {
      continue;
    }
    const int rows = type_rows(p.type);
    for (int r = 0; r < rows; ++r) {
      const int idx = p.res_index + r;
      if (p.variability == 4103 && !p.defaults.empty()) {
        const int w = type_width(p.type);
        const_slot slot;
        slot.literal = true;
        for (int k = 0; k < 4; ++k) {
          slot.values[static_cast<std::size_t>(k)] =
              k < w ? p.defaults[static_cast<std::size_t>(w * r + k)] : 0.0F;
        }
        cmap[idx] = slot;
      } else if (cmap.find(idx) == cmap.end()) {
        const_slot slot;
        slot.name = rows == 1 ? p.name
                              : p.name + "[" + std::to_string(r) + "]";
        cmap[idx] = slot;
      }
    }
  }
  return cmap;
}

// ------------------------------------------------------------ expression text
std::optional<std::string> scalar_fn(std::string_view op, const std::string& a) {
  const std::string x = "(" + a + ").x";
  if (op == "RCP") {
    return "vec4(1.0 / " + x + ")";
  }
  if (op == "RCC") {
    return "vec4(clamp(1.0 / " + x + ", 5.42101e-20, 1.884467e19))";
  }
  if (op == "RSQ") {
    return "vec4(inversesqrt(abs(" + x + ")))";
  }
  if (op == "EX2" || op == "EXP") {
    return "vec4(exp2(" + x + "))";
  }
  if (op == "LG2" || op == "LOG") {
    return "vec4(log2(" + x + "))";
  }
  if (op == "SIN") {
    return "vec4(sin(" + x + "))";
  }
  if (op == "COS") {
    return "vec4(cos(" + x + "))";
  }
  return std::nullopt;
}

std::string p(const std::string& s) { return "(" + s + ")"; }

std::optional<std::string> vec_expr(std::string_view op, const std::string& a,
                                    const std::string& b, const std::string& c,
                                    bool guard_zero_divide) {
  if (auto sf = scalar_fn(op, a)) {
    return sf;
  }
  if (op == "MOV") {
    return a;
  }
  if (op == "MUL") {
    return a + " * " + b;
  }
  if (op == "ADD") {
    return a + " + " + b;
  }
  if (op == "MAD") {
    return a + " * " + b + " + " + c;
  }
  if (op == "DP2") {
    return "vec4(dot(" + p(a) + ".xy, " + p(b) + ".xy))";
  }
  if (op == "DP2A") {
    return "vec4(dot(" + p(a) + ".xy, " + p(b) + ".xy) + " + p(c) + ".x)";
  }
  if (op == "DP3") {
    return "vec4(dot(" + p(a) + ".xyz, " + p(b) + ".xyz))";
  }
  if (op == "DP4") {
    return "vec4(dot(" + a + ", " + b + "))";
  }
  if (op == "DPH") {
    return "vec4(dot(" + p(a) + ".xyz, " + p(b) + ".xyz) + " + p(b) + ".w)";
  }
  if (op == "DST") {
    return "vec4(1.0, " + p(a) + ".y * " + p(b) + ".y, " + p(a) + ".z, " +
           p(b) + ".w)";
  }
  if (op == "MIN") {
    return "min(" + a + ", " + b + ")";
  }
  if (op == "MAX") {
    return "max(" + a + ", " + b + ")";
  }
  if (op == "SLT") {
    return "vec4(lessThan(" + a + ", " + b + "))";
  }
  if (op == "SGE") {
    return "vec4(greaterThanEqual(" + a + ", " + b + "))";
  }
  if (op == "SLE") {
    return "vec4(lessThanEqual(" + a + ", " + b + "))";
  }
  if (op == "SGT") {
    return "vec4(greaterThan(" + a + ", " + b + "))";
  }
  if (op == "SNE") {
    return "vec4(notEqual(" + a + ", " + b + "))";
  }
  if (op == "SEQ") {
    return "vec4(equal(" + a + ", " + b + "))";
  }
  if (op == "SFL") {
    return "vec4(0.0)";
  }
  if (op == "STR") {
    return "vec4(1.0)";
  }
  if (op == "FRC") {
    return "fract(" + a + ")";
  }
  if (op == "FLR") {
    return "floor(" + a + ")";
  }
  if (op == "SSG") {
    return "sign(" + a + ")";
  }
  if (op == "LRP") {
    return "mix(" + c + ", " + b + ", " + a + ")";
  }
  if (op == "POW") {
    return "vec4(pow(" + p(a) + ".x, " + p(b) + ".x))";
  }
  if (op == "DIV") {
    if (guard_zero_divide) {
      return "((" + p(b) + ".x == 0.0) ? vec4(0.0) : " + a + " / " + p(b) +
             ".x)";
    }
    return a + " / " + p(b) + ".x";
  }
  if (op == "DIVSQ") {
    return a + " * inversesqrt(" + p(b) + ".x)";
  }
  if (op == "NRM") {
    return "vec4(normalize(" + p(a) + ".xyz), 0.0).xyzz";
  }
  if (op == "DDX") {
    return "dFdx(" + a + ")";
  }
  if (op == "DDY") {
    return "dFdy(" + a + ")";
  }
  if (op == "REFL") {
    return "vec4(reflect(" + p(b) + ".xyz, " + p(a) + ".xyz), 0.0)";
  }
  if (op == "LIT") {
    return "rsx_lit(" + a + ")";
  }
  if (op == "PK2") {
    return "vec4(uintBitsToFloat(packHalf2x16(" + p(a) + ".xy)))";
  }
  if (op == "UP2") {
    return "unpackHalf2x16(floatBitsToUint(" + p(a) + ".x)).xyxy";
  }
  if (op == "PK4") {
    return "vec4(uintBitsToFloat(packSnorm4x8(" + a + ")))";
  }
  if (op == "UP4") {
    return "unpackSnorm4x8(floatBitsToUint(" + p(a) + ".x))";
  }
  if (op == "PKB") {
    return "vec4(uintBitsToFloat(packUnorm4x8(" + a + ")))";
  }
  if (op == "UPB") {
    return "unpackUnorm4x8(floatBitsToUint(" + p(a) + ".x))";
  }
  if (op == "PK16") {
    return "vec4(uintBitsToFloat(packUnorm2x16(" + p(a) + ".xy)))";
  }
  if (op == "UP16") {
    return "unpackUnorm2x16(floatBitsToUint(" + p(a) + ".x)).xyxy";
  }
  return std::nullopt;
}

std::string cond_test(int code, const std::string& v) {
  static constexpr std::array<const char*, 8> ops{
      "", " < 0.0", " == 0.0", " <= 0.0", " > 0.0", " != 0.0", " >= 0.0", ""};
  if (code == 7) {
    return "true";
  }
  if (code == 0) {
    return "false";
  }
  return v + ops[static_cast<std::size_t>(code)];
}

const char* swz_char(int i) { return &c_swz[i]; }

bool contains(const std::string& s, char c) {
  return s.find(c) != std::string::npos;
}

void emit_write(std::vector<std::string>& lines,
                const std::vector<std::string>& dsts, const std::string& mask,
                std::string e, const instruction* cond, bool sat, float scale,
                int prec, bool hwprec) {
  if (mask.empty()) {
    return;
  }
  if (scale != 1.0F) {
    e = "(" + e + ") * " + flit(scale);
  }
  if (sat) {
    e = "clamp(" + e + ", 0.0, 1.0)";
  }
  if (hwprec) {
    if (prec == 2) {
      e = "rsx_x12(" + e + ")";
    } else if (prec == 3) {
      e = "rsx_x9(" + e + ")";
    } else {
      bool any_h = false;
      for (const auto& d : dsts) {
        if (!d.empty() && d[0] == 'H') {
          any_h = true;
          break;
        }
      }
      if (prec == 1 || any_h) {
        e = "rsx_h(" + e + ")";
      }
    }
  }
  if (cond == nullptr) {
    if (dsts.size() == 1 && mask == "xyzw") {
      lines.push_back("    " + dsts[0] + " = " + e + ";");
    } else {
      lines.push_back("    t = " + e + ";");
      for (const auto& d : dsts) {
        lines.push_back("    " + d + "." + mask + " = t." + mask + ";");
      }
    }
  } else {
    lines.push_back("    t = " + e + ";");
    for (int i = 0; i < 4; ++i) {
      const char ch = c_swz[i];
      if (!contains(mask, ch)) {
        continue;
      }
      const std::string test =
          cond_test(cond->cond, "CC" + std::to_string(cond->cc_reg) + "." +
                                    std::string(1, c_swz[cond->cond_swz[static_cast<std::size_t>(i)]]));
      for (const auto& d : dsts) {
        lines.push_back("    if (" + test + ") " + d + "." + ch + " = t." +
                        ch + ";");
      }
    }
  }
}

// "name[3]" -> {"name", "3"}
std::optional<std::pair<std::string, int>> split_indexed(
    const std::string& name) {
  if (name.size() < 4 || name.back() != ']') {
    return std::nullopt;
  }
  const std::size_t open = name.rfind('[');
  if (open == std::string::npos || open + 2 > name.size() - 1) {
    return std::nullopt;
  }
  for (std::size_t i = open + 1; i + 1 < name.size(); ++i) {
    if (name[i] < '0' || name[i] > '9') {
      return std::nullopt;
    }
  }
  return std::pair{name.substr(0, open),
                   std::stoi(name.substr(open + 1, name.size() - open - 2))};
}

std::string mem_name(const dest& d) {
  switch (d.k) {
    case dest::kind::temp:
      return "R" + std::to_string(d.value);
    case dest::kind::out:
      return "o_" + std::string(vp_out[static_cast<std::size_t>(d.value) & 15]);
    case dest::kind::cc:
      return "CC" + std::to_string(d.value);
    case dest::kind::addr:
      return "A0";
  }
  return {};
}

// ------------------------------------------------------------------- emit VP
std::string vp_to_glsl(const program& prog, const emit_options& opt,
                       std::string_view name) {
  const auto insts = decode_vp(prog);
  const auto cmap = vp_const_map(prog);
  const auto vin = varying_by_res(prog, 4097);
  std::vector<std::string> lines = header(opt.gl330, false);
  lines.push_back("// transpiled from " + std::string(name) +
                  " (sce_vp_rsx, " + std::to_string(insts.size()) +
                  " instructions)");

  std::set<int> used_in;
  std::set<int> used_c;
  std::set<int> used_out;
  std::set<int> regs;
  for (const auto& ins : insts) {
    for (const auto& s : ins.srcs) {
      if (s.k == source::kind::in) {
        used_in.insert(s.reg);
      } else if (s.k == source::kind::constant) {
        used_c.insert(s.reg);
      } else if (s.k == source::kind::temp) {
        regs.insert(s.reg);
      }
    }
    for (int k = 0; k < ins.vec_dst_count; ++k) {
      const dest& d = ins.vec_dst[static_cast<std::size_t>(k)];
      if (d.k == dest::kind::out) {
        used_out.insert(d.value);
      } else if (d.k == dest::kind::temp) {
        regs.insert(d.value);
      }
    }
    for (int k = 0; k < ins.sca_dst_count; ++k) {
      const dest& d = ins.sca_dst[static_cast<std::size_t>(k)];
      if (d.k == dest::kind::out) {
        used_out.insert(d.value);
      } else if (d.k == dest::kind::temp) {
        regs.insert(d.value);
      }
    }
  }

  const auto attr_name = [&](int r) {
    const auto it = vin.find(vp_in[static_cast<std::size_t>(r) & 15]);
    return it != vin.end() ? it->second : "attr" + std::to_string(r);
  };
  for (int r : used_in) {
    const std::string decl =
        "layout(location = " + std::to_string(r) + ") in vec4 a_" +
        ident(attr_name(r)) + ";   // " + vp_in[static_cast<std::size_t>(r) & 15];
    if (opt.attributes_as_globals) {
      lines.push_back("vec4 a_" + ident(attr_name(r)) + ";");
    } else {
      lines.push_back(decl);
    }
  }

  const auto param_type = [&](const std::string& n) {
    for (const auto& prm : prog.params) {
      if (prm.name == n) {
        return glsl_type(prm.type);
      }
    }
    return std::string("vec4");
  };
  std::vector<std::pair<std::string, std::string>> uni_decl;
  const auto declare = [&](const std::string& key, const std::string& decl) {
    for (auto& u : uni_decl) {
      if (u.first == key) {
        u.second = decl;
        return;
      }
    }
    uni_decl.emplace_back(key, decl);
  };
  for (int idx : used_c) {
    const auto it = cmap.find(idx);
    if (it == cmap.end()) {
      declare("c" + std::to_string(idx),
              "uniform vec4 c" + std::to_string(idx) + ";");
    } else if (!it->second.literal) {
      const std::string n = it->second.name;
      if (const auto m = split_indexed(n)) {
        declare(m->first, "uniform vec4 " + ident(m->first) +
                              "[4];   // matrix rows (RSX c[] layout)");
      } else {
        declare(n, "uniform " + param_type(n) + " " + ident(n) + ";");
      }
    }
  }
  for (const auto& [key, decl] : uni_decl) {
    lines.push_back(decl);
  }
  for (int o : used_out) {
    if (o != 0) {
      lines.push_back("out vec4 v_" + std::string(vp_out[static_cast<std::size_t>(o)]) +
                      ";");
    }
  }

  lines.push_back("void main() {");
  lines.push_back("    vec4 t, ts;");
  lines.push_back(
      "    vec4 CC0 = vec4(0.0), CC1 = vec4(0.0);");
  lines.push_back("    ivec4 A0 = ivec4(0);");
  for (int r : regs) {
    lines.push_back("    vec4 R" + std::to_string(r) + " = vec4(0.0);");
  }
  for (int o : used_out) {
    lines.push_back("    vec4 o_" + std::string(vp_out[static_cast<std::size_t>(o)]) +
                    " = vec4(0.0, 0.0, 0.0, 1.0);");
  }

  const auto const_ref = [&](int idx) {
    const auto it = cmap.find(idx);
    if (it == cmap.end()) {
      return "c" + std::to_string(idx);
    }
    if (it->second.literal) {
      return vec4lit(it->second.values);
    }
    const std::string n = it->second.name;
    if (const auto m = split_indexed(n)) {
      return ident(m->first) + "[" + std::to_string(m->second) + "]";
    }
    const std::string t = param_type(n);
    if (t == "float") {
      return "vec4(" + ident(n) + ")";
    }
    if (t == "vec2") {
      return "vec4(" + ident(n) + ", 0.0, 0.0)";
    }
    if (t == "vec3") {
      return "vec4(" + ident(n) + ", 0.0)";
    }
    return ident(n);
  };

  for (const auto& ins : insts) {
    const auto src = [&](int k) {
      const source& s = ins.srcs[static_cast<std::size_t>(k)];
      std::string r;
      if (s.k == source::kind::temp) {
        r = "R" + std::to_string(s.reg);
      } else if (s.k == source::kind::in) {
        r = "a_" + ident(attr_name(s.reg));
      } else if (s.k == source::kind::constant) {
        r = s.indexed ? "/*indexed*/ c[A0." +
                            std::string(1, c_swz[s.addr_swz]) + " + " +
                            std::to_string(s.reg) + "]"
                      : const_ref(s.reg);
      } else {
        r = "vec4(0.0)";
      }
      const std::string sw = swz(s.swz);
      if (sw != "xyzw") {
        r = "(" + r + ")." + sw;
      }
      if (s.abs) {
        r = "abs(" + r + ")";
      }
      if (s.neg) {
        r = "-(" + r + ")";
      }
      return r;
    };
    const instruction* cond =
        ins.cond != 7 ? &ins : nullptr;

    struct write {
      std::string value;
      const std::array<dest, 3>* dsts;
      int count;
      std::string mask;
    };
    std::vector<write> writes;
    if (ins.vec_op != "NOP") {
      const std::string& op = ins.vec_op;
      const std::string a = src(0);
      std::string b = src(1);
      const std::string c = src(2);
      if (op == "ADD") {
        b = c;  // the VP adder takes its second operand from src2
      }
      std::optional<std::string> expr;
      if (op == "TXL") {
        expr = "textureLod(vtex" + std::to_string(ins.tex) + ", (" + a +
               ").xy, (" + a + ").w)";
      } else if (op == "ARL") {
        lines.push_back("    A0 = ivec4(floor(" + a + "));");
      } else {
        expr = vec_expr(op, a, b, c, false);
      }
      if (expr) {
        lines.push_back("    t = " + *expr + ";");
        writes.push_back({"t", &ins.vec_dst, ins.vec_dst_count, ins.vmask});
      }
    }
    if (ins.sca_op != "NOP") {
      const std::string& op = ins.sca_op;
      if (is_vp_flow(op)) {
        lines.push_back("    // UNSUPPORTED flow control " + op);
      } else {
        const std::string s = src(2);
        const auto expr = vec_expr(op, s, s, s, false);
        lines.push_back("    ts = " + (expr ? *expr : std::string("None")) +
                        ";");
        writes.push_back({"ts", &ins.sca_dst, ins.sca_dst_count, ins.smask});
      }
    }
    for (const auto& w : writes) {
      std::vector<std::string> names;
      for (int k = 0; k < w.count; ++k) {
        names.push_back(mem_name((*w.dsts)[static_cast<std::size_t>(k)]));
      }
      const std::string val =
          ins.sat ? "clamp(" + w.value + ", 0.0, 1.0)" : w.value;
      for (const auto& n : names) {
        if (cond == nullptr) {
          if (w.mask != "xyzw") {
            lines.push_back("    " + n + "." + w.mask + " = (" + val + ")." +
                            w.mask + ";");
          } else {
            lines.push_back("    " + n + " = " + val + ";");
          }
        } else {
          for (int i = 0; i < 4; ++i) {
            const char ch = c_swz[i];
            if (!contains(w.mask, ch)) {
              continue;
            }
            const std::string test = cond_test(
                cond->cond, "CC" + std::to_string(cond->cc_sel) + "." +
                                std::string(1, c_swz[cond->cc_swz[static_cast<std::size_t>(i)]]));
            lines.push_back("    if (" + test + ") " + n + "." + ch + " = (" +
                            val + ")." + ch + ";");
          }
        }
      }
    }
  }
  for (int o : used_out) {
    if (o == 0) {
      lines.push_back("    gl_Position = o_HPOS;");
    } else {
      lines.push_back("    v_" + std::string(vp_out[static_cast<std::size_t>(o)]) +
                      " = o_" +
                      std::string(vp_out[static_cast<std::size_t>(o)]) + ";");
    }
  }
  lines.push_back("}");
  std::string out;
  for (const auto& line : lines) {
    out += line;
    out.push_back('\n');
  }
  return out;
}

// ------------------------------------------------------------------- emit FP
struct uniform_decl {
  std::string name;
  std::string type;
  std::string init;
  std::vector<std::uint32_t> offsets;
};

std::string fp_to_glsl(const program& prog, const emit_options& opt,
                       std::string_view name) {
  const auto insts = decode_fp(prog);
  std::vector<std::string> lines = header(opt.gl330, true);
  lines.push_back("// transpiled from " + std::string(name) +
                  " (sce_fp_rsx, " + std::to_string(prog.instruction_count) +
                  " slots)");

  std::map<int, std::pair<std::string, std::string>> samplers;  // unit -> name,type
  std::map<int, bool> sampler_rect;
  std::vector<uniform_decl> uniforms;
  for (const auto& prm : prog.params) {
    if (!prm.referenced) {
      continue;
    }
    const auto res = static_cast<std::uint32_t>(prm.resource);
    if (res >= 2048 && res <= 2063) {
      samplers[static_cast<int>(res - 2048)] = {ident(prm.name),
                                                sampler_type(prm.type)};
      sampler_rect[static_cast<int>(res - 2048)] = prm.type == 1068;
    } else if (!prm.embedded.empty()) {
      uniform_decl u;
      u.name = ident(prm.name);
      u.type = glsl_type(prm.type);
      u.offsets = prm.embedded;
      if (!prm.defaults.empty()) {
        if (u.type != "float") {
          u.init = " = " + u.type + "(" + flit(prm.defaults[0]);
          for (std::size_t k = 1; k < prm.defaults.size(); ++k) {
            u.init += ", " + flit(prm.defaults[k]);
          }
          u.init += ")";
        } else {
          u.init = " = " + flit(prm.defaults[0]);
        }
      }
      uniforms.push_back(std::move(u));
    }
  }

  std::map<std::uint32_t, std::pair<std::string, std::string>>
      emb;  // offset -> name,type
  for (const auto& u : uniforms) {
    for (std::uint32_t o : u.offsets) {
      emb[o] = {u.name, u.type};
    }
  }

  std::set<std::string> used_in;
  for (const auto& ins : insts) {
    for (const auto& s : ins.srcs) {
      if (s.k == source::kind::in) {
        used_in.insert(s.in_reg);
      }
    }
  }
  const auto in_res = [](const std::string& r) {
    const auto mapped = fp_in_res(r);
    return mapped ? *mapped : r;
  };
  for (const auto& r : used_in) {
    if (r != "WPOS") {
      lines.push_back("in vec4 v_" + in_res(r) + ";");
    }
  }
  for (const auto& u : uniforms) {
    if (opt.gl330) {
      lines.push_back("uniform " + u.type + " " + u.name + u.init + ";");
    } else {
      std::string line = "uniform " + u.type + " " + u.name + ";";
      if (!u.init.empty()) {
        line += "   // default" + u.init;
      }
      lines.push_back(line);
    }
  }
  for (const auto& [unit, st] : samplers) {
    std::string line = "uniform " + st.second + " " + st.first +
                       ";   // TEXUNIT" + std::to_string(unit);
    if (sampler_rect[unit]) {
      line += " (samplerRECT: unnormalized coords)";
    }
    lines.push_back(line);
  }

  const bool output_from_h0 = prog.output_from_h0;
  const std::array<int, 4> output_regs{
      0, output_from_h0 ? 4 : 2, output_from_h0 ? 6 : 3,
      output_from_h0 ? 8 : 4};
  const std::string base = output_from_h0 ? "H" : "R";
  std::set<std::string> regs;
  for (const auto& ins : insts) {
    if (ins.has_dst) {
      regs.insert(std::string(1, ins.dst_file) + std::to_string(ins.dst_reg));
    }
    for (const auto& s : ins.srcs) {
      if (s.k == source::kind::temp) {
        regs.insert(std::string(1, s.fp16 ? 'H' : 'R') +
                    std::to_string(s.reg));
      }
    }
  }
  std::vector<int> outs;
  for (int i = 0; i < 4; ++i) {
    if (regs.find(base + std::to_string(output_regs[static_cast<std::size_t>(i)])) !=
        regs.end()) {
      outs.push_back(i);
    }
  }
  for (int i : outs) {
    lines.push_back("layout(location = " + std::to_string(i) +
                    ") out vec4 o_COLOR" + std::to_string(i) + ";");
  }
  bool uses_lit = false;
  for (const auto& ins : insts) {
    if (ins.op == "LIT") {
      uses_lit = true;
    }
  }
  if (uses_lit) {
    lines.push_back(
        "vec4 rsx_lit(vec4 s) {\n"
        "    float d = max(s.x, 0.0);\n"
        "    float sp = s.x > 0.0 ? exp2(clamp(s.w, -128.0, 128.0) * "
        "log2(max(s.y, 1e-30))) : 0.0;\n"
        "    return vec4(1.0, d, sp, 1.0);\n"
        "}");
  }
  if (opt.hwprec) {
    lines.push_back(
        "vec4 rsx_h(vec4 v) { return "
        "vec4(unpackHalf2x16(packHalf2x16(v.xy)), "
        "unpackHalf2x16(packHalf2x16(v.zw))); }\n"
        "vec4 rsx_x12(vec4 v) { return clamp(floor(v * 1024.0 + 0.5) / 1024.0, "
        "-2.0, 2.0 - 1.0 / 1024.0); }\n"
        "vec4 rsx_x9(vec4 v) { return clamp(floor(v * 256.0 + 0.5) / 256.0, "
        "-1.0, 1.0 - 1.0 / 256.0); }");
  }

  lines.push_back("void main() {");
  lines.push_back("    vec4 t;");
  lines.push_back("    vec4 CC0 = vec4(0.0), CC1 = vec4(0.0);");
  std::vector<std::string> sorted_regs(regs.begin(), regs.end());
  std::sort(sorted_regs.begin(), sorted_regs.end(),
            [](const std::string& a, const std::string& b) {
              if (a[0] != b[0]) {
                return a[0] < b[0];
              }
              return std::stoi(a.substr(1)) < std::stoi(b.substr(1));
            });
  for (const auto& r : sorted_regs) {
    lines.push_back("    vec4 " + r + " = vec4(0.0);");
  }

  for (const auto& ins : insts) {
    const std::string& op = ins.op;
    if (op == "NOP" || op == "FENCT" || op == "FENCB") {
      continue;
    }
    if (is_fp_flow(op)) {
      lines.push_back("    // UNSUPPORTED flow control " + op);
      continue;
    }
    const auto src = [&](int k) {
      const source& s = ins.srcs[static_cast<std::size_t>(k)];
      std::string r;
      if (s.k == source::kind::temp) {
        r = std::string(1, s.fp16 ? 'H' : 'R') + std::to_string(s.reg);
      } else if (s.k == source::kind::in) {
        if (s.in_reg == "WPOS") {
          r = "gl_FragCoord";
        } else if (s.in_reg == "COL0" || s.in_reg == "COL1") {
          r = "clamp(v_" + in_res(s.in_reg) + ", 0.0, 1.0)";
        } else {
          r = "v_" + in_res(s.in_reg);
        }
      } else if (s.k == source::kind::constant) {
        const auto it = emb.find(static_cast<std::uint32_t>(ins.offset + 16));
        if (!ins.const_name.empty() && it != emb.end()) {
          const std::string& nm = it->second.first;
          const std::string& t = it->second.second;
          if (t == "float") {
            r = "vec4(" + nm + ")";
          } else if (t == "vec2") {
            r = "vec4(" + nm + ", 0.0, 0.0)";
          } else if (t == "vec3") {
            r = "vec4(" + nm + ", 0.0)";
          } else if (t == "vec4") {
            r = nm;
          } else {
            r = "vec4(" + nm + ")";
          }
        } else {
          r = vec4lit(ins.konst);
        }
      } else {
        r = "vec4(0.0)";
      }
      const std::string sw = swz(s.swz);
      if (sw != "xyzw") {
        r = "(" + r + ")." + sw;
      }
      int pm = (s.k == source::kind::bad ||
                (s.k == source::kind::in && s.in_reg == "SSA"))
                   ? 0
                   : s.pmod;
      if (pm == 1 && s.k == source::kind::temp && s.fp16) {
        pm = 0;
      }
      if (pm == 4) {
        r = "clamp(" + r + ", 0.0, 1.0)";
      }
      if (s.abs) {
        r = "abs(" + r + ")";
      }
      if (pm >= 1 && pm <= 3 && opt.hwprec) {
        r = std::string(pm == 1 ? "rsx_h(" : pm == 2 ? "rsx_x12(" : "rsx_x9(") +
            r + ")";
      }
      if (s.neg) {
        r = "-(" + r + ")";
      }
      return r;
    };
    if (ins.cond == 0) {
      continue;
    }
    const instruction* cond = ins.cond != 7 ? &ins : nullptr;
    if (op == "KIL") {
      if (cond == nullptr) {
        lines.push_back("    discard;");
      } else {
        std::string tests;
        for (int i = 0; i < 4; ++i) {
          if (i != 0) {
            tests += " || ";
          }
          tests += cond_test(
              ins.cond, "CC" + std::to_string(ins.cond_reg) + "." +
                            std::string(1, c_swz[ins.cond_swz[static_cast<std::size_t>(i)]]));
        }
        lines.push_back("    if (" + tests + ") discard;");
      }
      continue;
    }
    const std::string a = src(0);
    const std::string b = src(1);
    const std::string c = src(2);
    std::optional<std::string> expr;
    if (op == "TEX" || op == "TXP" || op == "TXB" || op == "TXL" ||
        op == "TXD") {
      const auto sit = samplers.find(ins.tex);
      const std::string smp = sit != samplers.end()
                                  ? sit->second.first
                                  : "tex" + std::to_string(ins.tex);
      const bool rect = sit != samplers.end() && sampler_rect[ins.tex];
      std::string crd = "(" + a + ").xy";
      if (rect) {
        crd = "(" + crd + ") / vec2(textureSize(" + smp + ", 0))";
      }
      if (op == "TEX") {
        expr = "texture(" + smp + ", " + crd + ")";
      } else if (op == "TXP") {
        expr = "textureProj(" + smp + ", (" + a + ").xyw)";
      } else if (op == "TXB") {
        expr = "texture(" + smp + ", " + crd + ", (" + a + ").w)";
      } else if (op == "TXL") {
        expr = "textureLod(" + smp + ", " + crd + ", (" + a + ").w)";
      } else {
        expr = "textureGrad(" + smp + ", " + crd + ", (" + b + ").xy, (" + c +
               ").xy)";
      }
    } else {
      expr = vec_expr(op, a, b, c, opt.guard_zero_divide);
    }
    if (!expr) {
      lines.push_back("    // UNSUPPORTED op " + op);
      continue;
    }
    std::vector<std::string> dsts;
    if (ins.has_dst) {
      dsts.push_back(std::string(1, ins.dst_file) +
                     std::to_string(ins.dst_reg));
    }
    if (ins.set_cc) {
      dsts.push_back("CC" + std::to_string(ins.cc_reg));
    }
    if (!dsts.empty()) {
      emit_write(lines, dsts, ins.mask, *expr, cond, ins.sat,
                 fp_scale[static_cast<std::size_t>(ins.scale)], ins.prec,
                 opt.hwprec);
    }
  }
  for (int i : outs) {
    lines.push_back("    o_COLOR" + std::to_string(i) + " = " + base +
                    std::to_string(output_regs[static_cast<std::size_t>(i)]) +
                    ";");
  }
  lines.push_back("}");
  std::string out;
  for (const auto& line : lines) {
    out += line;
    out.push_back('\n');
  }
  return out;
}

}  // namespace

program parse_program(std::span<const std::uint8_t> d) {
  if (d.size() < 32) {
    throw format_error("CgBinary: truncated header");
  }
  program prog;
  prog.profile = be32(d, 0);
  const std::uint32_t pcount = be32(d, 12);
  const std::uint32_t parr = be32(d, 16);
  const std::uint32_t prog_off = be32(d, 20);
  const std::uint32_t ucode_size = be32(d, 24);
  const std::uint32_t ucode_off = be32(d, 28);
  prog.vertex = prog.profile == 7003;
  for (std::uint32_t i = 0; i < pcount; ++i) {
    const std::size_t o = parr + 48ULL * i;
    if (o + 48 > d.size()) {
      throw format_error("CgBinary: parameter table past end of data");
    }
    parameter p;
    p.type = static_cast<std::int32_t>(be32(d, o));
    p.resource = static_cast<std::int32_t>(be32(d, o + 4));
    p.variability = static_cast<std::int32_t>(be32(d, o + 8));
    p.res_index = static_cast<std::int32_t>(be32(d, o + 12));
    const std::uint32_t name_off = be32(d, o + 16);
    const std::uint32_t defv = be32(d, o + 20);
    const std::uint32_t emb = be32(d, o + 24);
    const std::uint32_t sem = be32(d, o + 28);
    p.direction = static_cast<std::int32_t>(be32(d, o + 32));
    p.param_no = static_cast<std::int32_t>(be32(d, o + 36));
    p.referenced = be32(d, o + 40) != 0;
    p.name = cstr(d, name_off);
    p.semantic = cstr(d, sem);
    if (defv != 0) {
      const int n = type_width(p.type) * type_rows(p.type);
      for (int k = 0; k < n; ++k) {
        p.defaults.push_back(
            as_float(be32(d, defv + 4 * static_cast<std::uint32_t>(k))));
      }
    }
    if (emb != 0) {
      const std::uint32_t cnt = be32(d, emb);
      if (emb + 4 + 4ULL * cnt > d.size()) {
        throw format_error("CgBinary: embedded constant list past end of data");
      }
      for (std::uint32_t k = 0; k < cnt; ++k) {
        p.embedded.push_back(be32(d, emb + 4 + 4ULL * k));
      }
    }
    prog.params.push_back(std::move(p));
  }
  const std::size_t ub = std::min<std::size_t>(ucode_off, d.size());
  const std::size_t ue =
      std::min<std::size_t>(ucode_off + ucode_size, d.size());
  prog.ucode = d.subspan(ub, ue - ub);
  if (prog.profile == 7004) {
    if (prog_off + 24 > d.size()) {
      throw format_error("CgBinary: program header past end of data");
    }
    prog.instruction_count = be32(d, prog_off);
    prog.output_from_h0 = d[prog_off + 19] != 0;
  } else if (prog.profile == 7003) {
    if (prog_off + 24 > d.size()) {
      throw format_error("CgBinary: program header past end of data");
    }
    prog.instruction_count = be32(d, prog_off);
  }
  return prog;
}

std::string transpile(const program& prog, const emit_options& options,
                      std::string_view name) {
  return prog.vertex ? vp_to_glsl(prog, options, name)
                     : fp_to_glsl(prog, options, name);
}

}  // namespace openxmb::switch_port::rsx
