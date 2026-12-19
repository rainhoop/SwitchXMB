// The machine behind SceneScript. Instructions are eight bytes: the kind with
// two or three numbers packed beside it, and an argument. They work on a stack;
// names, properties and texts come from tables of the file.

#include "launcher/scene.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <utility>

namespace xmb {
namespace {

enum Op : std::uint8_t {
  kNothing = 0x00, kAssign, kAdd, kSubtract, kMultiply, kDivide, kRemainder, kPlus, kMinus, kNot,
  kUpBefore, kDownBefore, kUp, kDown, kEqual, kUnequal, kSame, kNotSame, kLess, kLessEqual,
  kMoreEqual, kMore, kInstanceOf, kIn, kTypeOf, kBitAnd, kBitXor, kBitOr, kBitNot, kShiftLeft,
  kShiftRight, kShiftPlain, kPush, kSwap, kEndStatement, kNull, kEmptyArray, kBool, kInt, kFloat,
  kString, kObject, kFunction, kArray, kThis, kLocal, kGlobal, kProperty, kMethod, kSetProperty,
  kUnset, kAddProperty, kIndex, kIndexKeep, kSetIndex, kRemoveIndex, kAppend, kJump, kJumpTrue,
  kJumpFalse, kCallFunction, kCallMethod, kNew, kReturn, kThrow, kTryIn, kTryOut, kCatchIn,
  kCatchOut, kEnd, kDebugFile, kDebugLine, kUnknown48, kVector, kComponents
};

struct Object;
using Link = std::shared_ptr<Object>;

struct Value {
  enum class Kind : std::uint8_t { none, number, boolean, text, vector, object, function, builtin, reference };
  enum class Where : std::uint8_t { global, local, property, element };
  Kind kind = Kind::none;
  Where where = Where::global;
  int count = 0;        // of a vector
  int at = 0;           // text, function, builtin, or what a reference names
  double number = 0.0;
  Four vector{};
  Link object;          // an object, or the one a reference points into

  Value() = default;
  explicit Value(double v) : kind(Kind::number), number(v) {}
  static Value logical(bool v) {
    Value out;
    out.kind = Kind::boolean;
    out.number = v ? 1.0 : 0.0;
    return out;
  }
  static Value of(Link link) {
    Value out;
    out.kind = link ? Kind::object : Kind::none;
    out.object = std::move(link);
    return out;
  }
  static Value of(const Four& v, int count) {
    Value out;
    out.kind = Kind::vector;
    out.vector = v;
    out.count = count;
    return out;
  }
  static Value marked(Kind kind, int at) {
    Value out;
    out.kind = kind;
    out.at = at;
    return out;
  }
  static Value refer(Where where, int at, Link object = {}, double element = 0.0) {
    Value out = marked(Kind::reference, at);
    out.where = where;
    out.object = std::move(object);
    out.number = element;
    return out;
  }
};

struct Object {
  enum class Kind : std::uint8_t { plain, array, actor, camera, light, timer, system, math };
  Kind kind = Kind::plain;
  int index = -1;                             // of the actor
  std::vector<std::pair<int, Value>> fields;  // property -> value
  std::vector<Value> items;
  // A timer.
  Value call;
  double every = 0.0;
  double left = 0.0;
  bool once = false;
};

struct Change {  // a property on its way to another value
  Object::Kind kind = Object::Kind::actor;
  int index = 0;
  int property = 0;
  Four from{}, to{};
  Four curve{0.0f, 0.0f, 1.0f, 1.0f};
  double length = 0.0;
  double passed = 0.0;
};

// Values for INTERPOLATION_..., as the two handles of a Bezier curve.
constexpr Four kLinear{0.0f, 0.0f, 1.0f, 1.0f};
constexpr Four kSmooth{0.42f, 0.0f, 0.58f, 1.0f};

float ease(const Four& curve, float at) {
  if (curve == kLinear) return at;
  const float x1 = std::clamp(curve[0], 0.0f, 1.0f);
  const float x2 = std::clamp(curve[2], 0.0f, 1.0f);
  const auto point = [](float a, float b, float t) {
    const float u = 1.0f - t;
    return 3.0f * u * u * t * a + 3.0f * u * t * t * b + t * t * t;
  };
  float low = 0.0f;
  float high = 1.0f;
  for (int i = 0; i < 16; ++i) {
    const float middle = (low + high) * 0.5f;
    (point(x1, x2, middle) < at ? low : high) = middle;
  }
  return point(curve[1], curve[3], (low + high) * 0.5f);
}

std::uint32_t le32(const std::vector<std::uint8_t>& from, std::size_t at) {
  if (from.size() < 4 || at > from.size() - 4) return 0;
  return static_cast<std::uint32_t>(from[at]) | static_cast<std::uint32_t>(from[at + 1]) << 8 |
         static_cast<std::uint32_t>(from[at + 2]) << 16 | static_cast<std::uint32_t>(from[at + 3]) << 24;
}

// Texts that end with a zero, of one or two bytes a letter.
std::vector<std::string> table(const std::vector<std::uint8_t>& from, std::size_t at, std::size_t size, std::size_t step) {
  std::vector<std::string> out;
  std::string one;
  const std::size_t end = std::min(from.size(), at + std::min<std::size_t>(size, 1u << 20));
  for (; at + step <= end && out.size() < 8192; at += step) {
    unsigned c = from[at];
    if (step == 2) c |= static_cast<unsigned>(from[at + 1]) << 8;
    if (c == 0) {
      out.push_back(std::move(one));
      one.clear();
    } else {
      one.push_back(c < 128 ? static_cast<char>(c) : '?');
    }
  }
  return out;
}

}  // namespace

struct SceneScript::Impl {
  SceneData* scene = nullptr;
  std::vector<std::pair<std::uint32_t, std::uint32_t>> code;
  std::vector<std::string> texts;
  std::vector<std::string> properties;  // also the names of objects' fields
  std::vector<std::string> names;
  std::vector<Value> globals;
  std::vector<Value> stack;
  std::vector<Value> locals;
  std::size_t frame = 0;  // of the locals
  Link timers;
  Link system;
  Link math;
  std::vector<Change> changes;
  std::string problem;
  std::string unknown;  // the last thing the script asked for in vain
  std::uint32_t seed = 0x2545F491u;
  int budget = 0;
  int depth = 0;
  bool running = false;
  // Properties the machine itself looks at.
  int position = -1, rotation = -1, scale = -1, color = -1, uv_offset = -1, uv_scale = -1, direction = -1;
  int up = -1, yfov = -1, length = -1, timer = -1;

  int property_of(std::string_view name) {
    for (std::size_t i = 0; i < properties.size(); ++i) {
      if (properties[i] == name) return static_cast<int>(i);
    }
    properties.emplace_back(name);
    return static_cast<int>(properties.size() - 1);
  }

  bool load(const std::vector<std::uint8_t>& file) {
    if (file.size() < 52 || std::memcmp(file.data(), "VSMX", 4) != 0) return false;
    const std::size_t at = le32(file, 8);
    const std::size_t size = std::min<std::size_t>(le32(file, 12), 8u << 20);
    if (at > file.size() || size > file.size() - at) return false;
    for (std::size_t i = 0; i + 8 <= size; i += 8) code.emplace_back(le32(file, at + i), le32(file, at + i + 4));
    texts = table(file, le32(file, 16), le32(file, 20), 2);
    properties = table(file, le32(file, 28), le32(file, 32), 2);
    names = table(file, le32(file, 40), le32(file, 44), 1);
    return !code.empty();
  }

  void stop(std::string why) {
    if (problem.empty()) problem = std::move(why);
    running = false;
  }
  float random() {
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return static_cast<float>(seed >> 8) / 16777216.0f;
  }

  // ---- properties of actors and the camera
  Four* place(Object::Kind kind, int index, int property, int& count) const {
    count = 3;
    if (kind == Object::Kind::actor && index >= 0 && index < static_cast<int>(scene->actors.size())) {
      SceneActor& a = scene->actors[static_cast<std::size_t>(index)];
      if (property == position) return &a.position;
      if (property == rotation) return &a.rotation;
      if (property == scale) return &a.scale;
      count = 4;
      if (property == color) return &a.color;
      count = 2;
      if (property == uv_offset) return &a.uv_offset;
      if (property == uv_scale) return &a.uv_scale;
    }
    count = 3;
    if (kind == Object::Kind::camera) {
      if (property == position) return &scene->camera.position;
      if (property == direction) return &scene->camera.direction;
      if (property == up) return &scene->camera.up;
    }
    if (kind == Object::Kind::light) {
      if (property == position) return &scene->light.position;
      if (property == color) return &scene->light.color;
    }
    return nullptr;
  }
  void forget_change(Object::Kind kind, int index, int property) {
    std::erase_if(changes, [&](const Change& c) { return c.kind == kind && c.index == index && c.property == property; });
  }
  // A vector, or one number for all of it.
  void put(Four& into, int count, const Value& value) const {
    for (int i = 0; i < count; ++i) {
      const auto k = static_cast<std::size_t>(i);
      if (value.kind == Value::Kind::vector && i < value.count) into[k] = value.vector[k];
      if (value.kind == Value::Kind::number) into[k] = static_cast<float>(value.number);
    }
  }

  Value read_field(const Value& from, int property) {
    const std::string& name = properties[static_cast<std::size_t>(property)];
    if (from.kind == Value::Kind::vector) {
      static constexpr std::string_view kParts = "xyzwrgbauvst";
      const std::size_t at = name.size() == 1 ? kParts.find(name[0]) : kParts.npos;
      if (at != kParts.npos) return Value(static_cast<double>(from.vector[at % 4]));
      return property == length ? Value(static_cast<double>(from.count)) : Value{};
    }
    if (from.kind == Value::Kind::text && property == length) {
      return Value(static_cast<double>(texts[static_cast<std::size_t>(from.at)].size()));
    }
    if (from.kind != Value::Kind::object) return {};
    const Object& object = *from.object;
    if (object.kind == Object::Kind::array && property == length) return Value(static_cast<double>(object.items.size()));
    if (object.kind == Object::Kind::system && property == timer) return Value::of(timers);
    int count = 0;
    if (const Four* here = place(object.kind, object.index, property, count)) return Value::of(*here, count);
    if (object.kind == Object::Kind::camera && property == yfov) return Value(static_cast<double>(scene->camera.angle));
    if (object.kind == Object::Kind::math && name == "PI") return Value(3.14159265358979323846);
    if (object.kind == Object::Kind::math && name == "E") return Value(2.71828182845904523536);
    for (const auto& [key, value] : object.fields) {
      if (key == property) return value;
    }
    return {};
  }
  void write_field(const Value& into, int property, const Value& value) {
    if (into.kind != Value::Kind::object) return;
    Object& object = *into.object;
    int count = 0;
    if (Four* here = place(object.kind, object.index, property, count)) {
      forget_change(object.kind, object.index, property);
      put(*here, count, value);
      return;
    }
    if (object.kind == Object::Kind::camera && property == yfov) {
      scene->camera.angle = static_cast<float>(to_number(value));
      return;
    }
    for (auto& [key, old] : object.fields) {
      if (key != property) continue;
      old = value;
      return;
    }
    if (object.fields.size() < 256) object.fields.emplace_back(property, value);
  }

  Value read_element(const Value& from, const Value& at) {
    if (at.kind == Value::Kind::text) return read_field(from, property_of(text_of(at)));
    const double index = to_number(at);
    if (!(index >= 0.0 && index < 1e6)) return {};
    const auto i = static_cast<std::size_t>(index);
    if (from.kind == Value::Kind::vector) return i < 4 ? Value(static_cast<double>(from.vector[i])) : Value{};
    if (from.kind != Value::Kind::object || i >= from.object->items.size()) return {};
    return from.object->items[i];
  }
  void write_element(const Value& into, const Value& at, const Value& value) {
    if (into.kind != Value::Kind::object) return;
    if (at.kind == Value::Kind::text) return write_field(into, property_of(text_of(at)), value);
    const double index = to_number(at);
    if (!(index >= 0.0 && index < 4096.0)) return;
    const auto i = static_cast<std::size_t>(index);
    if (i >= into.object->items.size()) into.object->items.resize(i + 1);
    into.object->items[i] = value;
  }

  // ---- values
  std::string text_of(const Value& v) const {
    if (v.kind == Value::Kind::text) return texts[static_cast<std::size_t>(v.at)];
    if (v.kind == Value::Kind::boolean) return v.number != 0.0 ? "true" : "false";
    if (v.kind != Value::Kind::number) return {};
    const bool whole = v.number == std::floor(v.number) && std::abs(v.number) < 1e15;
    return whole ? std::to_string(static_cast<long long>(v.number)) : std::to_string(v.number);
  }
  Value make_text(std::string text) {
    for (std::size_t i = 0; i < texts.size(); ++i) {
      if (texts[i] == text) return Value::marked(Value::Kind::text, static_cast<int>(i));
    }
    if (texts.size() > 8192) {
      stop("too many texts");
      return {};
    }
    texts.push_back(std::move(text));
    return Value::marked(Value::Kind::text, static_cast<int>(texts.size() - 1));
  }
  double to_number(const Value& v) const {
    if (v.kind == Value::Kind::number || v.kind == Value::Kind::boolean) return v.number;
    if (v.kind == Value::Kind::text) return std::strtod(texts[static_cast<std::size_t>(v.at)].c_str(), nullptr);
    if (v.kind == Value::Kind::vector) return static_cast<double>(v.vector[0]);
    return 0.0;
  }
  bool to_bool(const Value& v) const {
    if (v.kind == Value::Kind::text) return !texts[static_cast<std::size_t>(v.at)].empty();
    if (v.kind == Value::Kind::number || v.kind == Value::Kind::boolean) return v.number != 0.0;
    return v.kind != Value::Kind::none;
  }
  bool equal(const Value& a, const Value& b) const {
    if (a.kind == Value::Kind::vector && b.kind == Value::Kind::vector) {
      for (std::size_t i = 0; i < static_cast<std::size_t>(std::min(a.count, b.count)); ++i) {
        if (a.vector[i] != b.vector[i]) return false;
      }
      return true;
    }
    if (a.kind == Value::Kind::object || b.kind == Value::Kind::object) return a.object == b.object;
    if (a.kind == Value::Kind::none || b.kind == Value::Kind::none) return a.kind == b.kind;
    if (a.kind == Value::Kind::text && b.kind == Value::Kind::text) return a.at == b.at;
    if (a.kind == Value::Kind::function) return b.kind == a.kind && a.at == b.at;
    return to_number(a) == to_number(b);
  }
  Value combine(Op op, const Value& a, const Value& b) {
    if (op == kAdd && (a.kind == Value::Kind::text || b.kind == Value::Kind::text)) {
      return make_text(text_of(a) + text_of(b));
    }
    const auto one = [op](double x, double y) {
      if (op == kAdd) return x + y;
      if (op == kSubtract) return x - y;
      if (op == kMultiply) return x * y;
      if (y == 0.0) return 0.0;
      return op == kDivide ? x / y : std::fmod(x, y);
    };
    const bool va = a.kind == Value::Kind::vector;
    const bool vb = b.kind == Value::Kind::vector;
    if (!va && !vb) return Value(one(to_number(a), to_number(b)));
    Four out{};
    const int count = std::max(va ? a.count : 0, vb ? b.count : 0);
    for (std::size_t i = 0; i < static_cast<std::size_t>(count); ++i) {
      const double x = va ? static_cast<double>(a.vector[i]) : to_number(a);
      const double y = vb ? static_cast<double>(b.vector[i]) : to_number(b);
      out[i] = static_cast<float>(one(x, y));
    }
    return Value::of(out, count);
  }

  // ---- the stack
  void push(Value v) {
    if (stack.size() >= 4096) return stop("stack too deep");
    stack.push_back(std::move(v));
  }
  Value pop_plain() {
    if (stack.empty()) return {};
    Value out = std::move(stack.back());
    stack.pop_back();
    return out;
  }
  Value pop() { return look(pop_plain()); }
  Value look(Value v) {  // what a reference points to
    if (v.kind != Value::Kind::reference) return v;
    switch (v.where) {
      case Value::Where::global: return globals[static_cast<std::size_t>(v.at)];
      case Value::Where::local: return local(v.at);
      case Value::Where::property: return read_field(Value::of(v.object), v.at);
      case Value::Where::element: return read_element(Value::of(v.object), Value(v.number));
    }
    return {};
  }
  Value& local(int at) {
    const std::size_t i = frame + static_cast<std::size_t>(std::clamp(at, 0, 255));
    if (i >= locals.size()) locals.resize(i + 1);
    return locals[i];
  }
  void store(const Value& where, const Value& value) {
    if (where.kind != Value::Kind::reference) return;
    switch (where.where) {
      case Value::Where::global: globals[static_cast<std::size_t>(where.at)] = value; break;
      case Value::Where::local: local(where.at) = value; break;
      case Value::Where::property: write_field(Value::of(where.object), where.at, value); break;
      case Value::Where::element: write_element(Value::of(where.object), Value(where.number), value); break;
    }
  }

  // ---- calls
  Value call(const Value& function, const Value& self, const Value* arguments, int count) {
    if (function.kind != Value::Kind::function) return {};
    if (depth >= 32) {
      stop("calls too deep");
      return {};
    }
    const auto [kind, target] = code[static_cast<std::size_t>(function.at)];
    const int wanted = static_cast<int>(kind >> 8 & 255u);
    const std::size_t old_frame = frame;
    const std::size_t old_size = locals.size();
    const std::size_t old_stack = stack.size();
    frame = old_size;
    locals.resize(frame + 2 + std::max<std::size_t>(kind >> 24, static_cast<std::size_t>(wanted)));
    for (int i = 0; i < std::min(count, wanted); ++i) local(i + 1) = arguments[i];
    ++depth;
    Value out = execute(target, self);
    --depth;
    locals.resize(old_size);
    stack.resize(std::min(stack.size(), old_stack));
    frame = old_frame;
    return out;
  }

  Value math_call(std::string_view name, const Value* a, int count) {
    const double x = count > 0 ? to_number(a[0]) : 0.0;
    const double y = count > 1 ? to_number(a[1]) : 0.0;
    double out = 0.0;
    if (name == "random") out = static_cast<double>(random());
    else if (name == "sin") out = std::sin(x);
    else if (name == "cos") out = std::cos(x);
    else if (name == "tan") out = std::tan(x);
    else if (name == "asin") out = std::asin(std::clamp(x, -1.0, 1.0));
    else if (name == "acos") out = std::acos(std::clamp(x, -1.0, 1.0));
    else if (name == "atan") out = std::atan(x);
    else if (name == "atan2") out = std::atan2(x, y);
    else if (name == "sqrt") out = std::sqrt(std::max(x, 0.0));
    else if (name == "pow") out = std::pow(x, y);
    else if (name == "exp") out = std::exp(x);
    else if (name == "log") out = x > 0.0 ? std::log(x) : 0.0;
    else if (name == "abs") out = std::abs(x);
    else if (name == "floor") out = std::floor(x);
    else if (name == "ceil") out = std::ceil(x);
    else if (name == "round") out = std::floor(x + 0.5);
    else if (name == "min" || name == "max") {
      out = x;
      for (int i = 1; i < count; ++i) out = name == "min" ? std::min(out, to_number(a[i])) : std::max(out, to_number(a[i]));
    } else {
      unknown = "Math." + std::string(name);
    }
    return Value(std::isfinite(out) ? out : 0.0);
  }

  // "setPosition" -> "position", "setUvOffset" -> "uv_offset".
  int property_set_by(const std::string& method) {
    if (method.size() < 4 || !method.starts_with("set")) return -1;
    std::string out;
    for (std::size_t i = 3; i < method.size(); ++i) {
      const char c = method[i];
      const bool capital = c >= 'A' && c <= 'Z';
      if (capital && i > 3) out.push_back('_');
      out.push_back(capital ? static_cast<char>(c + 32) : c);
    }
    return property_of(out);
  }

  Value call_method(const Value& self, int property, const Value* a, int count) {
    if (self.kind != Value::Kind::object || property < 0 || property >= static_cast<int>(properties.size())) return {};
    Object& object = *self.object;
    const std::string name = properties[static_cast<std::size_t>(property)];
    if (object.kind == Object::Kind::math) return math_call(name, a, count);
    if (object.kind == Object::Kind::array && name == "push") {
      for (int i = 0; i < count && object.items.size() < 4096; ++i) object.items.push_back(a[i]);
      return Value(static_cast<double>(object.items.size()));
    }
    if (object.kind == Object::Kind::array && name == "pop" && !object.items.empty()) {
      Value out = std::move(object.items.back());
      object.items.pop_back();
      return out;
    }
    const Value own = read_field(self, property);
    if (own.kind == Value::Kind::function) return call(own, self, a, count);
    const int target = count > 0 ? property_set_by(name) : -1;
    int size = 0;
    Four* const here = target >= 0 ? place(object.kind, object.index, target, size) : nullptr;
    if (here == nullptr) {
      if (object.kind != Object::Kind::system) unknown = name;
      return {};
    }
    Change change;
    change.kind = object.kind;
    change.index = object.index;
    change.property = target;
    change.from = change.to = *here;
    put(change.to, size, a[0]);
    change.length = count > 1 ? to_number(a[1]) : 0.0;
    if (count > 2 && a[2].kind == Value::Kind::vector && a[2].count == 4) change.curve = a[2].vector;
    forget_change(object.kind, object.index, target);
    if (change.length > 0.0 && changes.size() < 4096) {
      changes.push_back(change);
    } else {
      *here = change.to;
    }
    return {};
  }

  Value construct(const Value& what, const Value* a, int count) {
    auto out = std::make_shared<Object>();
    std::string_view name;
    if (what.kind == Value::Kind::builtin) name = names[static_cast<std::size_t>(what.at)];
    if (name == "Array") {
      out->kind = Object::Kind::array;
      for (int i = 0; i < count; ++i) out->items.push_back(a[i]);
      if (count == 1 && a[0].kind == Value::Kind::number) {  // new Array(5) is five empty places
        out->items.assign(static_cast<std::size_t>(std::clamp(a[0].number, 0.0, 4096.0)), Value{});
      }
    } else if (name == "Actor") {
      out->kind = Object::Kind::actor;
      const std::string wanted = count > 0 ? text_of(a[0]) : std::string{};
      for (std::size_t i = 0; i < scene->actors.size(); ++i) {
        if (scene->actors[i].id == wanted) out->index = static_cast<int>(i);
      }
      if (out->index < 0) unknown = "Actor " + wanted;
    } else if (name == "Camera") {
      out->kind = Object::Kind::camera;
    } else if (name == "Light") {
      out->kind = Object::Kind::light;
    } else if (name == "IntervalTimer" || name == "OneShotTimer") {
      out->kind = Object::Kind::timer;
      out->once = name == "OneShotTimer";
      out->every = out->left = count > 0 ? std::max(0.0, to_number(a[0])) : 0.0;
      if (count > 1) out->call = a[1];
    } else if (what.kind == Value::Kind::function) {
      Value self = Value::of(std::move(out));
      Value made = call(what, self, a, count);
      return made.kind == Value::Kind::object ? made : self;
    } else if (name != "Object") {
      unknown = name.empty() ? "new" : std::string(name);
    }
    return Value::of(std::move(out));
  }

  // Runs from `at` to a return or the end.
  Value execute(std::size_t at, const Value& self) {
    const std::size_t floor = stack.size();
    while (running) {
      if (at >= code.size()) {
        stop("jump out of the script");
        break;
      }
      if (--budget < 0) {
        stop("the script does not come to an end");
        break;
      }
      const auto [kind, argument] = code[at];
      ++at;
      const auto op = static_cast<Op>(kind & 255u);
      const auto index = static_cast<int>(argument);
      const auto known = [&](const std::vector<std::string>& list) {
        if (argument < list.size()) return true;
        stop("damaged script");
        return false;
      };
      switch (op) {
        case kNothing: case kDebugFile: case kDebugLine: case kComponents: case kTryIn: case kTryOut:
        case kCatchIn: case kCatchOut:
          break;
        case kAssign: {
          Value value = pop();
          store(pop_plain(), value);
          push(std::move(value));
          break;
        }
        case kAdd: case kSubtract: case kMultiply: case kDivide: case kRemainder: {
          const Value b = pop();
          const Value a = pop();
          push(combine(op, a, b));
          break;
        }
        case kPlus: push(Value(to_number(pop()))); break;
        case kMinus: push(combine(kMultiply, pop(), Value(-1.0))); break;
        case kNot: push(Value::logical(!to_bool(pop()))); break;
        case kUpBefore: case kDownBefore: case kUp: case kDown: {
          const Value where = pop_plain();
          const double old = to_number(look(where));
          const double now = old + (op == kUpBefore || op == kUp ? 1.0 : -1.0);
          store(where, Value(now));
          push(Value(op == kUpBefore || op == kDownBefore ? now : old));
          break;
        }
        case kEqual: case kSame: case kUnequal: case kNotSame: {
          const Value b = pop();
          const Value a = pop();
          push(Value::logical(equal(a, b) == (op == kEqual || op == kSame)));
          break;
        }
        case kLess: case kLessEqual: case kMoreEqual: case kMore: {
          const double b = to_number(pop());
          const double a = to_number(pop());
          push(Value::logical(op == kLess ? a < b : op == kLessEqual ? a <= b : op == kMoreEqual ? a >= b : a > b));
          break;
        }
        case kBitAnd: case kBitXor: case kBitOr: case kShiftLeft: case kShiftRight: case kShiftPlain: {
          const auto bits = [&] {
            return static_cast<std::uint32_t>(static_cast<long long>(std::clamp(to_number(pop()), -4e9, 4e9)));
          };
          const std::uint32_t b = bits();
          const std::uint32_t a = bits();
          const std::uint32_t by = b & 31u;
          if (op == kShiftPlain) {
            push(Value(static_cast<double>(a >> by)));
            break;
          }
          std::uint32_t out = static_cast<std::uint32_t>(static_cast<std::int32_t>(a) >> by);
          if (op == kBitAnd) out = a & b;
          if (op == kBitXor) out = a ^ b;
          if (op == kBitOr) out = a | b;
          if (op == kShiftLeft) out = a << by;
          push(Value(static_cast<double>(static_cast<std::int32_t>(out))));
          break;
        }
        case kBitNot:
          push(Value(static_cast<double>(~static_cast<std::int32_t>(std::clamp(to_number(pop()), -2e9, 2e9)))));
          break;
        case kPush: push(stack.empty() ? Value{} : stack.back()); break;
        case kSwap:
          if (stack.size() >= 2) std::swap(stack[stack.size() - 1], stack[stack.size() - 2]);
          break;
        case kEndStatement: stack.resize(std::min(stack.size(), floor)); break;
        case kNull: push({}); break;
        case kEmptyArray: case kObject: {
          auto object = std::make_shared<Object>();
          if (op == kEmptyArray) object->kind = Object::Kind::array;
          push(Value::of(std::move(object)));
          break;
        }
        case kBool: push(Value::logical(argument != 0)); break;
        case kInt: push(Value(static_cast<double>(index))); break;
        case kFloat: {
          float value = 0.0f;
          std::memcpy(&value, &argument, sizeof(value));
          push(Value(static_cast<double>(std::isfinite(value) ? value : 0.0f)));
          break;
        }
        case kString:
          if (known(texts)) push(Value::marked(Value::Kind::text, index));
          break;
        case kFunction: push(Value::marked(Value::Kind::function, static_cast<int>(at - 1))); break;
        case kThis: push(self); break;
        case kLocal: push(Value::refer(Value::Where::local, index)); break;
        case kGlobal:
          if (known(names)) push(Value::refer(Value::Where::global, index));
          break;
        case kProperty: {
          if (!known(properties)) break;
          Value object = pop();
          if (object.kind == Value::Kind::object) {
            push(Value::refer(Value::Where::property, index, std::move(object.object)));
          } else {
            push(read_field(object, index));
          }
          break;
        }
        case kMethod: {
          if (!known(properties)) break;
          push(pop());
          push(Value::marked(Value::Kind::builtin, index));
          break;
        }
        case kSetProperty: {
          if (!known(properties)) break;
          Value value = pop();
          write_field(pop(), index, value);
          push(std::move(value));
          break;
        }
        case kAddProperty: {
          if (!known(properties)) break;
          const Value value = pop();
          write_field(stack.empty() ? Value{} : look(stack.back()), index, value);
          break;
        }
        case kIndex: case kIndexKeep: {
          const Value which = pop();
          Value object = pop();
          if (op == kIndexKeep) push(object);
          if (object.kind == Value::Kind::object && which.kind != Value::Kind::text) {
            push(Value::refer(Value::Where::element, 0, std::move(object.object), to_number(which)));
          } else {
            push(read_element(object, which));
          }
          break;
        }
        case kSetIndex: {
          Value value = pop();
          const Value which = pop();
          write_element(pop(), which, value);
          push(std::move(value));
          break;
        }
        case kAppend: {
          const Value value = pop();
          const Value list = stack.empty() ? Value{} : look(stack.back());
          if (list.kind == Value::Kind::object && list.object->items.size() < 4096) list.object->items.push_back(value);
          break;
        }
        case kJump: at = argument; break;
        case kJumpTrue:
          if (to_bool(pop())) at = argument;
          break;
        case kJumpFalse:
          if (!to_bool(pop())) at = argument;
          break;
        case kCallFunction: case kCallMethod: case kNew: {
          constexpr int kMost = 1024;
          if (index < 0 || index > kMost || stack.size() < static_cast<std::size_t>(index) + (op == kCallMethod ? 2 : 1)) {
            stop("damaged script");
            break;
          }
          // The arguments stay on the stack while they are used.
          const std::size_t first = stack.size() - static_cast<std::size_t>(index);
          for (std::size_t i = first; i < stack.size(); ++i) stack[i] = look(std::move(stack[i]));
          std::array<Value, 4> few;
          std::vector<Value> many;
          Value* arguments = few.data();
          if (static_cast<std::size_t>(index) > few.size()) {
            many.resize(static_cast<std::size_t>(index));
            arguments = many.data();
          }
          std::move(stack.begin() + static_cast<std::ptrdiff_t>(first), stack.end(), arguments);
          stack.resize(first);
          Value out;
          if (op == kCallMethod) {
            const Value method = pop_plain();
            const Value object = pop();
            out = call_method(object, method.at, arguments, index);
          } else {
            const Value what = pop();
            out = op == kNew ? construct(what, arguments, index) : call(what, {}, arguments, index);
          }
          push(std::move(out));
          break;
        }
        case kReturn: {
          Value out = pop();
          stack.resize(std::min(stack.size(), floor));
          return out;
        }
        case kVector: {
          if (index < 1 || index > 4) {
            stop("a vector of another size");
            break;
          }
          Four out{};
          for (int i = index; i-- > 0;) out[static_cast<std::size_t>(i)] = static_cast<float>(to_number(pop()));
          push(Value::of(out, index));
          break;
        }
        case kEnd: return {};
        default: stop("instruction " + std::to_string(kind & 255u)); break;
      }
    }
    return {};
  }
};

SceneScript::SceneScript() = default;
SceneScript::~SceneScript() = default;

const std::string& SceneScript::problem() const {
  static const std::string kNone;
  return impl_ ? impl_->problem : kNone;
}

bool SceneScript::start(SceneData& scene) {
  impl_ = std::make_unique<Impl>();
  Impl& d = *impl_;
  d.scene = &scene;
  if (!d.load(scene.script)) {
    d.problem = "no script";
    return false;
  }
  d.position = d.property_of("position");
  d.rotation = d.property_of("rotation");
  d.scale = d.property_of("scale");
  d.color = d.property_of("color");
  d.uv_offset = d.property_of("uv_offset");
  d.uv_scale = d.property_of("uv_scale");
  d.direction = d.property_of("direction");
  d.up = d.property_of("up");
  d.yfov = d.property_of("yfov");
  d.length = d.property_of("length");
  d.timer = d.property_of("timer");
  d.system = std::make_shared<Object>();
  d.system->kind = Object::Kind::system;
  d.math = std::make_shared<Object>();
  d.math->kind = Object::Kind::math;
  d.timers = std::make_shared<Object>();
  d.timers->kind = Object::Kind::array;
  d.stack.reserve(256);
  d.locals.reserve(512);
  d.changes.reserve(256);
  d.globals.resize(d.names.size());
  for (std::size_t i = 0; i < d.names.size(); ++i) {
    const std::string& name = d.names[i];
    Value& v = d.globals[i];
    if (name == "System") v = Value::of(d.system);
    if (name == "Math") v = Value::of(d.math);
    if (name.starts_with("INTERPOLATION_")) v = Value::of(name.ends_with("LINEAR") ? kLinear : kSmooth, 4);
    for (const char* maker : {"Array", "Object", "Actor", "Camera", "Light", "IntervalTimer", "OneShotTimer"}) {
      if (name == maker) v = Value::marked(Value::Kind::builtin, static_cast<int>(i));
    }
  }
  d.running = true;
  d.budget = 2'000'000;
  (void)d.execute(0, {});
  if (d.problem.empty() && !d.unknown.empty()) d.problem = "unknown to it: " + d.unknown;
  return d.running;
}

void SceneScript::update(double seconds) {
  if (!impl_ || !impl_->running) return;
  Impl& d = *impl_;
  d.budget = 200'000;
  for (Change& change : d.changes) {
    change.passed += seconds;
    int count = 0;
    Four* const here = d.place(change.kind, change.index, change.property, count);
    if (here == nullptr) continue;
    if (change.passed >= change.length) {
      *here = change.to;
      continue;
    }
    const float t = ease(change.curve, static_cast<float>(change.passed / change.length));
    for (std::size_t i = 0; i < 4; ++i) (*here)[i] = change.from[i] + (change.to[i] - change.from[i]) * t;
  }
  std::erase_if(d.changes, [](const Change& change) { return change.passed >= change.length; });
  // A timer may put another one in its own place.
  for (std::size_t i = 0; i < d.timers->items.size() && d.running; ++i) {
    const Link timer = d.timers->items[i].object;
    if (!timer || timer->kind != Object::Kind::timer) continue;
    timer->left -= seconds;
    for (int calls = 0; d.running && timer->left <= 0.0 && calls < 4; ++calls) {
      if (timer->once) {
        d.timers->items[i] = {};
        (void)d.call(timer->call, {}, nullptr, 0);
        break;
      }
      timer->left += std::max(timer->every, 1.0 / 240.0);
      (void)d.call(timer->call, {}, nullptr, 0);
      if (d.timers->items[i].object != timer) break;
    }
    if (timer->left < 0.0) timer->left = 0.0;  // a slow moment is not caught up
  }
}

}  // namespace xmb
