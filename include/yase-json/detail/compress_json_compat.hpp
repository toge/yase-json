#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <expected>
#include <functional>
#include <limits>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

#include <glaze/glaze.hpp>

#include "yase-json/detail/error.hpp"
#include "yase-json/detail/json_compress_common.hpp"

namespace yase_json::detail {

using json_generic = glz::generic_u64;

struct string_hash {
  using is_transparent = void;
  auto operator()(std::string_view sv) const noexcept -> std::size_t {
    return std::hash<std::string_view>{}(sv);
  }
};

inline auto validate_finite_number(double const value, std::string_view const number) -> result<double> {
  if (!std::isfinite(value)) {
    return err("Non-finite number: " + std::string{number});
  }
  return value;
}

// vcpkg baseline で固定した glaze 同梱 fast_float は、桁あふれ・アンダーフロー時に
// result_out_of_range を返しつつ有限値または inf を value へ格納する前提
inline auto parse_json_double(std::string_view const token, double& value) noexcept -> std::errc {
  auto const [ptr, ec] = glz::fast_float::from_chars(
    token.data(), token.data() + token.size(), value, glz::fast_float::chars_format::json);
  if (ptr != token.data() + token.size()) {
    return std::errc::invalid_argument;
  }
  return ec;
}

// glaze 内蔵の数値パーサーでstrtod/std::stod を置き換える (freestanding 安全)
inline auto parse_number(std::string_view number) -> result<double> {
  auto value = double{0};
  if (auto const ec = glz::read_json(value, number)) {
    auto parsed = 1.0;
    if (parse_json_double(number, parsed) != std::errc::result_out_of_range || parsed != 0.0) {
      return err("Invalid number: " + std::string{number});
    }
    value = parsed;
  }
  return validate_finite_number(value, number);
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
    auto const exp = number.find_first_of("eE");
    if (exp == std::string::npos) {
      return int_str_to_s(number);
    }
    number.insert(exp, ".0");
    dot = exp;
  }

  auto a = std::string_view{number}.substr(0, dot);
  auto remainder = std::string_view{number}.substr(dot + 1);
  auto exp = remainder.find_first_of("eE");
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

struct MarkerChoice {
  int code = -1;
  size_t length = 0;
};

inline constexpr auto hex_digit_value(char const c) noexcept -> int {
  if (c >= '0' && c <= '9') {
    return c - '0';
  }
  if (c >= 'a' && c <= 'f') {
    return c - 'a' + 10;
  }
  if (c >= 'A' && c <= 'F') {
    return c - 'A' + 10;
  }
  return -1;
}

inline auto choose_marker(std::string_view const json) -> MarkerChoice {
  auto max_runs = std::array<size_t, 0x20>{};
  auto current_runs = std::array<size_t, 0x20>{};
  auto last_end = std::string_view::npos;
  auto last_code = -1;
  for (size_t i = 0; i < json.size();) {
    if (i + 6 <= json.size() && json[i] == '\\' && json[i + 1] == 'u' &&
        json[i + 2] == '0' && json[i + 3] == '0') {
      auto const hi = hex_digit_value(json[i + 4]);
      auto const lo = hex_digit_value(json[i + 5]);
      if (hi >= 0 && hi <= 1 && lo >= 0) {
        auto const code = hi * 16 + lo;
        if (last_end == i && last_code == code) {
          ++current_runs[code];
        } else {
          current_runs[code] = 1;
        }
        max_runs[code] = max_runs[code] > current_runs[code] ? max_runs[code] : current_runs[code];
        last_end = i + 6;
        last_code = code;
        i += 6;
        continue;
      }
    }
    last_end = std::string_view::npos;
    last_code = -1;
    ++i;
  }

  auto best = MarkerChoice{};
  for (int code = 0; code < 0x20; ++code) {
    if (code == '\b' || code == '\t' || code == '\n' || code == '\f' || code == '\r') {
      continue;
    }
    auto const length = max_runs[code] + 1;
    if (best.code < 0 || length < best.length) {
      best = {code, length};
      if (length == 1) {
        break;
      }
    }
  }
  return best;
}

inline auto is_wide_integer_token(std::string_view token) noexcept -> bool {
  auto const negative = !token.empty() && token.front() == '-';
  auto digits = negative ? token.substr(1) : token;
  if (digits.size() < 16) {
    return false;
  }
  if (digits.size() > 1 && digits.front() == '0') {
    return false;
  }
  for (auto const c : digits) {
    if (c < '0' || c > '9') {
      return false;
    }
  }
  if (digits.size() == 16 && digits <= MAX_SAFE_INTEGER) {
    return false;
  }
  if (negative) {
    if (digits.size() > 19) {
      return false;
    }
    if (digits.size() == 19 && digits > std::string_view{"9223372036854775808"}) {
      return false;
    }
  } else {
    if (digits.size() > 20) {
      return false;
    }
    if (digits.size() == 20 && digits > std::string_view{"18446744073709551615"}) {
      return false;
    }
  }
  return true;
}

inline auto encode_integer_lexeme(std::string_view token) -> std::string {
  auto negative = false;
  if (!token.empty() && token.front() == '-') {
    negative = true;
    token.remove_prefix(1);
  }
  auto encoded = std::string{"n|"};
  if (negative && token != "0") {
    encoded.push_back('-');
  }
  encoded += int_str_to_s(token);
  return encoded;
}

struct PreparedJson {
  std::string buffer{};
  std::string marker_prefix{};
  bool rewritten = false;

  auto view(std::string_view const original) const noexcept -> std::string_view {
    return rewritten ? std::string_view{buffer} : original;
  }
};

inline auto followed_by_colon(std::string_view const json, size_t pos) noexcept -> bool {
  while (pos < json.size()) {
    auto const c = json[pos];
    if (c != ' ' && c != '\t' && c != '\n' && c != '\r') {
      break;
    }
    ++pos;
  }
  return pos < json.size() && json[pos] == ':';
}

// 64bit 整数の範囲に収まる 16 桁以上の平文整数リテラルを衝突しない文字列へ置換し、
// glz::generic (f64) の安全なパーサーを通して数値リテラルを失わずに済ませる
inline auto prepare_json(std::string_view const json) -> result<PreparedJson> {
  auto prepared = PreparedJson{};
  auto out = std::string{};
  auto copy_from = size_t{0};
  auto in_string = false;
  auto escaped = false;
  for (size_t i = 0; i < json.size(); ++i) {
    auto const ch = json[i];
    if (in_string) {
      if (escaped) {
        escaped = false;
      } else if (ch == '\\') {
        escaped = true;
      } else if (ch == '"') {
        in_string = false;
      }
      continue;
    }
    if (ch == '"') {
      in_string = true;
      continue;
    }
    if (ch != '-' && (ch < '0' || ch > '9')) {
      continue;
    }

    auto j = i;
    auto has_dot = false;
    auto has_exp = false;
    auto digit_count = size_t{0};
    while (j < json.size()) {
      auto const c = json[j];
      if (c >= '0' && c <= '9') {
        ++digit_count;
      } else if (c == '.') {
        has_dot = true;
      } else if (c == 'e' || c == 'E') {
        has_exp = true;
      } else if (c != '+' && c != '-') {
        break;
      }
      ++j;
    }
    if (!has_dot && !has_exp && digit_count >= 16 &&
        is_wide_integer_token(json.substr(i, j - i)) && !followed_by_colon(json, j)) {
      if (prepared.marker_prefix.empty()) {
        auto const choice = choose_marker(json);
        if (choice.code < 0) {
          return err("Unable to encode wide integer safely");
        }
        prepared.marker_prefix.assign(choice.length, static_cast<char>(choice.code));
        out.reserve(json.size() + 32);
      }
      constexpr auto hex = std::string_view{"0123456789abcdef"};
      auto const code = static_cast<unsigned char>(prepared.marker_prefix.front());
      out.append(json.substr(copy_from, i - copy_from));
      out.push_back('"');
      for (size_t n = 0; n < prepared.marker_prefix.size(); ++n) {
        out += "\\u00";
        out.push_back(hex[code >> 4]);
        out.push_back(hex[code & 0xF]);
      }
      out += encode_integer_lexeme(json.substr(i, j - i));
      out.push_back('"');
      copy_from = j;
    }
    i = j - 1;
  }
  if (!prepared.marker_prefix.empty()) {
    out.append(json.substr(copy_from));
    prepared.buffer = std::move(out);
    prepared.rewritten = true;
  }
  return prepared;
}

inline auto is_json_number_token(std::string_view const token) noexcept -> bool {
  if (token.empty()) {
    return false;
  }
  auto i = size_t{0};
  if (token[i] == '-') {
    ++i;
    if (i == token.size()) {
      return false;
    }
  }
  if (token[i] == '0') {
    ++i;
    if (i < token.size() && token[i] >= '0' && token[i] <= '9') {
      return false;
    }
  } else if (token[i] >= '1' && token[i] <= '9') {
    while (i < token.size() && token[i] >= '0' && token[i] <= '9') {
      ++i;
    }
  } else {
    return false;
  }
  if (i < token.size() && token[i] == '.') {
    ++i;
    if (i == token.size() || token[i] < '0' || token[i] > '9') {
      return false;
    }
    while (i < token.size() && token[i] >= '0' && token[i] <= '9') {
      ++i;
    }
  }
  if (i < token.size() && (token[i] == 'e' || token[i] == 'E')) {
    ++i;
    if (i < token.size() && (token[i] == '+' || token[i] == '-')) {
      ++i;
    }
    if (i == token.size() || token[i] < '0' || token[i] > '9') {
      return false;
    }
    while (i < token.size() && token[i] >= '0' && token[i] <= '9') {
      ++i;
    }
  }
  return i == token.size();
}

inline auto rewrite_underflow_numbers(std::string_view const json) -> std::pair<bool, std::string> {
  auto out = std::string{};
  auto changed = false;
  auto copy_from = size_t{0};
  auto in_string = false;
  auto escaped = false;
  for (size_t i = 0; i < json.size(); ++i) {
    auto const ch = json[i];
    if (in_string) {
      if (escaped) {
        escaped = false;
      } else if (ch == '\\') {
        escaped = true;
      } else if (ch == '"') {
        in_string = false;
      }
      continue;
    }
    if (ch == '"') {
      in_string = true;
      continue;
    }
    if (ch != '-' && (ch < '0' || ch > '9')) {
      continue;
    }
    auto j = i;
    while (j < json.size()) {
      auto const c = json[j];
      if ((c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.' || c == 'e' || c == 'E') {
        ++j;
      } else {
        break;
      }
    }
    auto const token = json.substr(i, j - i);
    if (token.find_first_of(".eE") != std::string_view::npos && is_json_number_token(token)) {
      auto value = 1.0;
      if (parse_json_double(token, value) == std::errc::result_out_of_range && value == 0.0) {
        if (!changed) {
          changed = true;
          out.reserve(json.size());
        }
        out.append(json.substr(copy_from, i - copy_from));
        out.push_back('0');
        out.append(token.size() - 1, ' ');
        copy_from = j;
      }
    }
    i = j - 1;
  }
  if (!changed) {
    return {false, {}};
  }
  out.append(json.substr(copy_from));
  return {true, std::move(out)};
}

inline auto parse_json_document(std::string_view const view) -> result<glz::generic> {
  auto data = glz::generic{};
  auto const ec = glz::read_json(data, view);
  if (!ec) {
    return data;
  }
  if (ec.ec != glz::error_code::parse_number_failure) {
    return err("Failed to parse JSON: " + glz::format_error(ec, view));
  }
  data = glz::generic{};
  auto const [changed, rewritten] = rewrite_underflow_numbers(view);
  if (!changed) {
    return err("Failed to parse JSON: " + glz::format_error(ec, view));
  }
  if (auto const retry_ec = glz::read_json(data, rewritten)) {
    return err("Failed to parse JSON: " + glz::format_error(retry_ec, view));
  }
  return data;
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
  std::string marker_prefix{};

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
    if (depth >= kMaxDepth) {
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
        auto child_key = add_value(child, true, depth + 1);
        if (!child_key) {
          return child_key;
        }
        encoded += std::move(*child_key);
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
      auto const& string_value = value.get<std::string>();
      if (!marker_prefix.empty() && string_value.size() > marker_prefix.size() &&
          string_value.compare(0, marker_prefix.size(), marker_prefix) == 0) {
        return get_value_key(string_value.substr(marker_prefix.size()));
      }
      return get_value_key(encode_string(string_value));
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
