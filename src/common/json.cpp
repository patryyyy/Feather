#include "common/json.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <sstream>

namespace feather {
namespace {

constexpr int kMaxDepth = 512;

void AppendUtf8(std::string& out, uint32_t cp) {
  if (cp <= 0x7F) {
    out.push_back(static_cast<char>(cp));
  } else if (cp <= 0x7FF) {
    out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else if (cp <= 0xFFFF) {
    out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else {
    out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  }
}

int HexValue(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

class Parser {
 public:
  Parser(const std::string& text, std::string* error) : text_(text), error_(error) {}

  bool Run(Json* out) {
    SkipSpace();
    if (!ParseValue(out, 0)) return false;
    SkipSpace();
    if (pos_ != text_.size()) {
      Fail("unexpected trailing characters");
      return false;
    }
    return true;
  }

 private:
  void Fail(const std::string& message) {
    if (error_ && error_->empty()) {
      std::ostringstream ss;
      ss << message << " at byte " << pos_;
      *error_ = ss.str();
    }
  }

  bool Eof() const { return pos_ >= text_.size(); }
  char Peek() const { return Eof() ? '\0' : text_[pos_]; }
  char Get() { return Eof() ? '\0' : text_[pos_++]; }

  void SkipSpace() {
    while (!Eof()) {
      char c = text_[pos_];
      if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
        ++pos_;
      } else {
        break;
      }
    }
  }

  bool Match(char expected) {
    if (Peek() != expected) return false;
    ++pos_;
    return true;
  }

  bool ParseValue(Json* out, int depth) {
    if (depth > kMaxDepth) {
      Fail("nesting is too deep");
      return false;
    }
    SkipSpace();
    if (Eof()) {
      Fail("expected a value");
      return false;
    }
    char c = Peek();
    if (c == '{') return ParseObject(out, depth);
    if (c == '[') return ParseArray(out, depth);
    if (c == '"') {
      std::string s;
      if (!ParseString(&s)) return false;
      *out = Json(std::move(s));
      return true;
    }
    if (c == 't') {
      if (!Literal("true")) return false;
      *out = Json(true);
      return true;
    }
    if (c == 'f') {
      if (!Literal("false")) return false;
      *out = Json(false);
      return true;
    }
    if (c == 'n') {
      if (!Literal("null")) return false;
      *out = Json();
      return true;
    }
    if (c == '-' || (c >= '0' && c <= '9')) return ParseNumber(out);
    Fail("expected a value");
    return false;
  }

  bool Literal(const char* word) {
    const std::size_t n = std::strlen(word);
    if (text_.compare(pos_, n, word) != 0) {
      Fail(std::string("expected ") + word);
      return false;
    }
    pos_ += n;
    return true;
  }

  bool ParseString(std::string* out) {
    if (!Match('"')) {
      Fail("expected a string");
      return false;
    }
    out->clear();
    while (!Eof()) {
      unsigned char c = static_cast<unsigned char>(Get());
      if (c == '"') return true;
      if (c == '\\') {
        if (Eof()) {
          Fail("unfinished escape");
          return false;
        }
        char e = Get();
        switch (e) {
          case '"': out->push_back('"'); break;
          case '\\': out->push_back('\\'); break;
          case '/': out->push_back('/'); break;
          case 'b': out->push_back('\b'); break;
          case 'f': out->push_back('\f'); break;
          case 'n': out->push_back('\n'); break;
          case 'r': out->push_back('\r'); break;
          case 't': out->push_back('\t'); break;
          case 'u': {
            uint32_t cp = 0;
            if (!Hex4(&cp)) return false;
            if (cp >= 0xD800 && cp <= 0xDBFF) {
              if (pos_ + 6 <= text_.size() && text_[pos_] == '\\' && text_[pos_ + 1] == 'u') {
                pos_ += 2;
                uint32_t low = 0;
                if (!Hex4(&low)) return false;
                if (low >= 0xDC00 && low <= 0xDFFF) {
                  cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                } else {
                  AppendUtf8(*out, 0xFFFD);
                  cp = low;
                }
              } else {
                cp = 0xFFFD;
              }
            } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
              cp = 0xFFFD;
            }
            AppendUtf8(*out, cp);
            break;
          }
          default:
            Fail("unknown escape");
            return false;
        }
      } else {
        if (c < 0x20) {
          Fail("unescaped control character in string");
          return false;
        }
        out->push_back(static_cast<char>(c));
      }
    }
    Fail("unterminated string");
    return false;
  }

  bool Hex4(uint32_t* out) {
    if (pos_ + 4 > text_.size()) {
      Fail("short unicode escape");
      return false;
    }
    uint32_t value = 0;
    for (int i = 0; i < 4; ++i) {
      int h = HexValue(text_[pos_ + i]);
      if (h < 0) {
        Fail("bad unicode escape");
        return false;
      }
      value = (value << 4) | static_cast<uint32_t>(h);
    }
    pos_ += 4;
    *out = value;
    return true;
  }

  bool ParseNumber(Json* out) {
    std::size_t start = pos_;
    if (Peek() == '-') ++pos_;
    if (Eof() || !(Peek() >= '0' && Peek() <= '9')) {
      Fail("bad number");
      return false;
    }
    if (Peek() == '0') {
      ++pos_;
    } else {
      while (!Eof() && Peek() >= '0' && Peek() <= '9') ++pos_;
    }
    bool integral = true;
    if (Peek() == '.') {
      integral = false;
      ++pos_;
      if (Eof() || !(Peek() >= '0' && Peek() <= '9')) {
        Fail("bad fraction");
        return false;
      }
      while (!Eof() && Peek() >= '0' && Peek() <= '9') ++pos_;
    }
    if (Peek() == 'e' || Peek() == 'E') {
      integral = false;
      ++pos_;
      if (Peek() == '+' || Peek() == '-') ++pos_;
      if (Eof() || !(Peek() >= '0' && Peek() <= '9')) {
        Fail("bad exponent");
        return false;
      }
      while (!Eof() && Peek() >= '0' && Peek() <= '9') ++pos_;
    }
    std::string token = text_.substr(start, pos_ - start);
    if (integral) {
      errno = 0;
      char* end = nullptr;
      long long value = std::strtoll(token.c_str(), &end, 10);
      if (errno == 0 && end && *end == '\0') {
        *out = Json(static_cast<int64_t>(value));
        return true;
      }
    }
    errno = 0;
    char* end = nullptr;
    double value = std::strtod(token.c_str(), &end);
    if (errno != 0 || !end || *end != '\0' || !std::isfinite(value)) {
      Fail("bad number");
      return false;
    }
    *out = Json(value);
    return true;
  }

  bool ParseArray(Json* out, int depth) {
    Match('[');
    Json array = Json::Array();
    SkipSpace();
    if (Match(']')) {
      *out = std::move(array);
      return true;
    }
    while (true) {
      Json item;
      if (!ParseValue(&item, depth + 1)) return false;
      array.push_back(std::move(item));
      SkipSpace();
      if (Match(']')) break;
      if (!Match(',')) {
        Fail("expected ',' or ']'");
        return false;
      }
      SkipSpace();
    }
    *out = std::move(array);
    return true;
  }

  bool ParseObject(Json* out, int depth) {
    Match('{');
    Json object = Json::Object();
    SkipSpace();
    if (Match('}')) {
      *out = std::move(object);
      return true;
    }
    while (true) {
      SkipSpace();
      std::string key;
      if (!ParseString(&key)) return false;
      SkipSpace();
      if (!Match(':')) {
        Fail("expected ':'");
        return false;
      }
      Json value;
      if (!ParseValue(&value, depth + 1)) return false;
      object[key] = std::move(value);
      SkipSpace();
      if (Match('}')) break;
      if (!Match(',')) {
        Fail("expected ',' or '}'");
        return false;
      }
      SkipSpace();
    }
    *out = std::move(object);
    return true;
  }

  const std::string& text_;
  std::string* error_;
  std::size_t pos_ = 0;
};

void WriteIndent(std::string& out, int indent, int depth) {
  if (indent < 0) return;
  out.push_back('\n');
  out.append(static_cast<std::size_t>(indent * depth), ' ');
}

}  // namespace

Json::Json() = default;
Json::Json(std::nullptr_t) {}
Json::Json(bool value) : type_(Type::Bool), bool_(value) {}
Json::Json(int value) : type_(Type::Number), integral_(true), integer_(value), number_(value) {}
Json::Json(int64_t value) : type_(Type::Number), integral_(true), integer_(value), number_(static_cast<double>(value)) {}
Json::Json(double value) : type_(Type::Number), number_(value) {}
Json::Json(const char* value) : type_(Type::String), string_(value ? value : "") {}
Json::Json(std::string value) : type_(Type::String), string_(std::move(value)) {}

Json Json::Array() {
  Json value;
  value.type_ = Type::Array;
  return value;
}

Json Json::Object() {
  Json value;
  value.type_ = Type::Object;
  return value;
}

Json Json::Parse(const std::string& text, std::string* error) {
  std::string local_error;
  Parser parser(text, error ? error : &local_error);
  Json value;
  if (!parser.Run(&value)) return Json();
  return value;
}

bool Json::as_bool(bool fallback) const {
  if (type_ == Type::Bool) return bool_;
  if (type_ == Type::Number) return number_ != 0.0;
  return fallback;
}

int64_t Json::as_int64(int64_t fallback) const {
  if (type_ == Type::Number) {
    if (integral_) return integer_;
    if (std::isfinite(number_) && number_ >= static_cast<double>(std::numeric_limits<int64_t>::min()) &&
        number_ <= static_cast<double>(std::numeric_limits<int64_t>::max())) {
      return static_cast<int64_t>(number_);
    }
  }
  if (type_ == Type::Bool) return bool_ ? 1 : 0;
  return fallback;
}

double Json::as_double(double fallback) const {
  if (type_ == Type::Number) return number_;
  if (type_ == Type::Bool) return bool_ ? 1.0 : 0.0;
  return fallback;
}

const std::string& Json::as_string() const {
  static const std::string kEmpty;
  return type_ == Type::String ? string_ : kEmpty;
}

std::size_t Json::size() const {
  if (type_ == Type::Array) return array_.size();
  if (type_ == Type::Object) return object_.size();
  return 0;
}

bool Json::empty() const { return size() == 0; }

void Json::clear() {
  if (type_ == Type::Array) array_.clear();
  if (type_ == Type::Object) object_.clear();
}

Json& Json::operator[](const std::string& key) {
  if (type_ != Type::Object) {
    *this = Object();
  }
  for (auto& item : object_) {
    if (item.first == key) return item.second;
  }
  object_.emplace_back(key, Json());
  return object_.back().second;
}

const Json& Json::operator[](const std::string& key) const {
  static const Json kNull;
  if (type_ != Type::Object) return kNull;
  for (const auto& item : object_) {
    if (item.first == key) return item.second;
  }
  return kNull;
}

bool Json::has(const std::string& key) const { return find(key) != nullptr; }

Json* Json::find(const std::string& key) {
  if (type_ != Type::Object) return nullptr;
  for (auto& item : object_) {
    if (item.first == key) return &item.second;
  }
  return nullptr;
}

const Json* Json::find(const std::string& key) const {
  if (type_ != Type::Object) return nullptr;
  for (const auto& item : object_) {
    if (item.first == key) return &item.second;
  }
  return nullptr;
}

void Json::erase(const std::string& key) {
  if (type_ != Type::Object) return;
  for (auto it = object_.begin(); it != object_.end(); ++it) {
    if (it->first == key) {
      object_.erase(it);
      return;
    }
  }
}

Json& Json::operator[](std::size_t index) {
  if (type_ != Type::Array) *this = Array();
  if (index >= array_.size()) array_.resize(index + 1);
  return array_[index];
}

const Json& Json::operator[](std::size_t index) const {
  static const Json kNull;
  if (type_ != Type::Array || index >= array_.size()) return kNull;
  return array_[index];
}

void Json::push_back(Json value) {
  if (type_ != Type::Array) *this = Array();
  array_.push_back(std::move(value));
}

std::string Json::dump(int indent) const {
  std::string out;
  out.reserve(256);
  dump_to(out, indent, 0);
  return out;
}

void Json::dump_to(std::string& out, int indent, int depth) const {
  switch (type_) {
    case Type::Null:
      out += "null";
      break;
    case Type::Bool:
      out += bool_ ? "true" : "false";
      break;
    case Type::Number: {
      char buffer[64];
      if (integral_) {
        std::snprintf(buffer, sizeof(buffer), "%lld", static_cast<long long>(integer_));
      } else if (std::isfinite(number_)) {
        std::snprintf(buffer, sizeof(buffer), "%.17g", number_);
      } else {
        std::snprintf(buffer, sizeof(buffer), "null");
      }
      out += buffer;
      break;
    }
    case Type::String: {
      out.push_back('"');
      for (unsigned char c : string_) {
        switch (c) {
          case '"': out += "\\\""; break;
          case '\\': out += "\\\\"; break;
          case '\b': out += "\\b"; break;
          case '\f': out += "\\f"; break;
          case '\n': out += "\\n"; break;
          case '\r': out += "\\r"; break;
          case '\t': out += "\\t"; break;
          default:
            if (c < 0x20) {
              static const char* hex = "0123456789abcdef";
              out += "\\u00";
              out.push_back(hex[(c >> 4) & 0xF]);
              out.push_back(hex[c & 0xF]);
            } else {
              out.push_back(static_cast<char>(c));
            }
        }
      }
      out.push_back('"');
      break;
    }
    case Type::Array: {
      out.push_back('[');
      if (!array_.empty()) {
        for (std::size_t i = 0; i < array_.size(); ++i) {
          if (i) out.push_back(',');
          WriteIndent(out, indent, depth + 1);
          array_[i].dump_to(out, indent, depth + 1);
        }
        WriteIndent(out, indent, depth);
      }
      out.push_back(']');
      break;
    }
    case Type::Object: {
      out.push_back('{');
      if (!object_.empty()) {
        for (std::size_t i = 0; i < object_.size(); ++i) {
          if (i) out.push_back(',');
          WriteIndent(out, indent, depth + 1);
          Json key(object_[i].first);
          key.dump_to(out, -1, 0);
          out.push_back(':');
          if (indent >= 0) out.push_back(' ');
          object_[i].second.dump_to(out, indent, depth + 1);
        }
        WriteIndent(out, indent, depth);
      }
      out.push_back('}');
      break;
    }
  }
}

}  // namespace feather