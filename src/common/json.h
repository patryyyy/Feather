#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace feather {

// A small, dependency-free JSON value. Objects preserve insertion order, which keeps
// transcript.json readable and stable across turns.
class Json {
 public:
  enum class Type { Null, Bool, Number, String, Array, Object };

  Json();
  Json(std::nullptr_t);
  Json(bool value);
  Json(int value);
  Json(int64_t value);
  Json(double value);
  Json(const char* value);
  Json(std::string value);

  static Json Array();
  static Json Object();
  static Json Parse(const std::string& text, std::string* error = nullptr);

  Type type() const { return type_; }
  bool is_null() const { return type_ == Type::Null; }
  bool is_bool() const { return type_ == Type::Bool; }
  bool is_number() const { return type_ == Type::Number; }
  bool is_string() const { return type_ == Type::String; }
  bool is_array() const { return type_ == Type::Array; }
  bool is_object() const { return type_ == Type::Object; }

  bool as_bool(bool fallback = false) const;
  int64_t as_int64(int64_t fallback = 0) const;
  double as_double(double fallback = 0.0) const;
  const std::string& as_string() const;

  std::size_t size() const;
  bool empty() const;
  void clear();

  // Object access. A missing key on a non-const object is inserted as null.
  Json& operator[](const std::string& key);
  const Json& operator[](const std::string& key) const;
  bool has(const std::string& key) const;
  Json* find(const std::string& key);
  const Json* find(const std::string& key) const;
  void erase(const std::string& key);
  const std::vector<std::pair<std::string, Json>>& object_items() const { return object_; }

  // Array access.
  Json& operator[](std::size_t index);
  const Json& operator[](std::size_t index) const;
  void push_back(Json value);
  const std::vector<Json>& array_items() const { return array_; }
  std::vector<Json>& array_items() { return array_; }

  // Serialization. indent < 0 means compact.
  std::string dump(int indent = -1) const;

 private:
  Type type_ = Type::Null;
  bool bool_ = false;
  bool integral_ = false;
  int64_t integer_ = 0;
  double number_ = 0.0;
  std::string string_;
  std::vector<Json> array_;
  std::vector<std::pair<std::string, Json>> object_;

  void dump_to(std::string& out, int indent, int depth) const;
};

}  // namespace feather