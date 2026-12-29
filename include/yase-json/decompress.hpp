#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <glaze/glaze.hpp>

#include "yase-json/detail/compress_json_compat.hpp"
#include "yase-json/detail/error.hpp"
#include "yase-json/detail/json_compress_common.hpp"

namespace yase_json::detail {

template <typename T>
auto make_node(T&& v) -> json_generic {
  auto node = json_generic{};
  node = std::forward<T>(v);
  return node;
}

inline auto decode(std::string_view key, glz::generic::array_t const& values, size_t const depth,
                   size_t& node_count, size_t& byte_count, bool count_node = true) -> result<json_generic>;

inline auto decode_array(std::string_view encoded, glz::generic::array_t const& values, size_t const depth,
                         size_t& node_count, size_t& byte_count) -> result<json_generic> {
  if (encoded == "a|") {
    return make_node(json_generic::array_t{});
  }

  auto const child_count = count_delimiters(encoded);
  auto const max_nodes = kMaxDecompressedNodes - node_count;
  if (child_count > max_nodes) {
    return err("Decompression node limit exceeded");
  }
  node_count += child_count;
  auto const parts = split_preserving_empty(encoded);
  auto array = json_generic::array_t{};
  array.reserve(std::min(parts.size() - 1, kMaxDecompressedNodes));
  for (auto const index : std::views::iota(size_t{1}, parts.size())) {
    auto node = decode(parts[index], values, depth, node_count, byte_count, false);
    if (!node) {
      return node;
    }
    array.emplace_back(std::move(*node));
  }

  return make_node(std::move(array));
}

inline auto decode_bool(std::string_view encoded) -> result<json_generic> {
  if (encoded == "b|T") {
    return make_node(true);
  }
  if (encoded == "b|F") {
    return make_node(false);
  }
  return err("Unknown boolean encoding");
}

inline auto make_integer_node(std::string_view digits, bool const negative) -> result<json_generic> {
  auto parse_double = [&]() -> result<json_generic> {
    auto signed_digits = std::string{};
    if (negative && digits != "0") {
      signed_digits.push_back('-');
    }
    signed_digits += digits;
    auto parsed = parse_number(signed_digits);
    if (!parsed) {
      return std::unexpected(std::move(parsed).error());
    }
    return make_node(*parsed);
  };

  auto value = uint64_t{0};
  for (auto const ch : digits) {
    auto const digit = static_cast<uint64_t>(ch - '0');
    if (value > (std::numeric_limits<uint64_t>::max() - digit) / 10) {
      return parse_double();
    }
    value = value * 10 + digit;
  }

  auto node = json_generic{};
  if (negative) {
    if (value == 0) {
      return make_node(-0.0);
    }
    if (value > (uint64_t{1} << 63)) {
      return parse_double();
    }
    if (value == (uint64_t{1} << 63)) {
      node = std::numeric_limits<int64_t>::min();
    } else {
      node = -static_cast<int64_t>(value);
    }
  } else {
    node = value;
  }
  return node;
}

inline auto decode_number(std::string_view encoded) -> result<json_generic> {
  auto remaining = encoded.substr(2);
  auto negative = false;
  if (!remaining.empty() && remaining.front() == '-') {
    negative = true;
    remaining.remove_prefix(1);
  }
  if (remaining.find('.') == std::string_view::npos) {
    auto integer = s_to_int_str(remaining);
    if (!integer) {
      return std::unexpected(std::move(integer).error());
    }
    return make_integer_node(*integer, negative);
  }
  return s_to_num(encoded.substr(2)).transform([](double const v) { return make_node(v); });
}

inline auto decode_special_number(std::string_view encoded) -> result<json_generic> {
  if (encoded == "N|+" || encoded == "N|-" || encoded == "N|0") {
    return err("Special number encoding is not supported in JSON");
  }
  return err("Unknown special number encoding");
}

inline auto decode_object(std::string_view encoded, glz::generic::array_t const& values, size_t const depth,
                          size_t& node_count, size_t& byte_count) -> result<json_generic> {
  if (encoded == "o|") {
    return make_node(json_generic::object_t{});
  }

  auto const child_count = count_delimiters(encoded);
  auto const max_nodes = kMaxDecompressedNodes - node_count;
  if (child_count > max_nodes) {
    return err("Decompression node limit exceeded");
  }
  node_count += child_count;
  auto const parts = split_preserving_empty(encoded);
  if (parts.size() < 2) {
    return err("Object encoding is malformed");
  }

  auto decoded_keys = decode(parts[1], values, depth, node_count, byte_count, false);
  if (!decoded_keys) {
    return decoded_keys;
  }
  auto keys = std::vector<std::string>{};
  if (decoded_keys->is_array()) {
    auto const& key_array = decoded_keys->get<json_generic::array_t>();
    keys.reserve(key_array.size());
    for (auto const& key : key_array) {
      if (!key.is_string()) {
        return err("Decoded object key must be a string");
      }
      keys.emplace_back(key.get<std::string>());
    }
  } else if (decoded_keys->is_string()) {
    keys.emplace_back(decoded_keys->get<std::string>());
  } else {
    return err("Decoded object key schema must be a string or string array");
  }

  if (parts.size() - 2 != keys.size()) {
    return err("Object key/value count mismatch");
  }

  auto object = json_generic::object_t{};
  for (auto const index : std::views::iota(size_t{0}, keys.size())) {
    auto node = decode(parts[index + 2], values, depth, node_count, byte_count, false);
    if (!node) {
      return node;
    }
    object.emplace(keys[index], std::move(*node));
  }

  return make_node(std::move(object));
}

inline auto decode(std::string_view key, glz::generic::array_t const& values, size_t const depth,
                   size_t& node_count, size_t& byte_count, bool const count_node) -> result<json_generic> {
  if (depth > kMaxDepth) {
    return err("Decompression depth limit exceeded");
  }
  if (count_node && ++node_count > kMaxDecompressedNodes) {
    return err("Decompression node limit exceeded");
  }
  if (key.empty() || key == "_") {
    return make_node(nullptr);
  }

  auto index = from_base62(key);
  if (!index) {
    return std::unexpected(std::move(index).error());
  }
  if (*index >= values.size()) {
    return err("Value key out of range");
  }

  auto const& encoded_node = values[*index];
  if (!encoded_node.is_string()) {
    return err("Encoded value must be a string");
  }
  auto const& encoded = encoded_node.get<std::string>();

  if (encoded.size() > 1 && encoded[1] == '|') {
    switch (encoded[0]) {
      case 'a':
        return decode_array(encoded, values, depth + 1, node_count, byte_count);
      case 'b':
        return decode_bool(encoded);
      case 'n':
        return decode_number(encoded);
      case 'N':
        return decode_special_number(encoded);
      case 'o':
        return decode_object(encoded, values, depth + 1, node_count, byte_count);
      case 's': {
        auto const length = encoded.size() - 2;
        if (length > kMaxDecompressedBytes - byte_count) {
          return err("Decompression byte limit exceeded");
        }
        byte_count += length;
        return make_node(encoded.substr(2));
      }
      default:
        break;
    }
  }

  if (encoded.size() > kMaxDecompressedBytes - byte_count) {
    return err("Decompression byte limit exceeded");
  }
  byte_count += encoded.size();
  return make_node(encoded);
}

} // namespace yase_json::detail

namespace yase_json {

[[nodiscard]] inline auto try_decompress(std::string_view compressed_json_str) -> Result<std::string> {
  auto compressed = glz::generic{};
  if (auto const ec = glz::read_json(compressed, compressed_json_str)) {
    return detail::err("Failed to parse compressed JSON: " + glz::format_error(ec, compressed_json_str));
  }

  if (!compressed.is_array()) {
    return detail::err("Root must be array");
  }

  auto const& root = compressed.get<glz::generic::array_t>();
  if (root.size() != 2) {
    return detail::err("Root must have exactly 2 elements");
  }
  if (!root[0].is_array()) {
    return detail::err("Values must be an array");
  }
  if (!root[1].is_string()) {
    return detail::err("Root key must be a string");
  }

  auto const& values = root[0].get<glz::generic::array_t>();
  auto node_count = size_t{0};
  auto byte_count = size_t{0};
  auto result = detail::decode(root[1].get<std::string>(), values, 0, node_count, byte_count);
  if (!result) {
    return std::unexpected(std::move(result).error());
  }

  auto out = std::string{};
  if (auto const ec = glz::write_json(*result, out)) {
    return detail::err("Failed to generate decompressed JSON");
  }
  return out;
}

} // namespace yase_json
