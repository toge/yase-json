#pragma once

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_set>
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

  auto array = json_generic::array_t{};
  array.reserve(std::min(child_count, kMaxDecompressedNodes));
  auto pos = size_t{2};
  while (pos <= encoded.size()) {
    auto const next = encoded.find('|', pos);
    auto const part = next == std::string_view::npos ? encoded.substr(pos) : encoded.substr(pos, next - pos);
    auto node = decode(part, values, depth + 1, node_count, byte_count, false);
    if (!node) {
      return node;
    }
    array.emplace_back(std::move(*node));
    if (next == std::string_view::npos) {
      break;
    }
    pos = next + 1;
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

inline auto make_integer_node_from_u64(uint64_t const value, bool const negative) -> result<json_generic> {
  auto node = json_generic{};
  if (negative) {
    if (value == 0) {
      return make_node(0.0);
    }
    if (value > (uint64_t{1} << 63)) {
      auto buf = std::array<char, 24>{};
      buf[0] = '-';
      auto const [ptr, ec] = std::to_chars(buf.data() + 1, buf.data() + buf.size(), value);
      if (ec != std::errc{}) {
        return err("Failed to format integer");
      }
      auto parsed = parse_number(std::string_view{buf.data(), static_cast<size_t>(ptr - buf.data())});
      if (!parsed) {
        return std::unexpected(std::move(parsed).error());
      }
      return make_node(*parsed);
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

  return make_integer_node_from_u64(value, negative);
}

inline auto decode_number(std::string_view encoded, size_t& byte_count) -> result<json_generic> {
  if (byte_count >= kMaxDecompressedBytes) {
    return err("Decompression byte limit exceeded");
  }
  auto const cost = number_decode_cost(encoded.substr(2));
  if (cost > kMaxDecompressedBytes - byte_count) {
    return err("Decompression byte limit exceeded");
  }
  byte_count += cost;
  auto remaining = encoded.substr(2);
  auto negative = false;
  if (!remaining.empty() && remaining.front() == '-') {
    negative = true;
    remaining.remove_prefix(1);
  }
  if (remaining.find('.') == std::string_view::npos) {
    if (!remaining.empty() && remaining.front() == ':') {
      remaining.remove_prefix(1);
    }
    if (remaining.empty()) {
      return err("Empty base62 string");
    }
    remaining = strip_leading_zeroes(remaining);
    if (remaining.size() > kMaxBase62Digits) {
      return err("Base62 string too long");
    }
    if (remaining.size() <= 10) {
      auto parsed = from_base62(remaining);
      if (!parsed) {
        return std::unexpected(std::move(parsed).error());
      }
      return make_integer_node_from_u64(*parsed, negative);
    }
    if (remaining.size() == 11) {
      if (auto parsed = from_base62(remaining)) {
        return make_integer_node_from_u64(*parsed, negative);
      }
    }
    auto integer = base62_to_decimal(remaining);
    if (!integer) {
      return std::unexpected(std::move(integer).error());
    }
    return make_integer_node(*integer, negative);
  }
  auto parsed = s_to_num(encoded.substr(2));
  if (!parsed) {
    return std::unexpected(std::move(parsed).error());
  }
  auto const v = *parsed;
  return make_node(v == 0.0 ? 0.0 : v);
}

inline auto decode_special_number(std::string_view encoded) -> result<json_generic> {
  if (encoded == "N|+" || encoded == "N|-" || encoded == "N|0") {
    return err("Special number encoding is not supported in JSON");
  }
  return err("Unknown special number encoding");
}

inline auto decode_schema_plain_string(std::string_view encoded, size_t& byte_count) -> result<std::string> {
  if (encoded.size() > 1 && encoded[1] == '|') {
    switch (encoded[0]) {
      case 's': {
        auto const length = encoded.size() - 2;
        if (length > kMaxDecompressedBytes - byte_count) {
          return err("Decompression byte limit exceeded");
        }
        byte_count += length;
        return std::string{encoded.substr(2)};
      }
      case 'a':
      case 'b':
      case 'n':
      case 'N':
      case 'o':
        return err("Decoded object key schema must be a string or string array");
      default:
        break;
    }
  }
  if (encoded.size() > kMaxDecompressedBytes - byte_count) {
    return err("Decompression byte limit exceeded");
  }
  byte_count += encoded.size();
  return std::string{encoded};
}

inline auto lookup_schema_encoded(std::string_view key, glz::generic::array_t const& values) -> result<std::string_view> {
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
  return std::string_view{encoded_node.get<std::string>()};
}

inline auto decode_schema_key(std::string_view key, glz::generic::array_t const& values,
                              size_t& byte_count) -> result<std::string> {
  auto encoded = lookup_schema_encoded(key, values);
  if (!encoded) {
    return std::unexpected(std::move(encoded).error());
  }
  if (encoded->size() > 1 && (*encoded)[1] == '|') {
    switch ((*encoded)[0]) {
      case 'a':
      case 'b':
      case 'n':
      case 'N':
      case 'o':
        return err("Decoded object key must be a string");
      default:
        break;
    }
  }
  return decode_schema_plain_string(*encoded, byte_count);
}

inline auto decode_schema(std::string_view key, glz::generic::array_t const& values,
                          size_t& node_count, size_t& byte_count) -> result<std::vector<std::string>> {
  auto encoded = lookup_schema_encoded(key, values);
  if (!encoded) {
    return std::unexpected(std::move(encoded).error());
  }
  if (encoded->size() > 1 && encoded->substr(0, 2) == "a|") {
    if (encoded->size() > kMaxDecompressedBytes - byte_count) {
      return err("Decompression byte limit exceeded");
    }
    byte_count += encoded->size();
    if (*encoded == "a|") {
      return std::vector<std::string>{};
    }
    auto const key_count = count_delimiters(*encoded);
    auto const max_nodes = kMaxDecompressedNodes - node_count;
    if (key_count > max_nodes) {
      return err("Decompression node limit exceeded");
    }
    node_count += key_count;
    auto keys = std::vector<std::string>{};
    keys.reserve(key_count);
    auto pos = size_t{2};
    while (pos <= encoded->size()) {
      auto const next = encoded->find('|', pos);
      auto const part = next == std::string_view::npos ? encoded->substr(pos) : encoded->substr(pos, next - pos);
      auto schema_key = decode_schema_key(part, values, byte_count);
      if (!schema_key) {
        return std::unexpected(std::move(schema_key).error());
      }
      keys.emplace_back(std::move(*schema_key));
      if (next == std::string_view::npos) {
        break;
      }
      pos = next + 1;
    }
    return keys;
  }
  if (encoded->size() > 1 && (*encoded)[1] == '|') {
    switch ((*encoded)[0]) {
      case 'b':
      case 'n':
      case 'N':
      case 'o':
        return err("Decoded object key schema must be a string or string array");
      default:
        break;
    }
  }
  auto single = decode_schema_plain_string(*encoded, byte_count);
  if (!single) {
    return std::unexpected(std::move(single).error());
  }
  auto keys = std::vector<std::string>{};
  keys.emplace_back(std::move(*single));
  return keys;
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
  if (child_count < 1) {
    return err("Object encoding is malformed");
  }

  auto const schema_end = encoded.find('|', 2);
  auto const schema_key =
    schema_end == std::string_view::npos ? encoded.substr(2) : encoded.substr(2, schema_end - 2);
  auto decoded_keys = decode_schema(schema_key, values, node_count, byte_count);
  if (!decoded_keys) {
    return std::unexpected(std::move(decoded_keys).error());
  }
  auto keys = std::move(*decoded_keys);

  if (child_count - 1 != keys.size()) {
    return err("Object key/value count mismatch");
  }

  auto object = json_generic::object_t{};
  if (!keys.empty()) {
    auto pos = schema_end + 1;
    for (size_t index = 0; index < keys.size(); ++index) {
      auto const next = encoded.find('|', pos);
      auto const val_key =
        next == std::string_view::npos ? encoded.substr(pos) : encoded.substr(pos, next - pos);
      auto node = decode(val_key, values, depth + 1, node_count, byte_count, false);
      if (!node) {
        return node;
      }
      object.emplace(keys[index], std::move(*node));
      if (next != std::string_view::npos) {
        pos = next + 1;
      }
    }
  }

  return make_node(std::move(object));
}

inline auto decode(std::string_view key, glz::generic::array_t const& values, size_t const depth,
                   size_t& node_count, size_t& byte_count, bool const count_node) -> result<json_generic> {
  if (depth >= kMaxDepth) {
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
        if (encoded.size() > kMaxDecompressedBytes - byte_count) {
          return err("Decompression byte limit exceeded");
        }
        byte_count += encoded.size();
        return decode_array(encoded, values, depth, node_count, byte_count);
      case 'b':
        return decode_bool(encoded);
      case 'n':
        return decode_number(encoded, byte_count);
      case 'N':
        return decode_special_number(encoded);
      case 'o':
        if (encoded.size() > kMaxDecompressedBytes - byte_count) {
          return err("Decompression byte limit exceeded");
        }
        byte_count += encoded.size();
        return decode_object(encoded, values, depth, node_count, byte_count);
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

/// @brief 文字列が JSON エスケープを要するか判定する
inline auto needs_json_escape(std::string_view const sv) noexcept -> bool {
  for (auto const raw : sv) {
    auto const c = static_cast<unsigned char>(raw);
    if (c < 0x20 || c == '"' || c == '\\') {
      return true;
    }
  }
  return false;
}

/// @brief Glaze の write_json と完全互換な形式で JSON 文字列を出力へ追記する
inline auto append_glaze_json_string(std::string& output, std::string_view const sv,
                                     std::string& scratch) -> void {
  if (!needs_json_escape(sv)) {
    output.push_back('"');
    output.append(sv.data(), sv.size());
    output.push_back('"');
    return;
  }
  scratch.clear();
  (void)glz::write_json(sv, scratch);
  output.append(scratch.data(), scratch.size());
}

/// @brief ストリーミング復元用のキャッシュ済みオブジェクトスキーマ
struct StreamDecodedSchema {
  std::vector<std::string> json_key_prefixes{};
  std::vector<size_t> emit_order{};
  std::vector<uint8_t> is_duplicate{};
  bool is_identity_order = true;
  size_t extra_nodes = 0;
  size_t extra_bytes = 0;
};

/// @brief 中間 DOM を介さず JSON 文字列へ直接復元するコンテキスト
struct StreamDecompressContext {
  std::vector<std::string> const& values;
  std::vector<size_t> schema_cache_slots{};
  std::vector<StreamDecodedSchema> schemas{};
  std::string scratch{};
  size_t node_count = 0;
  size_t byte_count = 0;
};

inline auto decode_stream(StreamDecompressContext& ctx, std::string_view key, size_t const depth,
                          bool const count_node, std::string* output) -> result<void>;

inline auto append_double_stream(double const value, std::string& scratch, std::string* output) -> void {
  if (output == nullptr) {
    return;
  }
  auto const normalized = value == 0.0 ? 0.0 : value;
  scratch.clear();
  (void)glz::write_json(normalized, scratch);
  output->append(scratch.data(), scratch.size());
}

inline auto append_u64_stream(uint64_t const value, bool const negative, std::string& scratch,
                              std::string* output) -> result<void> {
  if (!negative) {
    if (output != nullptr) {
      auto buf = std::array<char, 24>{};
      auto const [ptr, ec] = std::to_chars(buf.data(), buf.data() + buf.size(), value);
      if (ec != std::errc{}) {
        return err("Failed to format integer");
      }
      output->append(buf.data(), static_cast<size_t>(ptr - buf.data()));
    }
    return {};
  }
  if (value == 0) {
    if (output != nullptr) {
      output->push_back('0');
    }
    return {};
  }
  if (value <= (uint64_t{1} << 63)) {
    if (output != nullptr) {
      auto const signed_val =
        value == (uint64_t{1} << 63) ? std::numeric_limits<int64_t>::min() : -static_cast<int64_t>(value);
      auto buf = std::array<char, 24>{};
      auto const [ptr, ec] = std::to_chars(buf.data(), buf.data() + buf.size(), signed_val);
      if (ec != std::errc{}) {
        return err("Failed to format integer");
      }
      output->append(buf.data(), static_cast<size_t>(ptr - buf.data()));
    }
    return {};
  }
  auto buf = std::array<char, 24>{};
  buf[0] = '-';
  auto const [ptr, ec] = std::to_chars(buf.data() + 1, buf.data() + buf.size(), value);
  if (ec != std::errc{}) {
    return err("Failed to format integer");
  }
  auto parsed = parse_number(std::string_view{buf.data(), static_cast<size_t>(ptr - buf.data())});
  if (!parsed) {
    return std::unexpected(std::move(parsed).error());
  }
  append_double_stream(*parsed, scratch, output);
  return {};
}

inline auto decode_number_stream(std::string_view encoded, StreamDecompressContext& ctx,
                                 std::string* output) -> result<void> {
  if (ctx.byte_count >= kMaxDecompressedBytes) {
    return err("Decompression byte limit exceeded");
  }
  auto const payload = encoded.substr(2);
  auto const cost = number_decode_cost(payload);
  if (cost > kMaxDecompressedBytes - ctx.byte_count) {
    return err("Decompression byte limit exceeded");
  }
  ctx.byte_count += cost;

  auto remaining = payload;
  auto negative = false;
  if (!remaining.empty() && remaining.front() == '-') {
    negative = true;
    remaining.remove_prefix(1);
  }
  if (remaining.find('.') == std::string_view::npos) {
    if (!remaining.empty() && remaining.front() == ':') {
      remaining.remove_prefix(1);
    }
    if (remaining.empty()) {
      return err("Empty base62 string");
    }
    remaining = strip_leading_zeroes(remaining);
    if (remaining.size() > kMaxBase62Digits) {
      return err("Base62 string too long");
    }
    if (remaining.size() <= 10) {
      auto parsed = from_base62(remaining);
      if (!parsed) {
        return std::unexpected(std::move(parsed).error());
      }
      return append_u64_stream(*parsed, negative, ctx.scratch, output);
    }
    if (remaining.size() == 11) {
      if (auto parsed = from_base62(remaining)) {
        return append_u64_stream(*parsed, negative, ctx.scratch, output);
      }
    }
    auto integer = base62_to_decimal(remaining);
    if (!integer) {
      return std::unexpected(std::move(integer).error());
    }
    auto signed_digits = std::string{};
    if (negative && *integer != "0") {
      signed_digits.push_back('-');
    }
    signed_digits += *integer;
    auto parsed = parse_number(signed_digits);
    if (!parsed) {
      return std::unexpected(std::move(parsed).error());
    }
    append_double_stream(*parsed, ctx.scratch, output);
    return {};
  }

  auto parsed = s_to_num(payload);
  if (!parsed) {
    return std::unexpected(std::move(parsed).error());
  }
  append_double_stream(*parsed, ctx.scratch, output);
  return {};
}

inline auto decode_schema_plain_view(std::string_view encoded, size_t& byte_count) -> result<std::string_view> {
  if (encoded.size() > 1 && encoded[1] == '|') {
    switch (encoded[0]) {
      case 's': {
        auto const length = encoded.size() - 2;
        if (length > kMaxDecompressedBytes - byte_count) {
          return err("Decompression byte limit exceeded");
        }
        byte_count += length;
        return encoded.substr(2);
      }
      case 'a':
      case 'b':
      case 'n':
      case 'N':
      case 'o':
        return err("Decoded object key schema must be a string or string array");
      default:
        break;
    }
  }
  if (encoded.size() > kMaxDecompressedBytes - byte_count) {
    return err("Decompression byte limit exceeded");
  }
  byte_count += encoded.size();
  return encoded;
}

inline auto decode_schema_key_stream(std::string_view key, std::vector<std::string> const& values,
                                     size_t& byte_count) -> result<std::string_view> {
  auto index = from_base62(key);
  if (!index) {
    return std::unexpected(std::move(index).error());
  }
  if (*index >= values.size()) {
    return err("Value key out of range");
  }
  auto const encoded = std::string_view{values[*index]};
  if (encoded.size() > 1 && encoded[1] == '|') {
    switch (encoded[0]) {
      case 'a':
      case 'b':
      case 'n':
      case 'N':
      case 'o':
        return err("Decoded object key must be a string");
      default:
        break;
    }
  }
  return decode_schema_plain_view(encoded, byte_count);
}

inline auto decode_schema_stream(StreamDecompressContext& ctx, std::string_view key) -> result<size_t> {
  auto index = from_base62(key);
  if (!index) {
    return std::unexpected(std::move(index).error());
  }
  if (*index >= ctx.values.size()) {
    return err("Value key out of range");
  }
  auto const schema_value_idx = static_cast<size_t>(*index);
  if (auto const slot = ctx.schema_cache_slots[schema_value_idx]; slot != 0) {
    auto const schema_idx = slot - 1;
    auto const& schema = ctx.schemas[schema_idx];
    if (schema.extra_nodes > kMaxDecompressedNodes - ctx.node_count) {
      return err("Decompression node limit exceeded");
    }
    ctx.node_count += schema.extra_nodes;
    if (schema.extra_bytes > kMaxDecompressedBytes - ctx.byte_count) {
      return err("Decompression byte limit exceeded");
    }
    ctx.byte_count += schema.extra_bytes;
    return schema_idx;
  }

  auto const start_nodes = ctx.node_count;
  auto const start_bytes = ctx.byte_count;
  auto const encoded = std::string_view{ctx.values[schema_value_idx]};
  auto schema = StreamDecodedSchema{};

  if (encoded.size() > 1 && encoded[0] == 'a' && encoded[1] == '|') {
    if (encoded.size() > kMaxDecompressedBytes - ctx.byte_count) {
      return err("Decompression byte limit exceeded");
    }
    ctx.byte_count += encoded.size();
    if (encoded != "a|") {
      auto const key_count = count_delimiters(encoded);
      if (key_count > kMaxDecompressedNodes - ctx.node_count) {
        return err("Decompression node limit exceeded");
      }
      ctx.node_count += key_count;

      schema.json_key_prefixes.reserve(key_count);
      schema.is_duplicate.reserve(key_count);
      auto unique_entries = std::vector<std::pair<std::string_view, size_t>>{};
      unique_entries.reserve(key_count);
      auto seen_set = std::unordered_set<std::string_view>{};
      auto const use_hash = key_count > 16;
      if (use_hash) {
        seen_set.reserve(key_count);
      }

      auto pos = size_t{2};
      auto orig_idx = size_t{0};
      while (pos <= encoded.size()) {
        auto const next = encoded.find('|', pos);
        auto const part = next == std::string_view::npos ? encoded.substr(pos) : encoded.substr(pos, next - pos);
        auto decoded_key = decode_schema_key_stream(part, ctx.values, ctx.byte_count);
        if (!decoded_key) {
          return std::unexpected(std::move(decoded_key).error());
        }

        auto is_dup = false;
        if (use_hash) {
          is_dup = !seen_set.insert(*decoded_key).second;
        } else {
          for (auto const& [existing_key, existing_idx] : unique_entries) {
            (void)existing_idx;
            if (existing_key == *decoded_key) {
              is_dup = true;
              break;
            }
          }
        }

        if (is_dup) {
          schema.is_duplicate.push_back(1);
          schema.json_key_prefixes.emplace_back();
        } else {
          schema.is_duplicate.push_back(0);
          unique_entries.emplace_back(*decoded_key, orig_idx);
          auto prefix = std::string{};
          prefix.reserve(decoded_key->size() + 3);
          append_glaze_json_string(prefix, *decoded_key, ctx.scratch);
          prefix.push_back(':');
          schema.json_key_prefixes.push_back(std::move(prefix));
        }

        ++orig_idx;
        if (next == std::string_view::npos) {
          break;
        }
        pos = next + 1;
      }

      auto already_sorted = unique_entries.size() == key_count;
      if (already_sorted) {
        for (size_t i = 1; i < unique_entries.size(); ++i) {
          if (!(unique_entries[i - 1].first < unique_entries[i].first)) {
            already_sorted = false;
            break;
          }
        }
      }
      schema.is_identity_order = already_sorted;
      if (!already_sorted) {
        std::sort(unique_entries.begin(), unique_entries.end(),
                  [](auto const& lhs, auto const& rhs) { return lhs.first < rhs.first; });
        schema.emit_order.reserve(unique_entries.size());
        for (auto const& [k, idx] : unique_entries) {
          (void)k;
          schema.emit_order.push_back(idx);
        }
      }
    }
  } else {
    if (encoded.size() > 1 && encoded[1] == '|') {
      switch (encoded[0]) {
        case 'b':
        case 'n':
        case 'N':
        case 'o':
          return err("Decoded object key schema must be a string or string array");
        default:
          break;
      }
    }
    auto single = decode_schema_plain_view(encoded, ctx.byte_count);
    if (!single) {
      return std::unexpected(std::move(single).error());
    }
    schema.is_duplicate.push_back(0);
    auto prefix = std::string{};
    prefix.reserve(single->size() + 3);
    append_glaze_json_string(prefix, *single, ctx.scratch);
    prefix.push_back(':');
    schema.json_key_prefixes.push_back(std::move(prefix));
    schema.is_identity_order = true;
  }

  schema.extra_nodes = ctx.node_count - start_nodes;
  schema.extra_bytes = ctx.byte_count - start_bytes;
  auto const schema_idx = ctx.schemas.size();
  ctx.schemas.push_back(std::move(schema));
  ctx.schema_cache_slots[schema_value_idx] = schema_idx + 1;
  return schema_idx;
}

inline auto decode_array_stream(StreamDecompressContext& ctx, std::string_view encoded, size_t const depth,
                                std::string* output) -> result<void> {
  if (output != nullptr) {
    output->push_back('[');
  }
  if (encoded == "a|") {
    if (output != nullptr) {
      output->push_back(']');
    }
    return {};
  }

  auto const child_count = count_delimiters(encoded);
  if (child_count > kMaxDecompressedNodes - ctx.node_count) {
    return err("Decompression node limit exceeded");
  }
  ctx.node_count += child_count;

  auto pos = size_t{2};
  auto first = true;
  while (pos <= encoded.size()) {
    auto const next = encoded.find('|', pos);
    auto const part = next == std::string_view::npos ? encoded.substr(pos) : encoded.substr(pos, next - pos);
    if (!first && output != nullptr) {
      output->push_back(',');
    }
    first = false;
    auto res = decode_stream(ctx, part, depth + 1, false, output);
    if (!res) {
      return res;
    }
    if (next == std::string_view::npos) {
      break;
    }
    pos = next + 1;
  }

  if (output != nullptr) {
    output->push_back(']');
  }
  return {};
}

inline auto decode_object_stream(StreamDecompressContext& ctx, std::string_view encoded, size_t const depth,
                                 std::string* output) -> result<void> {
  if (encoded == "o|") {
    if (output != nullptr) {
      *output += "{}";
    }
    return {};
  }

  auto const child_count = count_delimiters(encoded);
  if (child_count > kMaxDecompressedNodes - ctx.node_count) {
    return err("Decompression node limit exceeded");
  }
  ctx.node_count += child_count;
  if (child_count < 1) {
    return err("Object encoding is malformed");
  }

  auto const schema_end = encoded.find('|', 2);
  auto const schema_key =
    schema_end == std::string_view::npos ? encoded.substr(2) : encoded.substr(2, schema_end - 2);
  auto schema_idx_res = decode_schema_stream(ctx, schema_key);
  if (!schema_idx_res) {
    return std::unexpected(std::move(schema_idx_res).error());
  }
  auto const schema_idx = *schema_idx_res;
  auto const key_count = ctx.schemas[schema_idx].is_duplicate.size();
  if (child_count - 1 != key_count) {
    return err("Object key/value count mismatch");
  }

  if (key_count == 0) {
    if (output != nullptr) {
      *output += "{}";
    }
    return {};
  }

  auto const is_identity = ctx.schemas[schema_idx].is_identity_order;
  if (is_identity || output == nullptr) {
    if (output != nullptr) {
      output->push_back('{');
    }
    auto pos = schema_end + 1;
    for (size_t i = 0; i < key_count; ++i) {
      auto const next = encoded.find('|', pos);
      auto const val_key =
        next == std::string_view::npos ? encoded.substr(pos) : encoded.substr(pos, next - pos);
      if (output != nullptr) {
        if (i != 0) {
          output->push_back(',');
        }
        auto const& prefix = ctx.schemas[schema_idx].json_key_prefixes[i];
        output->append(prefix.data(), prefix.size());
      }
      auto res = decode_stream(ctx, val_key, depth + 1, false, output);
      if (!res) {
        return res;
      }
      if (next != std::string_view::npos) {
        pos = next + 1;
      }
    }
    if (output != nullptr) {
      output->push_back('}');
    }
    return {};
  }

  auto decoded_values = std::vector<std::string>(key_count);
  auto pos = schema_end + 1;
  for (size_t i = 0; i < key_count; ++i) {
    auto const next = encoded.find('|', pos);
    auto const val_key =
      next == std::string_view::npos ? encoded.substr(pos) : encoded.substr(pos, next - pos);
    auto* target = ctx.schemas[schema_idx].is_duplicate[i] != 0 ? nullptr : &decoded_values[i];
    auto res = decode_stream(ctx, val_key, depth + 1, false, target);
    if (!res) {
      return res;
    }
    if (next != std::string_view::npos) {
      pos = next + 1;
    }
  }

  output->push_back('{');
  auto const& emit_order = ctx.schemas[schema_idx].emit_order;
  auto const& prefixes = ctx.schemas[schema_idx].json_key_prefixes;
  for (size_t i = 0; i < emit_order.size(); ++i) {
    if (i != 0) {
      output->push_back(',');
    }
    auto const orig_idx = emit_order[i];
    output->append(prefixes[orig_idx].data(), prefixes[orig_idx].size());
    output->append(decoded_values[orig_idx].data(), decoded_values[orig_idx].size());
  }
  output->push_back('}');
  return {};
}

inline auto decode_stream(StreamDecompressContext& ctx, std::string_view key, size_t const depth,
                          bool const count_node, std::string* output) -> result<void> {
  if (depth >= kMaxDepth) {
    return err("Decompression depth limit exceeded");
  }
  if (count_node && ++ctx.node_count > kMaxDecompressedNodes) {
    return err("Decompression node limit exceeded");
  }
  if (key.empty() || key == "_") {
    if (output != nullptr) {
      *output += "null";
    }
    return {};
  }

  auto index = from_base62(key);
  if (!index) {
    return std::unexpected(std::move(index).error());
  }
  if (*index >= ctx.values.size()) {
    return err("Value key out of range");
  }

  auto const encoded = std::string_view{ctx.values[*index]};
  if (encoded.size() > 1 && encoded[1] == '|') {
    switch (encoded[0]) {
      case 'a':
        if (encoded.size() > kMaxDecompressedBytes - ctx.byte_count) {
          return err("Decompression byte limit exceeded");
        }
        ctx.byte_count += encoded.size();
        return decode_array_stream(ctx, encoded, depth, output);
      case 'b':
        if (encoded == "b|T") {
          if (output != nullptr) {
            *output += "true";
          }
          return {};
        }
        if (encoded == "b|F") {
          if (output != nullptr) {
            *output += "false";
          }
          return {};
        }
        return err("Unknown boolean encoding");
      case 'n':
        return decode_number_stream(encoded, ctx, output);
      case 'N':
        if (encoded == "N|+" || encoded == "N|-" || encoded == "N|0") {
          return err("Special number encoding is not supported in JSON");
        }
        return err("Unknown special number encoding");
      case 'o':
        if (encoded.size() > kMaxDecompressedBytes - ctx.byte_count) {
          return err("Decompression byte limit exceeded");
        }
        ctx.byte_count += encoded.size();
        return decode_object_stream(ctx, encoded, depth, output);
      case 's': {
        auto const length = encoded.size() - 2;
        if (length > kMaxDecompressedBytes - ctx.byte_count) {
          return err("Decompression byte limit exceeded");
        }
        ctx.byte_count += length;
        if (output != nullptr) {
          append_glaze_json_string(*output, encoded.substr(2), ctx.scratch);
        }
        return {};
      }
      default:
        break;
    }
  }

  if (encoded.size() > kMaxDecompressedBytes - ctx.byte_count) {
    return err("Decompression byte limit exceeded");
  }
  ctx.byte_count += encoded.size();
  if (output != nullptr) {
    append_glaze_json_string(*output, encoded, ctx.scratch);
  }
  return {};
}

} // namespace yase_json::detail

namespace yase_json {

[[nodiscard]] inline auto try_decompress(std::string_view compressed_json_str) -> Result<std::string> {
  using CompressedPayload = std::tuple<std::vector<std::string>, std::string>;
  auto payload = CompressedPayload{};
  if (auto const fast_ec = glz::read_json(payload, compressed_json_str); !fast_ec) {
    auto const& values = std::get<0>(payload);
    auto const& root_key = std::get<1>(payload);
    auto ctx = detail::StreamDecompressContext{
      .values = values,
      .schema_cache_slots = std::vector<size_t>(values.size(), 0),
      .schemas = {},
      .scratch = {},
      .node_count = 0,
      .byte_count = 0,
    };
    auto out = std::string{};
    out.reserve(compressed_json_str.size() * 2);
    auto res = detail::decode_stream(ctx, root_key, 0, true, &out);
    if (!res) {
      return std::unexpected(std::move(res).error());
    }
    return out;
  }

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
