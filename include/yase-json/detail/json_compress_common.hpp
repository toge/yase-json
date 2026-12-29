#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "yase-json/detail/error.hpp"

namespace yase_json::detail {

inline constexpr auto BASE62_CHARS = std::string_view{"0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz"};
inline constexpr auto MAX_SAFE_INTEGER = std::string_view{"9007199254740991"};
inline constexpr auto kMaxDepth = size_t{512};
inline constexpr auto kMaxDecompressedNodes = size_t{1'000'000};
inline constexpr auto kMaxDecompressedBytes = size_t{64 * 1024 * 1024};

inline constexpr auto decode_table = [] {
  auto table = std::array<uint8_t, 256>{};
  table.fill(0);
  for (size_t i = 0; i < BASE62_CHARS.size(); ++i) {
    table[static_cast<uint8_t>(BASE62_CHARS[i])] = static_cast<uint8_t>(i);
  }
  return table;
}();

inline constexpr auto valid_table = [] {
  auto table = std::array<bool, 256>{};
  table.fill(false);
  for (auto const c : BASE62_CHARS) {
    table[static_cast<uint8_t>(c)] = true;
  }
  return table;
}();

inline constexpr auto string_from_view(std::string_view const view) -> std::string {
  return std::string{view.begin(), view.end()};
}

inline constexpr auto strip_leading_zeroes(std::string_view digits) noexcept -> std::string_view {
  while (digits.size() > 1 && digits.front() == '0') {
    digits.remove_prefix(1);
  }
  return digits;
}

inline constexpr auto append_uint_decimal(std::string& output, uint64_t value) -> void {
  if (value == 0) {
    output.push_back('0');
    return;
  }
  auto digits = std::array<char, 32>{};
  auto count = size_t{0};
  while (value > 0) {
    digits[count++] = static_cast<char>('0' + value % 10);
    value /= 10;
  }
  while (count > 0) {
    output.push_back(digits[--count]);
  }
}

inline constexpr auto to_base62(uint64_t value) -> std::string {
  if (value == 0) {
    return "0";
  }
  auto encoded = std::string{};
  while (value > 0) {
    encoded.push_back(BASE62_CHARS[value % 62]);
    value /= 62;
  }
  for (size_t i = 0; i < encoded.size() / 2; ++i) {
    std::swap(encoded[i], encoded[encoded.size() - 1 - i]);
  }
  return encoded;
}

inline constexpr auto from_base62(std::string_view encoded) -> result<uint64_t> {
  if (encoded.empty()) {
    return err("Empty base62 string");
  }
  auto value = uint64_t{0};
  for (auto const ch : encoded) {
    if (!valid_table[static_cast<uint8_t>(ch)]) {
      return err("Invalid base62 character: " + std::string(1, ch));
    }
    auto const digit = static_cast<uint64_t>(decode_table[static_cast<uint8_t>(ch)]);
    if (value > (std::numeric_limits<uint64_t>::max() - digit) / 62) {
      return err("Base62 value overflow");
    }
    value = value * 62 + digit;
  }
  return value;
}

inline constexpr auto parse_u64_digits(std::string_view digits) noexcept -> uint64_t {
  auto value = uint64_t{0};
  for (auto const ch : digits) {
    value = value * 10 + static_cast<uint64_t>(ch - '0');
  }
  return value;
}

inline constexpr auto count_delimiters(std::string_view const value) noexcept -> size_t {
  auto count = size_t{0};
  for (auto const ch : value) {
    if (ch == '|') {
      ++count;
    }
  }
  return count;
}

inline constexpr auto split_preserving_empty(std::string_view value) -> std::vector<std::string_view> {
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

inline constexpr auto is_safe_integer_string(std::string_view digits) noexcept -> bool {
  digits = strip_leading_zeroes(digits);
  if (digits.size() != MAX_SAFE_INTEGER.size()) {
    return digits.size() < MAX_SAFE_INTEGER.size();
  }
  return digits <= MAX_SAFE_INTEGER;
}

inline constexpr auto decimal_to_base62(std::string_view digits) -> std::string {
  digits = strip_leading_zeroes(digits);
  if (digits == "0") {
    return "0";
  }
  if (is_safe_integer_string(digits)) {
    return to_base62(parse_u64_digits(digits));
  }

  auto current = string_from_view(digits);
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

  for (size_t i = 0; i < encoded.size() / 2; ++i) {
    std::swap(encoded[i], encoded[encoded.size() - 1 - i]);
  }
  return encoded;
}

inline constexpr auto prepend_string(std::string& target, std::string const& prefix) -> void {
  auto combined = std::string{};
  combined.reserve(prefix.size() + target.size());
  combined += prefix;
  combined += target;
  target = std::move(combined);
}

inline constexpr auto multiply_decimal(std::string& digits, uint32_t const factor) -> void {
  auto carry = uint32_t{0};
  for (size_t i = digits.size(); i-- > 0;) {
    auto const value = static_cast<uint32_t>(digits[i] - '0') * factor + carry;
    digits[i] = static_cast<char>('0' + (value % 10));
    carry = value / 10;
  }
  if (carry > 0) {
    auto prefix = std::string{};
    while (carry > 0) {
      prefix.push_back(static_cast<char>('0' + (carry % 10)));
      carry /= 10;
    }
    for (size_t i = 0; i < prefix.size() / 2; ++i) {
      std::swap(prefix[i], prefix[prefix.size() - 1 - i]);
    }
    prepend_string(digits, prefix);
  }
}

inline constexpr auto add_decimal(std::string& digits, uint32_t const addend) -> void {
  auto carry = addend;
  for (size_t i = digits.size(); i-- > 0;) {
    if (carry == 0) {
      break;
    }
    auto const value = static_cast<uint32_t>(digits[i] - '0') + carry;
    digits[i] = static_cast<char>('0' + (value % 10));
    carry = value / 10;
  }
  if (carry > 0) {
    auto prefix = std::string{};
    while (carry > 0) {
      prefix.push_back(static_cast<char>('0' + (carry % 10)));
      carry /= 10;
    }
    for (size_t i = 0; i < prefix.size() / 2; ++i) {
      std::swap(prefix[i], prefix[prefix.size() - 1 - i]);
    }
    prepend_string(digits, prefix);
  }
}

inline constexpr auto base62_to_decimal(std::string_view encoded) -> result<std::string> {
  if (encoded.empty()) {
    return err("Empty base62 string");
  }
  auto digits = std::string{"0"};
  for (auto const ch : encoded) {
    if (!valid_table[static_cast<uint8_t>(ch)]) {
      return err("Invalid base62 character: " + std::string(1, ch));
    }
    multiply_decimal(digits, 62);
    add_decimal(digits, decode_table[static_cast<uint8_t>(ch)]);
  }
  return string_from_view(strip_leading_zeroes(digits));
}

inline constexpr auto int_str_to_s(std::string_view digits) -> std::string {
  digits = strip_leading_zeroes(digits);
  if (digits.empty()) {
    digits = "0";
  }

  auto const encoded = decimal_to_base62(digits);
  if (is_safe_integer_string(digits)) {
    return encoded;
  }
  auto result = std::string{":"};
  result += encoded;
  return result;
}

inline constexpr auto s_to_int_str(std::string_view encoded) -> result<std::string> {
  if (!encoded.empty() && encoded.front() == ':') {
    encoded.remove_prefix(1);
  }
  return base62_to_decimal(encoded);
}

inline constexpr auto encode_string(std::string_view value) -> std::string {
  if (value.size() > 1 && value[1] == '|') {
    switch (value.front()) {
      case 'a':
      case 'b':
      case 'n':
      case 'N':
      case 'o':
      case 's': {
        auto encoded = std::string{"s|"};
        encoded.append(value.begin(), value.end());
        return encoded;
      }
      default:
        break;
    }
  }
  return string_from_view(value);
}

inline constexpr auto reverse_string(std::string_view value) -> std::string {
  auto reversed = std::string{};
  reversed.reserve(value.size());
  for (size_t i = value.size(); i-- > 0;) {
    reversed.push_back(value[i]);
  }
  return reversed;
}

inline constexpr auto make_schema_signature(std::vector<std::string> const& keys) -> std::string {
  auto signature = std::string{};
  for (auto const& key : keys) {
    append_uint_decimal(signature, key.size());
    signature.push_back(':');
    signature += key;
  }
  return signature;
}

} // namespace yase_json::detail
