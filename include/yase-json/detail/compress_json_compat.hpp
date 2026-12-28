#pragma once

#include <cmath>
#include <cstddef>
#include <expected>
#include <functional>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

#include <glaze/glaze.hpp>

#include "yase-json/detail/error.hpp"
#include "yase-json/detail/json_compress_common.hpp"

namespace yase_json::detail {

struct string_hash {
  using is_transparent = void;
  auto operator()(std::string_view sv) const noexcept -> std::size_t {
    return std::hash<std::string_view>{}(sv);
  }
};

// glaze 内蔵の数値パーサーでstrtod/std::stod を置き換える (freestanding 安全)
inline auto parse_number(std::string_view number) -> result<double> {
  auto value = double{0};
  if (auto const ec = glz::read_json(value, number)) {
    return err("Invalid number: " + std::string{number});
  }
  return value;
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
  if (!std::isfinite(value)) {
    return err("Non-finite numbers are not supported in JSON");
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
    auto signature = make_schema_signature(keys);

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
  auto total_size = values.size() * 3 + root_key.size() + 4;
  for (auto const& value : values) {
    total_size += value.size();
  }
  auto out = std::string{};
  out.reserve(total_size);
  if (auto const ec = glz::write_json(std::forward_as_tuple(values, root_key), out)) {
    return err("Failed to generate compressed JSON");
  }
  return out;
}

} // namespace yase_json::detail
