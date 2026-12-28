#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <ranges>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include <glaze/glaze.hpp>

#include "yase-json/detail/error.hpp"

namespace yase_json::detail {

struct string_hash {
  using is_transparent = void;
  auto operator()(std::string_view sv) const noexcept -> std::size_t {
    return std::hash<std::string_view>{}(sv);
  }
};

inline auto constexpr BASE62_CHARS = std::string_view{"0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz"};
inline auto constexpr MAX_SAFE_INTEGER = std::string_view{"9007199254740991"};
inline constexpr auto kMaxDepth = size_t{512};

inline auto constexpr decode_table = [] {
  auto table = std::array<uint8_t, 256>{};
  table.fill(0);
  for (auto const i : std::views::iota(size_t{0}, BASE62_CHARS.size())) {
    table[static_cast<uint8_t>(BASE62_CHARS[i])] = static_cast<uint8_t>(i);
  }
  return table;
}();

inline auto constexpr valid_table = [] {
  auto table = std::array<bool, 256>{};
  table.fill(false);
  for (auto const c : BASE62_CHARS) {
    table[static_cast<uint8_t>(c)] = true;
  }
  return table;
}();

inline auto strip_leading_zeroes(std::string_view digits) noexcept -> std::string_view {
  while (digits.size() > 1 && digits.front() == '0') {
    digits.remove_prefix(1);
  }
  return digits;
}

inline auto to_base62(uint64_t value) -> std::string {
  if (value == 0) {
    return "0";
  }

  auto encoded = std::string{};
  while (value > 0) {
    encoded.push_back(BASE62_CHARS[value % 62]);
    value /= 62;
  }
  std::ranges::reverse(encoded);
  return encoded;
}

inline auto from_base62(std::string_view encoded) -> result<uint64_t> {
  if (encoded.empty()) {
    return err("Empty base62 string");
  }
  auto value = uint64_t{0};
  for (auto const ch : encoded) {
    if (!valid_table[static_cast<uint8_t>(ch)]) {
      return err("Invalid base62 character: " + std::string{ch});
    }
    auto const digit = static_cast<uint64_t>(decode_table[static_cast<uint8_t>(ch)]);
    if (value > (std::numeric_limits<uint64_t>::max() - digit) / 62) {
      return err("Base62 value overflow");
    }
    value = value * 62 + digit;
  }
  return value;
}

inline auto parse_u64_digits(std::string_view digits) noexcept -> uint64_t {
  auto value = uint64_t{0};
  for (auto const ch : digits) {
    value = value * 10 + static_cast<uint64_t>(ch - '0');
  }
  return value;
}

// glaze 内蔵の数値パーサーでstrtod/std::stod を置き換える (freestanding 安全)
inline auto parse_number(std::string_view number) -> result<double> {
  auto value = double{0};
  if (auto const ec = glz::read_json(value, number)) {
    return err("Invalid number: " + std::string{number});
  }
  return value;
}

inline auto split_preserving_empty(std::string_view value) -> std::vector<std::string_view> {
  auto parts = std::vector<std::string_view>{};
  auto begin = size_t{0};
  while (begin <= value.size()) {
    auto const end = value.find('|', begin);
    if (end == std::string_view::npos) {
      parts.emplace_back(value.substr(begin));
      break;
    }
    parts.emplace_back(value.substr(begin, end - begin));
    begin = end + 1;
  }
  return parts;
}

inline auto is_safe_integer_string(std::string_view digits) noexcept -> bool {
  digits = strip_leading_zeroes(digits);
  if (digits.size() != MAX_SAFE_INTEGER.size()) {
    return digits.size() < MAX_SAFE_INTEGER.size();
  }
  return digits <= MAX_SAFE_INTEGER;
}

inline auto decimal_to_base62(std::string_view digits) -> std::string {
  digits = strip_leading_zeroes(digits);
  if (digits == "0") {
    return "0";
  }
  if (is_safe_integer_string(digits)) {
    return to_base62(parse_u64_digits(digits));
  }

  auto current = std::string{digits};
  auto encoded = std::string{};
  while (current != "0") {
    auto quotient = std::string{};
    auto remainder = uint32_t{0};
    for (auto const ch : current) {
      auto const value = remainder * 10 + static_cast<uint32_t>(ch - '0');
      auto const digit = value / 62;
      remainder = value % 62;
      if (!quotient.empty() || digit != 0) {
        quotient.push_back(static_cast<char>('0' + digit));
      }
    }
    if (quotient.empty()) {
      quotient = "0";
    }
    encoded.push_back(BASE62_CHARS[remainder]);
    current = std::move(quotient);
  }

  std::ranges::reverse(encoded);
  return encoded;
}

inline auto multiply_decimal(std::string& digits, uint32_t const factor) -> void {
  auto carry = uint32_t{0};
  for (auto const index : std::views::reverse(std::views::iota(size_t{0}, digits.size()))) {
    auto const value = static_cast<uint32_t>(digits[index] - '0') * factor + carry;
    digits[index] = static_cast<char>('0' + (value % 10));
    carry = value / 10;
  }
  if (carry > 0) {
    auto prefix = std::string{};
    while (carry > 0) {
      prefix.push_back(static_cast<char>('0' + (carry % 10)));
      carry /= 10;
    }
    std::ranges::reverse(prefix);
    digits.insert(0, prefix);
  }
}

inline auto add_decimal(std::string& digits, uint32_t const addend) -> void {
  auto carry = addend;
  for (auto const index : std::views::reverse(std::views::iota(size_t{0}, digits.size()))) {
    if (carry == 0) {
      break;
    }
    auto const value = static_cast<uint32_t>(digits[index] - '0') + carry;
    digits[index] = static_cast<char>('0' + (value % 10));
    carry = value / 10;
  }
  if (carry > 0) {
    auto prefix = std::string{};
    while (carry > 0) {
      prefix.push_back(static_cast<char>('0' + (carry % 10)));
      carry /= 10;
    }
    std::ranges::reverse(prefix);
    digits.insert(0, prefix);
  }
}

inline auto base62_to_decimal(std::string_view encoded) -> result<std::string> {
  if (encoded.empty()) {
    return err("Empty base62 string");
  }
  auto digits = std::string{"0"};
  for (auto const ch : encoded) {
    if (!valid_table[static_cast<uint8_t>(ch)]) {
      return err("Invalid base62 character: " + std::string{ch});
    }
    multiply_decimal(digits, 62);
    add_decimal(digits, decode_table[static_cast<uint8_t>(ch)]);
  }
  return std::string{strip_leading_zeroes(digits)};
}

inline auto int_str_to_s(std::string_view digits) -> std::string {
  digits = strip_leading_zeroes(digits);
  if (digits.empty()) {
    digits = "0";
  }

  auto const encoded = decimal_to_base62(digits);
  if (is_safe_integer_string(digits)) {
    return encoded;
  }
  return ":" + encoded;
}

inline auto s_to_int_str(std::string_view encoded) -> result<std::string> {
  if (!encoded.empty() && encoded.front() == ':') {
    encoded.remove_prefix(1);
  }
  return base62_to_decimal(encoded);
}

inline auto encode_string(std::string_view value) -> std::string {
  if (value.size() > 1 && value[1] == '|') {
    switch (value.front()) {
      case 'a':
      case 'b':
      case 'n':
      case 'N':
      case 'o':
      case 's':
        return "s|" + std::string{value};
      default:
        break;
    }
  }
  return std::string{value};
}

inline auto reverse_string(std::string_view value) -> std::string {
  auto reversed = std::string{value};
  std::ranges::reverse(reversed);
  return reversed;
}

inline auto number_to_json_string(double const value) -> result<std::string> {
  if (value == 0.0) {
    return std::string{"0"};
  }

  auto node = glz::generic{};
  node = value;

  auto out = std::string{};
  if (auto const ec = glz::write_json(node, out)) {
    return err("Failed to encode number");
  }
  if (out == "-0") {
    return std::string{"0"};
  }
  return out;
}

inline auto num_to_s(double const value) -> result<std::string> {
  if (value < 0) {
    return num_to_s(-value).transform([](std::string const& s) { return "-" + s; });
  }

  auto number_result = number_to_json_string(value);
  if (!number_result) {
    return number_result;
  }
  auto number = std::move(*number_result);
  auto dot = number.find('.');
  if (dot == std::string::npos) {
    auto const exp = number.find('e');
    if (exp == std::string::npos) {
      return int_str_to_s(number);
    }
    number.insert(exp, ".0");
    dot = exp;
  }

  auto a = std::string_view{number}.substr(0, dot);
  auto remainder = std::string_view{number}.substr(dot + 1);
  auto exp = remainder.find('e');
  auto b = remainder.substr(0, exp);
  auto c = exp == std::string_view::npos ? std::string_view{} : remainder.substr(exp + 1);

  auto encoded = int_str_to_s(a) + "." + int_str_to_s(reverse_string(b));
  if (!c.empty()) {
    encoded.push_back('.');
    if (c.front() == '-') {
      encoded.push_back('-');
      c.remove_prefix(1);
    } else if (c.front() == '+') {
      c.remove_prefix(1);
    }
    encoded += int_str_to_s(c);
  }
  return encoded;
}

inline auto s_to_num(std::string_view encoded) -> result<double> {
  auto negative = false;
  if (!encoded.empty() && encoded.front() == '-') {
    negative = true;
    encoded.remove_prefix(1);
  }
  if (encoded.empty()) {
    return err("Invalid number: missing mantissa");
  }

  auto const first_dot = encoded.find('.');
  if (first_dot == std::string_view::npos) {
    auto int_part = s_to_int_str(encoded);
    if (!int_part) {
      return std::unexpected(std::move(int_part).error());
    }
    auto parsed = parse_number(*int_part);
    if (!parsed) {
      return parsed;
    }
    return negative ? -*parsed : *parsed;
  }

  auto a = s_to_int_str(encoded.substr(0, first_dot));
  if (!a) {
    return std::unexpected(std::move(a).error());
  }
  auto remainder = encoded.substr(first_dot + 1);
  auto const second_dot = remainder.find('.');
  auto b = s_to_int_str(remainder.substr(0, second_dot));
  if (!b) {
    return std::unexpected(std::move(b).error());
  }

  auto number = *a + "." + reverse_string(*b);
  if (second_dot != std::string_view::npos) {
    auto c = remainder.substr(second_dot + 1);
    if (c.empty() || c == "-") {
      return err("Invalid number: missing exponent");
    }
    auto exponent = s_to_int_str(c.front() == '-' ? c.substr(1) : c);
    if (!exponent) {
      return std::unexpected(std::move(exponent).error());
    }
    number.push_back('e');
    if (c.front() == '-') {
      number.push_back('-');
    }
    number += *exponent;
  }
  auto parsed = parse_number(number);
  if (!parsed) {
    return parsed;
  }
  return negative ? -*parsed : *parsed;
}

inline auto encode_number(double const value) -> result<std::string> {
  if (value == std::numeric_limits<double>::infinity()) {
    return std::string{"N|+"};
  }
  if (value == -std::numeric_limits<double>::infinity()) {
    return std::string{"N|-"};
  }
  if (std::isnan(value)) {
    return std::string{"N|0"};
  }
  return num_to_s(value).transform([](std::string const& s) { return "n|" + s; });
}

struct CompressionMemory {
  std::vector<std::string> values{};
  std::unordered_map<std::string, std::string,
                     string_hash, std::equal_to<>> value_cache{};
  std::unordered_map<std::string, std::string,
                     string_hash, std::equal_to<>> schema_cache{};

  auto get_value_key(std::string value) -> std::string {
    if (auto const it = value_cache.find(std::string_view{value}); it != value_cache.end()) {
      return it->second;
    }

    auto const key = to_base62(values.size());
    values.emplace_back(std::move(value));
    value_cache.emplace(values.back(), key);
    return key;
  }

  auto get_schema(std::vector<std::string> const& keys) -> std::string {
    auto signature = std::string{};
    for (auto const index : std::views::iota(size_t{0}, keys.size())) {
      if (index != 0) {
        signature.push_back(',');
      }
      signature += keys[index];
    }

    if (auto const it = schema_cache.find(std::string_view{signature}); it != schema_cache.end()) {
      return it->second;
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
    schema_cache.emplace(std::move(signature), schema_key);
    return schema_key;
  }

  auto add_value(glz::generic const& value, bool const array_element = false, size_t const depth = 0) -> result<std::string> {
    if (depth > kMaxDepth) {
      return err("Compression depth limit exceeded");
    }
    if (value.is_null()) {
      return array_element ? std::string{"_"} : std::string{};
    }

    if (value.is_object()) {
      auto const& object = value.get<glz::generic::object_t>();
      if (object.empty()) {
        return get_value_key("o|");
      }

      auto keys = std::vector<std::string>{};
      keys.reserve(object.size());
      for (auto const& [key, ignored] : object) {
        std::ignore = ignored;
        keys.emplace_back(key);
      }

      auto encoded = std::string{"o|"};
      encoded += get_schema(keys);
      for (auto const& [key, child] : object) {
        std::ignore = key;
        auto child_key = add_value(child, false, depth + 1);
        if (!child_key) {
          return child_key;
        }
        encoded.push_back('|');
        encoded += std::move(*child_key);
      }
      return get_value_key(std::move(encoded));
    }

    if (value.is_array()) {
      auto encoded = std::string{"a"};
      for (auto const& child : value.get<glz::generic::array_t>()) {
        encoded.push_back('|');
        if (!child.is_null()) {
          auto child_key = add_value(child, true, depth + 1);
          if (!child_key) {
            return child_key;
          }
          encoded += std::move(*child_key);
        } else {
          encoded += "_";
        }
      }
      if (encoded == "a") {
        encoded = "a|";
      }
      return get_value_key(std::move(encoded));
    }

    if (value.is_boolean()) {
      return get_value_key(value.get<bool>() ? "b|T" : "b|F");
    }

    if (value.is_number()) {
      auto encoded_number = encode_number(value.get<double>());
      if (!encoded_number) {
        return encoded_number;
      }
      return get_value_key(std::move(*encoded_number));
    }

    if (value.is_string()) {
      return get_value_key(encode_string(value.get<std::string>()));
    }

    return err("Unsupported JSON value");
  }
};

// 3箇所で重複していた圧縮結果のシリアライズを集約
inline auto write_compressed(std::vector<std::string> const& values, std::string const& root_key) -> result<std::string> {
  auto vals = glz::generic::array_t{};
  vals.reserve(values.size());
  for (auto const& v : values) {
    auto node = glz::generic{};
    node = v;
    vals.emplace_back(std::move(node));
  }
  auto result = glz::generic::array_t{};
  auto values_node = glz::generic{};
  values_node = std::move(vals);
  result.emplace_back(std::move(values_node));
  auto root_node = glz::generic{};
  root_node = root_key;
  result.emplace_back(std::move(root_node));
  auto final_node = glz::generic{};
  final_node = std::move(result);
  auto out = std::string{};
  if (auto const ec = glz::write_json(final_node, out)) {
    return err("Failed to generate compressed JSON");
  }
  return out;
}

} // namespace yase_json::detail
