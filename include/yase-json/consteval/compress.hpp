#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "yase-json/detail/crush_common.hpp"
#include "yase-json/detail/json_compress_common.hpp"
#include "yase-json/fixed_string.hpp"

namespace yase_json::ct {

namespace detail {

using yase_json::detail::append_utf8;
using yase_json::detail::count_delimiters;
using yase_json::detail::from_base62;
using yase_json::detail::encode_string;
using yase_json::detail::int_str_to_s;
using yase_json::detail::kMaxBase62DecimalDigits;
using yase_json::detail::kMaxBase62Digits;
using yase_json::detail::kMaxDecompressedBytes;
using yase_json::detail::kMaxDecompressedNodes;
using yase_json::detail::ConstevalOutputBuffer;
using yase_json::detail::kMaxDepth;
using yase_json::detail::make_schema_signature;
using yase_json::detail::number_decode_cost;
using yase_json::detail::reverse_string;
using yase_json::detail::s_to_int_str;
using yase_json::detail::split_preserving_empty;
using yase_json::detail::string_from_view;
using yase_json::detail::to_base62;
using yase_json::detail::utf8_to_utf16;

[[noreturn]] inline void consteval_compress_fail(char const* message) noexcept {
  (void)message;
  std::abort();
}

struct JsonValue {
  enum class Kind {
    Null,
    Bool,
    Number,
    String,
    Array,
    Object,
  };

  Kind kind = Kind::Null;
  bool boolean = false;
  std::string text;
  std::vector<size_t> children;
  std::vector<std::string> keys;
};

struct JsonDocument {
  std::vector<JsonValue> nodes;
};

struct ParsedJson {
  JsonDocument doc;
  size_t root = 0;
};

constexpr auto append_node(JsonDocument& doc, JsonValue&& value) -> size_t {
  doc.nodes.push_back(std::move(value));
  return doc.nodes.size() - 1;
}

constexpr auto compare_significand(std::string_view const digits, std::string_view const threshold) -> int {
  auto const length = digits.size() > threshold.size() ? digits.size() : threshold.size();
  for (size_t i = 0; i < length; ++i) {
    auto const digit = i < digits.size() ? digits[i] : '0';
    auto const expected = i < threshold.size() ? threshold[i] : '0';
    if (digit < expected) {
      return -1;
    }
    if (digit > expected) {
      return 1;
    }
  }
  return 0;
}

constexpr auto validate_double_range(std::string_view const number) -> bool {
  auto remaining = number;
  if (!remaining.empty() && remaining.front() == '-') {
    remaining.remove_prefix(1);
  }

  auto exp_pos = std::string_view::npos;
  for (size_t i = 0; i < remaining.size(); ++i) {
    if (remaining[i] == 'e' || remaining[i] == 'E') {
      exp_pos = i;
      break;
    }
  }
  auto const mantissa = exp_pos == std::string_view::npos ? remaining : remaining.substr(0, exp_pos);
  auto exponent = int64_t{0};
  if (exp_pos != std::string_view::npos) {
    auto exp = remaining.substr(exp_pos + 1);
    auto negative_exp = false;
    if (!exp.empty() && (exp.front() == '+' || exp.front() == '-')) {
      negative_exp = exp.front() == '-';
      exp.remove_prefix(1);
    }
    for (auto const c : exp) {
      if (c < '0' || c > '9') {
        return false;
      }
      if (exponent < 1'000'000) {
        exponent = exponent * 10 + (c - '0');
        if (exponent > 1'000'000) {
          exponent = 1'000'000;
        }
      }
    }
    if (negative_exp) {
      exponent = -exponent;
    }
  }

  auto const dot = mantissa.find('.');
  auto const integer = dot == std::string_view::npos ? mantissa : mantissa.substr(0, dot);
  auto const fraction = dot == std::string_view::npos ? std::string_view{} : mantissa.substr(dot + 1);

  auto integer_pos = size_t{0};
  while (integer_pos < integer.size() && integer[integer_pos] == '0') {
    ++integer_pos;
  }

  auto digits = std::string{};
  auto base_exponent = int64_t{0};
  if (integer_pos < integer.size()) {
    base_exponent = static_cast<int64_t>(integer.size() - 1 - integer_pos);
    digits.reserve((integer.size() - integer_pos) + fraction.size());
    digits.append(integer.data() + integer_pos, integer.size() - integer_pos);
    if (!fraction.empty()) {
      digits.append(fraction.data(), fraction.size());
    }
  } else {
    auto fraction_pos = size_t{0};
    while (fraction_pos < fraction.size() && fraction[fraction_pos] == '0') {
      ++fraction_pos;
    }
    if (fraction_pos == fraction.size()) {
      return true;
    }
    base_exponent = -static_cast<int64_t>(fraction_pos + 1);
    digits.reserve(fraction.size() - fraction_pos);
    digits.append(fraction.data() + fraction_pos, fraction.size() - fraction_pos);
  }

  auto const total_exponent = base_exponent + exponent;
  if (total_exponent > 308) {
    return false;
  }
  if (total_exponent == 308) {
    return compare_significand(digits, "17976931348623158079") <= 0;
  }
  return true;
}

struct JsonParser {
  std::string_view input;
  size_t pos = 0;
  JsonDocument doc;

  constexpr auto skip_whitespace() -> void {
    while (pos < input.size()) {
      auto const c = input[pos];
      if (c != ' ' && c != '\t' && c != '\n' && c != '\r') {
        break;
      }
      ++pos;
    }
  }

  constexpr auto parse_hex4() -> uint32_t {
    auto value = uint32_t{0};
    for (int i = 0; i < 4; ++i) {
      if (pos >= input.size()) {
        consteval_compress_fail("yase-json: consteval: invalid JSON unicode escape");
      }
      auto const c = input[pos++];
      auto digit = uint32_t{0};
      if (c >= '0' && c <= '9') {
        digit = static_cast<uint32_t>(c - '0');
      } else if (c >= 'a' && c <= 'f') {
        digit = static_cast<uint32_t>(c - 'a' + 10);
      } else if (c >= 'A' && c <= 'F') {
        digit = static_cast<uint32_t>(c - 'A' + 10);
      } else {
        consteval_compress_fail("yase-json: consteval: invalid JSON unicode escape");
      }
      value = value * 16 + digit;
    }
    return value;
  }

  constexpr auto parse_string() -> std::string {
    if (pos >= input.size() || input[pos] != '"') {
      consteval_compress_fail("yase-json: consteval: expected JSON string");
    }
    ++pos;
    auto output = std::string{};
    while (pos < input.size()) {
      auto const c = static_cast<unsigned char>(input[pos++]);
      if (c == '"') {
        return output;
      }
      if (c == '\\') {
        if (pos >= input.size()) {
          consteval_compress_fail("yase-json: consteval: unterminated JSON escape");
        }
        auto const escape = input[pos++];
        switch (escape) {
          case '"': output.push_back('"'); break;
          case '\\': output.push_back('\\'); break;
          case '/': output.push_back('/'); break;
          case 'b': output.push_back('\b'); break;
          case 'f': output.push_back('\f'); break;
          case 'n': output.push_back('\n'); break;
          case 'r': output.push_back('\r'); break;
          case 't': output.push_back('\t'); break;
          case 'u': {
            auto code_point = parse_hex4();
            if (code_point >= 0xD800 && code_point <= 0xDBFF) {
              if (pos + 1 >= input.size() || input[pos] != '\\' || input[pos + 1] != 'u') {
                consteval_compress_fail("yase-json: consteval: invalid JSON surrogate pair");
              }
              pos += 2;
              auto const low = parse_hex4();
              if (low < 0xDC00 || low > 0xDFFF) {
                consteval_compress_fail("yase-json: consteval: invalid JSON surrogate pair");
              }
              code_point = 0x10000 + ((code_point - 0xD800) << 10) + (low - 0xDC00);
            } else if (code_point >= 0xDC00 && code_point <= 0xDFFF) {
              consteval_compress_fail("yase-json: consteval: invalid JSON surrogate pair");
            }
            append_utf8(output, code_point);
            break;
          }
          default:
            consteval_compress_fail("yase-json: consteval: invalid JSON escape");
        }
      } else if (c < 0x20) {
        consteval_compress_fail("yase-json: consteval: unescaped JSON control character");
      } else {
        output.push_back(static_cast<char>(c));
      }
    }
    consteval_compress_fail("yase-json: consteval: unterminated JSON string");
  }

  constexpr auto parse_number_lexeme() -> std::string {
    auto const start = pos;
    if (pos < input.size() && input[pos] == '-') {
      ++pos;
    }
    if (pos >= input.size()) {
      consteval_compress_fail("yase-json: consteval: invalid JSON number");
    }
    if (input[pos] == '0') {
      ++pos;
      if (pos < input.size() && input[pos] >= '0' && input[pos] <= '9') {
        consteval_compress_fail("yase-json: consteval: invalid JSON number");
      }
    } else if (input[pos] >= '1' && input[pos] <= '9') {
      while (pos < input.size() && input[pos] >= '0' && input[pos] <= '9') {
        ++pos;
      }
    } else {
      consteval_compress_fail("yase-json: consteval: invalid JSON number");
    }

    if (pos < input.size() && input[pos] == '.') {
      ++pos;
      if (pos >= input.size() || input[pos] < '0' || input[pos] > '9') {
        consteval_compress_fail("yase-json: consteval: invalid JSON number");
      }
      while (pos < input.size() && input[pos] >= '0' && input[pos] <= '9') {
        ++pos;
      }
    }
    if (pos < input.size() && (input[pos] == 'e' || input[pos] == 'E')) {
      ++pos;
      if (pos < input.size() && (input[pos] == '+' || input[pos] == '-')) {
        ++pos;
      }
      if (pos >= input.size() || input[pos] < '0' || input[pos] > '9') {
        consteval_compress_fail("yase-json: consteval: invalid JSON number");
      }
      while (pos < input.size() && input[pos] >= '0' && input[pos] <= '9') {
        ++pos;
      }
    }
    auto lexeme = string_from_view(input.substr(start, pos - start));
    if (!validate_double_range(lexeme)) {
      consteval_compress_fail("yase-json: consteval: JSON number out of range");
    }
    return lexeme;
  }

  constexpr auto match_literal(std::string_view const literal) -> bool {
    if (input.substr(pos, literal.size()) != literal) {
      return false;
    }
    pos += literal.size();
    return true;
  }

  constexpr auto parse_value(size_t const depth) -> size_t {
    if (depth >= kMaxDepth) {
      consteval_compress_fail("yase-json: consteval: JSON depth limit exceeded");
    }
    skip_whitespace();
    if (pos >= input.size()) {
      consteval_compress_fail("yase-json: consteval: unexpected end of JSON");
    }

    auto const c = input[pos];
    if (c == 'n') {
      if (!match_literal("null")) {
        consteval_compress_fail("yase-json: consteval: invalid JSON literal");
      }
      auto node = JsonValue{};
      return append_node(doc, std::move(node));
    }
    if (c == 't') {
      if (!match_literal("true")) {
        consteval_compress_fail("yase-json: consteval: invalid JSON literal");
      }
      auto node = JsonValue{};
      node.kind = JsonValue::Kind::Bool;
      node.boolean = true;
      return append_node(doc, std::move(node));
    }
    if (c == 'f') {
      if (!match_literal("false")) {
        consteval_compress_fail("yase-json: consteval: invalid JSON literal");
      }
      auto node = JsonValue{};
      node.kind = JsonValue::Kind::Bool;
      node.boolean = false;
      return append_node(doc, std::move(node));
    }
    if (c == '"') {
      auto node = JsonValue{};
      node.kind = JsonValue::Kind::String;
      node.text = parse_string();
      return append_node(doc, std::move(node));
    }
    if (c == '-' || (c >= '0' && c <= '9')) {
      auto node = JsonValue{};
      node.kind = JsonValue::Kind::Number;
      node.text = parse_number_lexeme();
      return append_node(doc, std::move(node));
    }
    if (c == '[') {
      ++pos;
      auto children = std::vector<size_t>{};
      skip_whitespace();
      if (pos < input.size() && input[pos] == ']') {
        ++pos;
      } else {
        while (true) {
          children.push_back(parse_value(depth + 1));
          skip_whitespace();
          if (pos >= input.size()) {
            consteval_compress_fail("yase-json: consteval: unterminated JSON array");
          }
          if (input[pos] == ']') {
            ++pos;
            break;
          }
          if (input[pos] != ',') {
            consteval_compress_fail("yase-json: consteval: invalid JSON array");
          }
          ++pos;
        }
      }
      auto node = JsonValue{};
      node.kind = JsonValue::Kind::Array;
      node.children = std::move(children);
      return append_node(doc, std::move(node));
    }
    if (c == '{') {
      ++pos;
      auto keys = std::vector<std::string>{};
      auto children = std::vector<size_t>{};
      skip_whitespace();
      if (pos < input.size() && input[pos] == '}') {
        ++pos;
      } else {
        while (true) {
          skip_whitespace();
          auto key = parse_string();
          skip_whitespace();
          if (pos >= input.size() || input[pos] != ':') {
            consteval_compress_fail("yase-json: consteval: invalid JSON object");
          }
          ++pos;
          auto const child = parse_value(depth + 1);
          auto replaced = false;
          for (size_t i = 0; i < keys.size(); ++i) {
            if (keys[i] == key) {
              children[i] = child;
              replaced = true;
              break;
            }
          }
          if (!replaced) {
            keys.push_back(std::move(key));
            children.push_back(child);
          }
          skip_whitespace();
          if (pos >= input.size()) {
            consteval_compress_fail("yase-json: consteval: unterminated JSON object");
          }
          if (input[pos] == '}') {
            ++pos;
            break;
          }
          if (input[pos] != ',') {
            consteval_compress_fail("yase-json: consteval: invalid JSON object");
          }
          ++pos;
        }
      }
      auto node = JsonValue{};
      node.kind = JsonValue::Kind::Object;
      node.keys = std::move(keys);
      node.children = std::move(children);
      return append_node(doc, std::move(node));
    }
    consteval_compress_fail("yase-json: consteval: invalid JSON value");
  }
};

inline constexpr auto parse_json(std::string_view const input) -> ParsedJson {
  if (!utf8_to_utf16(input)) {
    consteval_compress_fail("yase-json: consteval: invalid UTF-8 input");
  }
  auto parser = JsonParser{};
  parser.input = input;
  parser.skip_whitespace();
  auto const root = parser.parse_value(0);
  parser.skip_whitespace();
  if (parser.pos != input.size()) {
    consteval_compress_fail("yase-json: consteval: trailing characters after JSON");
  }
  return {std::move(parser.doc), root};
}

constexpr auto append_json_string(std::string& output, std::string_view const value) -> void {
  constexpr auto hex = std::string_view{"0123456789abcdef"};
  output.push_back('"');
  for (auto const raw : value) {
    auto const c = static_cast<unsigned char>(raw);
    switch (c) {
      case '"': output += "\\\""; break;
      case '\\': output += "\\\\"; break;
      case '\b': output += "\\b"; break;
      case '\f': output += "\\f"; break;
      case '\n': output += "\\n"; break;
      case '\r': output += "\\r"; break;
      case '\t': output += "\\t"; break;
      default:
        if (c < 0x20) {
          output += "\\u00";
          output.push_back(hex[c >> 4]);
          output.push_back(hex[c & 0x0F]);
        } else {
          output.push_back(static_cast<char>(c));
        }
        break;
    }
  }
  output.push_back('"');
}

constexpr auto serialize_json(JsonDocument const& doc, size_t const index, std::string& output) -> void {
  auto const& value = doc.nodes[index];
  switch (value.kind) {
    case JsonValue::Kind::Null:
      output += "null";
      break;
    case JsonValue::Kind::Bool:
      output += value.boolean ? "true" : "false";
      break;
    case JsonValue::Kind::Number:
      output += value.text;
      break;
    case JsonValue::Kind::Array:
      output.push_back('[');
      for (size_t i = 0; i < value.children.size(); ++i) {
        if (i != 0) {
          output.push_back(',');
        }
        serialize_json(doc, value.children[i], output);
      }
      output.push_back(']');
      break;
    case JsonValue::Kind::String:
      append_json_string(output, value.text);
      break;
    case JsonValue::Kind::Object:
      output.push_back('{');
      for (size_t i = 0; i < value.children.size(); ++i) {
        if (i != 0) {
          output.push_back(',');
        }
        append_json_string(output, value.keys[i]);
        output.push_back(':');
        serialize_json(doc, value.children[i], output);
      }
      output.push_back('}');
      break;
  }
}

struct ConstexprStringMap {
  struct Entry {
    std::string key{};
    std::string value{};
    bool occupied = false;
  };

  std::vector<Entry> table{};
  size_t count = 0;

  static constexpr auto hash(std::string_view const key) noexcept -> uint64_t {
    auto value = uint64_t{14695981039346656037ull};
    for (auto const raw : key) {
      value ^= static_cast<unsigned char>(raw);
      value *= uint64_t{1099511628211ull};
    }
    return value;
  }

  constexpr auto find(std::string_view const key) const -> std::string const* {
    if (table.empty()) {
      return nullptr;
    }
    auto const mask = table.size() - 1;
    auto index = static_cast<size_t>(hash(key)) & mask;
    while (table[index].occupied) {
      if (table[index].key == key) {
        return &table[index].value;
      }
      index = (index + 1) & mask;
    }
    return nullptr;
  }

  constexpr auto insert(std::string key, std::string value) -> void {
    if (table.empty()) {
      table.resize(16);
    } else if ((count + 1) * 2 > table.size()) {
      rehash(table.size() * 2);
    }
    auto const mask = table.size() - 1;
    auto index = static_cast<size_t>(hash(key)) & mask;
    while (table[index].occupied) {
      if (table[index].key == key) {
        table[index].value = std::move(value);
        return;
      }
      index = (index + 1) & mask;
    }
    table[index].occupied = true;
    table[index].key = std::move(key);
    table[index].value = std::move(value);
    ++count;
  }

  constexpr auto rehash(size_t const new_size) -> void {
    auto old = std::move(table);
    table = std::vector<Entry>(new_size);
    count = 0;
    auto const mask = table.size() - 1;
    for (auto& entry : old) {
      if (!entry.occupied) {
        continue;
      }
      auto index = static_cast<size_t>(hash(entry.key)) & mask;
      while (table[index].occupied) {
        index = (index + 1) & mask;
      }
      table[index] = std::move(entry);
      ++count;
    }
  }
};

struct CompressionMemory {
  std::vector<std::string> values;
  ConstexprStringMap value_cache;
  ConstexprStringMap schema_cache;

  constexpr auto get_value_key(std::string value) -> std::string {
    if (auto const* cached = value_cache.find(value)) {
      return *cached;
    }
    auto const key = to_base62(values.size());
    values.push_back(std::move(value));
    value_cache.insert(values.back(), key);
    return key;
  }

  constexpr auto get_schema(std::vector<std::string> const& keys) -> std::string {
    auto signature = make_schema_signature(keys);
    if (auto const* cached = schema_cache.find(signature)) {
      return *cached;
    }

    auto encoded = std::string{"a"};
    for (auto const& key : keys) {
      encoded.push_back('|');
      encoded += get_value_key(encode_string(key));
    }
    if (encoded == "a") {
      encoded = "a|";
    }

    auto const schema_key = get_value_key(std::move(encoded));
    schema_cache.insert(std::move(signature), schema_key);
    return schema_key;
  }
};

constexpr auto decimal_significant_digits(std::string_view digits) noexcept -> size_t {
  while (!digits.empty() && digits.front() == '0') {
    digits.remove_prefix(1);
  }
  return digits.size();
}

constexpr auto base62_digits_length(std::string_view encoded) noexcept -> size_t {
  if (!encoded.empty() && encoded.front() == ':') {
    encoded.remove_prefix(1);
  }
  return encoded.size();
}

constexpr auto check_decimal_component_length(std::string_view digits) -> void {
  if (decimal_significant_digits(digits) > kMaxBase62DecimalDigits) {
    consteval_compress_fail("yase-json: ct::compress: number encoding too long");
  }
}

constexpr auto check_encoded_component_length(std::string_view encoded) -> void {
  if (base62_digits_length(encoded) > kMaxBase62Digits) {
    consteval_compress_fail("yase-json: ct::compress: number encoding too long");
  }
}

constexpr auto encode_number_lexeme(std::string_view const lexeme) -> std::string {
  if (!validate_double_range(lexeme)) {
    consteval_compress_fail("yase-json: ct::compress: number out of range");
  }
  auto remaining = lexeme;
  auto negative = false;
  if (!remaining.empty() && remaining.front() == '-') {
    negative = true;
    remaining.remove_prefix(1);
  }

  auto exp_pos = remaining.find('e');
  if (exp_pos == std::string_view::npos) {
    exp_pos = remaining.find('E');
  }
  auto const mantissa = exp_pos == std::string_view::npos ? remaining : remaining.substr(0, exp_pos);
  auto const exp = exp_pos == std::string_view::npos ? std::string_view{} : remaining.substr(exp_pos + 1);

  auto const dot_pos = mantissa.find('.');
  auto const integer = dot_pos == std::string_view::npos ? mantissa : mantissa.substr(0, dot_pos);
  auto frac = dot_pos == std::string_view::npos ? std::string_view{} : mantissa.substr(dot_pos + 1);
  if (frac.empty() && !exp.empty()) {
    frac = "0";
  }

  auto is_zero_digits = [](std::string_view const digits) {
    for (auto const c : digits) {
      if (c != '0') {
        return false;
      }
    }
    return true;
  };
  if (is_zero_digits(integer) && is_zero_digits(frac)) {
    return "n|0";
  }

  check_decimal_component_length(integer);
  auto encoded = int_str_to_s(integer);
  check_encoded_component_length(encoded);
  if (!frac.empty() || !exp.empty()) {
    auto reversed_frac = reverse_string(frac);
    check_decimal_component_length(reversed_frac);
    auto frac_encoded = int_str_to_s(reversed_frac);
    check_encoded_component_length(frac_encoded);
    encoded.push_back('.');
    encoded += frac_encoded;
  }
  if (!exp.empty()) {
    auto exponent = exp;
    encoded.push_back('.');
    if (exponent.front() == '-') {
      encoded.push_back('-');
      exponent.remove_prefix(1);
    } else if (exponent.front() == '+') {
      exponent.remove_prefix(1);
    }
    check_decimal_component_length(exponent);
    auto exponent_encoded = int_str_to_s(exponent);
    check_encoded_component_length(exponent_encoded);
    encoded += exponent_encoded;
  }

  auto result = std::string{"n|"};
  if (negative) {
    result.push_back('-');
  }
  result += encoded;
  return result;
}

constexpr auto add_value(JsonDocument const& doc, size_t const index, bool const array_element,
                         size_t const depth, CompressionMemory& memory) -> std::string {
  if (depth >= kMaxDepth) {
    consteval_compress_fail("yase-json: ct::compress: compression depth limit exceeded");
  }
  auto const& value = doc.nodes[index];
  switch (value.kind) {
    case JsonValue::Kind::Null:
      return array_element ? std::string{"_"} : std::string{};
    case JsonValue::Kind::Bool:
      return memory.get_value_key(value.boolean ? "b|T" : "b|F");
    case JsonValue::Kind::Number:
      return memory.get_value_key(encode_number_lexeme(value.text));
    case JsonValue::Kind::String:
      return memory.get_value_key(encode_string(value.text));
    case JsonValue::Kind::Array: {
      auto encoded = std::string{"a"};
      for (auto const child : value.children) {
        encoded.push_back('|');
        encoded += add_value(doc, child, true, depth + 1, memory);
      }
      if (encoded == "a") {
        encoded = "a|";
      }
      return memory.get_value_key(std::move(encoded));
    }
    case JsonValue::Kind::Object: {
      if (value.children.empty()) {
        return memory.get_value_key("o|");
      }
      auto encoded = std::string{"o|"};
      encoded += memory.get_schema(value.keys);
      for (auto const child : value.children) {
        encoded.push_back('|');
        encoded += add_value(doc, child, false, depth + 1, memory);
      }
      return memory.get_value_key(std::move(encoded));
    }
  }
  consteval_compress_fail("yase-json: ct::compress: unsupported JSON value");
}

constexpr auto serialize_compressed(std::vector<std::string> const& values, std::string const& root_key)
  -> std::string {
  auto output = std::string{"[["};
  for (size_t i = 0; i < values.size(); ++i) {
    if (i != 0) {
      output.push_back(',');
    }
    append_json_string(output, values[i]);
  }
  output += "],";
  append_json_string(output, root_key);
  output.push_back(']');
  return output;
}

inline constexpr auto compress_to_string(std::string_view const input) -> std::string {
  auto const parsed = parse_json(input);
  auto memory = CompressionMemory{};
  auto const root_key = add_value(parsed.doc, parsed.root, false, 0, memory);
  return serialize_compressed(memory.values, root_key);
}

template <FixedString Input>
[[nodiscard]] consteval auto compress_to_buffer() -> ConstevalOutputBuffer {
  auto const result = compress_to_string(Input.sv());
  ConstevalOutputBuffer out{};
  if (result.size() > out.data.size()) {
    consteval_compress_fail("yase-json: ct::compress: output exceeds internal buffer");
  }
  out.length = result.size();
  for (size_t i = 0; i < result.size(); ++i) {
    out.data[i] = result[i];
  }
  return out;
}

constexpr auto decode_compressed_number(std::string_view const encoded) -> std::string {
  auto remaining = encoded;
  auto negative = false;
  if (!remaining.empty() && remaining.front() == '-') {
    negative = true;
    remaining.remove_prefix(1);
  }
  if (remaining.empty()) {
    consteval_compress_fail("yase-json: ct::decompress: invalid number");
  }

  auto const first_dot = remaining.find('.');
  auto number = std::string{};
  if (first_dot == std::string_view::npos) {
    auto integer = s_to_int_str(remaining);
    if (!integer) {
      consteval_compress_fail("yase-json: ct::decompress: invalid number");
    }
    number = std::move(*integer);
  } else {
    auto integer = s_to_int_str(remaining.substr(0, first_dot));
    if (!integer) {
      consteval_compress_fail("yase-json: ct::decompress: invalid number");
    }
    auto const remainder = remaining.substr(first_dot + 1);
    auto const second_dot = remainder.find('.');
    auto fraction = s_to_int_str(remainder.substr(0, second_dot));
    if (!fraction) {
      consteval_compress_fail("yase-json: ct::decompress: invalid number");
    }
    number = std::move(*integer);
    number.push_back('.');
    number += reverse_string(*fraction);

    if (second_dot != std::string_view::npos) {
      auto exponent_part = remainder.substr(second_dot + 1);
      if (exponent_part.empty() || exponent_part == "-") {
        consteval_compress_fail("yase-json: ct::decompress: invalid number exponent");
      }
      auto const exponent_negative = exponent_part.front() == '-';
      auto exponent = s_to_int_str(exponent_negative ? exponent_part.substr(1) : exponent_part);
      if (!exponent) {
        consteval_compress_fail("yase-json: ct::decompress: invalid number exponent");
      }
      number.push_back('e');
      if (exponent_negative) {
        number.push_back('-');
      }
      number += *exponent;
    }
  }

  if (!validate_double_range(number)) {
    consteval_compress_fail("yase-json: ct::decompress: number out of range");
  }
  if (negative) {
    auto signed_number = std::string{"-"};
    signed_number += number;
    return signed_number;
  }
  return number;
}

constexpr auto decode_node(JsonDocument const& source, JsonDocument& out, std::string_view const key,
                           size_t const values_index, size_t const depth, size_t& node_count,
                           size_t& byte_count, bool count_node = true) -> size_t;

constexpr auto add_decoded_bytes(size_t& byte_count, size_t const amount) -> void {
  if (amount > kMaxDecompressedBytes - byte_count) {
    consteval_compress_fail("yase-json: ct::decompress: byte limit exceeded");
  }
  byte_count += amount;
}

constexpr auto decode_array(JsonDocument const& source, JsonDocument& out, std::string_view const encoded,
                            size_t const values_index, size_t const depth, size_t& node_count,
                            size_t& byte_count) -> size_t {
  auto node = JsonValue{};
  node.kind = JsonValue::Kind::Array;
  if (encoded == "a|") {
    return append_node(out, std::move(node));
  }

  auto const child_count = count_delimiters(encoded);
  auto const max_nodes = kMaxDecompressedNodes - node_count;
  if (child_count > max_nodes) {
    consteval_compress_fail("yase-json: ct::decompress: node limit exceeded");
  }
  node_count += child_count;
  auto const parts = split_preserving_empty(encoded);
  node.children.reserve(parts.size() - 1);
  for (size_t i = 1; i < parts.size(); ++i) {
    node.children.push_back(
      decode_node(source, out, parts[i], values_index, depth + 1, node_count, byte_count, false));
  }
  return append_node(out, std::move(node));
}

constexpr auto lookup_schema_encoded(JsonDocument const& source, std::string_view const key,
                                     size_t const values_index) -> std::string_view {
  auto const index = from_base62(key);
  if (!index) {
    consteval_compress_fail("yase-json: ct::decompress: invalid value key");
  }
  auto const& values_node = source.nodes[values_index];
  if (*index >= values_node.children.size()) {
    consteval_compress_fail("yase-json: ct::decompress: value key out of range");
  }
  auto const& encoded_node = source.nodes[values_node.children[*index]];
  if (encoded_node.kind != JsonValue::Kind::String) {
    consteval_compress_fail("yase-json: ct::decompress: encoded value must be a string");
  }
  return encoded_node.text;
}

constexpr auto decode_schema_plain_string(std::string_view const encoded, size_t& byte_count) -> std::string {
  if (encoded.size() > 1 && encoded[1] == '|') {
    switch (encoded[0]) {
      case 's':
        add_decoded_bytes(byte_count, encoded.size() - 2);
        return string_from_view(encoded.substr(2));
      case 'a':
      case 'b':
      case 'n':
      case 'N':
      case 'o':
        consteval_compress_fail("yase-json: ct::decompress: object key schema must be string or array");
      default:
        break;
    }
  }
  add_decoded_bytes(byte_count, encoded.size());
  return string_from_view(encoded);
}

constexpr auto decode_schema_key(JsonDocument const& source, std::string_view const key,
                                 size_t const values_index, size_t& byte_count) -> std::string {
  auto const encoded = lookup_schema_encoded(source, key, values_index);
  if (encoded.size() > 1 && encoded[1] == '|') {
    switch (encoded[0]) {
      case 'a':
      case 'b':
      case 'n':
      case 'N':
      case 'o':
        consteval_compress_fail("yase-json: ct::decompress: object key must be a string");
      default:
        break;
    }
  }
  return decode_schema_plain_string(encoded, byte_count);
}

constexpr auto decode_schema(JsonDocument const& source, std::string_view const key,
                             size_t const values_index, size_t& node_count,
                             size_t& byte_count) -> std::vector<std::string> {
  auto const encoded = lookup_schema_encoded(source, key, values_index);
  if (encoded.size() > 1 && encoded[1] == '|' && encoded[0] == 'a') {
    add_decoded_bytes(byte_count, encoded.size());
    if (encoded == "a|") {
      return {};
    }
    auto const key_count = count_delimiters(encoded);
    auto const max_nodes = kMaxDecompressedNodes - node_count;
    if (key_count > max_nodes) {
      consteval_compress_fail("yase-json: ct::decompress: node limit exceeded");
    }
    node_count += key_count;
    auto const parts = split_preserving_empty(encoded);
    auto keys = std::vector<std::string>{};
    keys.reserve(parts.size() - 1);
    for (size_t i = 1; i < parts.size(); ++i) {
      keys.push_back(decode_schema_key(source, parts[i], values_index, byte_count));
    }
    return keys;
  }
  if (encoded.size() > 1 && encoded[1] == '|') {
    switch (encoded[0]) {
      case 'b':
      case 'n':
      case 'N':
      case 'o':
        consteval_compress_fail("yase-json: ct::decompress: object key schema must be string or array");
      default:
        break;
    }
  }
  auto keys = std::vector<std::string>{};
  keys.push_back(decode_schema_plain_string(encoded, byte_count));
  return keys;
}

constexpr auto decode_object(JsonDocument const& source, JsonDocument& out, std::string_view const encoded,
                             size_t const values_index, size_t const depth, size_t& node_count,
                             size_t& byte_count) -> size_t {
  if (encoded == "o|") {
    auto node = JsonValue{};
    node.kind = JsonValue::Kind::Object;
    return append_node(out, std::move(node));
  }

  auto const child_count = count_delimiters(encoded);
  auto const max_nodes = kMaxDecompressedNodes - node_count;
  if (child_count > max_nodes) {
    consteval_compress_fail("yase-json: ct::decompress: node limit exceeded");
  }
  node_count += child_count;
  auto const parts = split_preserving_empty(encoded);
  if (parts.size() < 2) {
    consteval_compress_fail("yase-json: ct::decompress: malformed object encoding");
  }

  auto keys = decode_schema(source, parts[1], values_index, node_count, byte_count);

  if (parts.size() - 2 != keys.size()) {
    consteval_compress_fail("yase-json: ct::decompress: object key/value count mismatch");
  }

  auto children = std::vector<size_t>{};
  children.reserve(keys.size());
  for (size_t i = 0; i < keys.size(); ++i) {
    children.push_back(
      decode_node(source, out, parts[i + 2], values_index, depth + 1, node_count, byte_count, false));
  }

  auto node = JsonValue{};
  node.kind = JsonValue::Kind::Object;
  for (size_t i = 0; i < keys.size(); ++i) {
    auto duplicate = false;
    for (auto const& existing : node.keys) {
      if (existing == keys[i]) {
        duplicate = true;
        break;
      }
    }
    if (!duplicate) {
      node.keys.push_back(std::move(keys[i]));
      node.children.push_back(children[i]);
    }
  }
  return append_node(out, std::move(node));
}

constexpr auto decode_node(JsonDocument const& source, JsonDocument& out, std::string_view const key,
                           size_t const values_index, size_t const depth, size_t& node_count,
                           size_t& byte_count, bool const count_node) -> size_t {
  if (depth >= kMaxDepth) {
    consteval_compress_fail("yase-json: ct::decompress: depth limit exceeded");
  }
  if (count_node && ++node_count > kMaxDecompressedNodes) {
    consteval_compress_fail("yase-json: ct::decompress: node limit exceeded");
  }
  if (key.empty() || key == "_") {
    auto node = JsonValue{};
    return append_node(out, std::move(node));
  }

  auto const index = from_base62(key);
  if (!index) {
    consteval_compress_fail("yase-json: ct::decompress: invalid value key");
  }
  auto const& values_node = source.nodes[values_index];
  if (*index >= values_node.children.size()) {
    consteval_compress_fail("yase-json: ct::decompress: value key out of range");
  }
  auto const& encoded_node = source.nodes[values_node.children[*index]];
  if (encoded_node.kind != JsonValue::Kind::String) {
    consteval_compress_fail("yase-json: ct::decompress: encoded value must be a string");
  }
  auto const& encoded = encoded_node.text;

  if (encoded.size() > 1 && encoded[1] == '|') {
    switch (encoded[0]) {
      case 'a':
        add_decoded_bytes(byte_count, encoded.size());
        return decode_array(source, out, encoded, values_index, depth, node_count, byte_count);
      case 'b': {
        if (encoded != "b|T" && encoded != "b|F") {
          consteval_compress_fail("yase-json: ct::decompress: unknown boolean encoding");
        }
        auto node = JsonValue{};
        node.kind = JsonValue::Kind::Bool;
        node.boolean = encoded == "b|T";
        return append_node(out, std::move(node));
      }
      case 'n': {
        add_decoded_bytes(byte_count, number_decode_cost(std::string_view{encoded}.substr(2)));
        auto node = JsonValue{};
        node.kind = JsonValue::Kind::Number;
        node.text = decode_compressed_number(std::string_view{encoded}.substr(2));
        return append_node(out, std::move(node));
      }
      case 'N':
        consteval_compress_fail("yase-json: ct::decompress: special number is not supported");
      case 'o':
        add_decoded_bytes(byte_count, encoded.size());
        return decode_object(source, out, encoded, values_index, depth, node_count, byte_count);
      case 's': {
        add_decoded_bytes(byte_count, encoded.size() - 2);
        auto node = JsonValue{};
        node.kind = JsonValue::Kind::String;
        node.text = string_from_view(std::string_view{encoded}.substr(2));
        return append_node(out, std::move(node));
      }
      default:
        break;
    }
  }

  add_decoded_bytes(byte_count, encoded.size());
  auto node = JsonValue{};
  node.kind = JsonValue::Kind::String;
  node.text = string_from_view(encoded);
  return append_node(out, std::move(node));
}

inline constexpr auto decompress_to_string(std::string_view const input) -> std::string {
  auto const parsed = parse_json(input);
  auto const& root_node = parsed.doc.nodes[parsed.root];
  if (root_node.kind != JsonValue::Kind::Array || root_node.children.size() != 2) {
    consteval_compress_fail("yase-json: ct::decompress: root must be a 2-element array");
  }

  auto const values_index = root_node.children[0];
  auto const root_key_index = root_node.children[1];
  auto const& values_node = parsed.doc.nodes[values_index];
  auto const& root_key_node = parsed.doc.nodes[root_key_index];
  if (values_node.kind != JsonValue::Kind::Array) {
    consteval_compress_fail("yase-json: ct::decompress: values must be an array");
  }
  if (root_key_node.kind != JsonValue::Kind::String) {
    consteval_compress_fail("yase-json: ct::decompress: root key must be a string");
  }

  auto out = JsonDocument{};
  auto node_count = size_t{0};
  auto byte_count = size_t{0};
  auto const out_root =
    decode_node(parsed.doc, out, root_key_node.text, values_index, 0, node_count, byte_count);

  auto result = std::string{};
  serialize_json(out, out_root, result);
  return result;
}

template <FixedString Input>
[[nodiscard]] consteval auto decompress_to_buffer() -> ConstevalOutputBuffer {
  auto const result = decompress_to_string(Input.sv());
  ConstevalOutputBuffer out{};
  if (result.size() > out.data.size()) {
    consteval_compress_fail("yase-json: ct::decompress: output exceeds internal buffer");
  }
  out.length = result.size();
  for (size_t i = 0; i < result.size(); ++i) {
    out.data[i] = result[i];
  }
  return out;
}

} // namespace detail

/**
 * @brief JSON をコンパイル時に構造圧縮する
 *
 * @tparam Input 圧縮対象の JSON 文字列（FixedString NTTP）
 * @return 実行時 try_decompress() で復元可能な compress-json 互換形式
 * @details 不正な UTF-8 / JSON はコンパイルエラーになる。
 */
template <FixedString Input>
[[nodiscard]] consteval auto compress() {
  constexpr auto raw = detail::compress_to_buffer<Input>();
  auto out = FixedString<raw.length + 1>{};
  for (size_t i = 0; i < raw.length; ++i) {
    out.buf[i] = raw.data[i];
  }
  out.buf[raw.length] = '\0';
  out.length = raw.length;
  return out;
}

/**
 * @brief 構造圧縮された JSON をコンパイル時に復元する
 *
 * @tparam Input 圧縮済み JSON 文字列（FixedString NTTP）
 * @return 復元した JSON 文字列の FixedString
 * @details 実行時 try_decompress() と同じ形式・検証仕様を使う。
 */
template <FixedString Input>
[[nodiscard]] consteval auto decompress() {
  constexpr auto raw = detail::decompress_to_buffer<Input>();
  auto out = FixedString<raw.length + 1>{};
  for (size_t i = 0; i < raw.length; ++i) {
    out.buf[i] = raw.data[i];
  }
  out.buf[raw.length] = '\0';
  out.length = raw.length;
  return out;
}

} // namespace yase_json::ct
