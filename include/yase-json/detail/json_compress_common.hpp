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

/// @brief base62 エンコードに使う文字表
inline constexpr auto BASE62_CHARS = std::string_view{"0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz"};
/// @brief IEEE 754 double で正確に扱える最大の整数値
inline constexpr auto MAX_SAFE_INTEGER = std::string_view{"9007199254740991"};
/// @brief JSON の入れ子の深さ上限
inline constexpr auto kMaxDepth = size_t{512};
/// @brief 展開結果として許可するノード数の上限
inline constexpr auto kMaxDecompressedNodes = size_t{1'000'000};
/// @brief 展開結果として許可するバイト数の上限
inline constexpr auto kMaxDecompressedBytes = size_t{64 * 1024 * 1024};
/// @brief base62 文字列として許可する最大桁数
inline constexpr auto kMaxBase62Digits = size_t{512};
/// @brief 10 進数文字列として許可する最大有効桁数
inline constexpr auto kMaxBase62DecimalDigits = size_t{918};

/// @brief base62 文字から数値への変換表
inline constexpr auto decode_table = [] {
  auto table = std::array<uint8_t, 256>{};
  table.fill(0);
  for (size_t i = 0; i < BASE62_CHARS.size(); ++i) {
    table[static_cast<uint8_t>(BASE62_CHARS[i])] = static_cast<uint8_t>(i);
  }
  return table;
}();

/// @brief 各文字が base62 文字として有効かを示す表
inline constexpr auto valid_table = [] {
  auto table = std::array<bool, 256>{};
  table.fill(false);
  for (auto const c : BASE62_CHARS) {
    table[static_cast<uint8_t>(c)] = true;
  }
  return table;
}();

/**
 * @brief string_view の内容を所有する std::string へコピーする
 * @param view コピー元の文字列ビュー
 * @return コピーした文字列
 */
inline constexpr auto string_from_view(std::string_view const view) -> std::string {
  return std::string{view.begin(), view.end()};
}

/**
 * @brief 10 進数字列の先頭ゼロを取り除く
 * @param digits 対象の数字列
 * @return 先頭ゼロを除いたビュー（全てゼロなら 1 文字の "0"）
 */
inline constexpr auto strip_leading_zeroes(std::string_view digits) noexcept -> std::string_view {
  while (digits.size() > 1 && digits.front() == '0') {
    digits.remove_prefix(1);
  }
  return digits;
}

/**
 * @brief 符号なし整数を 10 進文字列として追記する
 * @param output 追記先の文字列
 * @param value 変換する値
 */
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

/**
 * @brief 符号なし整数を base62 文字列へ変換する
 * @param value 変換する値
 * @return base62 文字列
 */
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

/**
 * @brief 符号なし整数を base62 文字列として出力バッファへ直接追記する
 * @param output 追記先の文字列
 * @param value 変換する値
 */
inline constexpr auto append_base62(std::string& output, uint64_t value) -> void {
  if (value == 0) {
    output.push_back('0');
    return;
  }
  auto buf = std::array<char, 12>{};
  auto count = size_t{0};
  while (value > 0) {
    buf[count++] = BASE62_CHARS[value % 62];
    value /= 62;
  }
  while (count > 0) {
    output.push_back(buf[--count]);
  }
}

/**
 * @brief base62 文字列を符号なし整数へ変換する
 * @param encoded base62 文字列
 * @return 変換結果、またはエラー
 */
inline constexpr auto from_base62(std::string_view encoded) -> result<uint64_t> {
  if (encoded.empty()) {
    return err("Empty base62 string");
  }
  if (encoded.size() > kMaxBase62Digits) {
    return err("Base62 string too long");
  }
  if (encoded.size() > 1 && encoded.front() == '0') {
    return err("Base62 string has leading zero");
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

/**
 * @brief 10 進数字列を符号なし 64bit 整数として解釈する
 * @param digits 検証済みの 10 進数字列
 * @return 解釈結果
 */
inline constexpr auto parse_u64_digits(std::string_view digits) noexcept -> uint64_t {
  auto value = uint64_t{0};
  for (auto const ch : digits) {
    value = value * 10 + static_cast<uint64_t>(ch - '0');
  }
  return value;
}

/**
 * @brief 文字列中の '|' 区切り文字の個数を数える
 * @param value 対象の文字列
 * @return 区切り文字の個数
 */
inline constexpr auto count_delimiters(std::string_view const value) noexcept -> size_t {
  auto count = size_t{0};
  for (auto const ch : value) {
    if (ch == '|') {
      ++count;
    }
  }
  return count;
}

/**
 * @brief '|' で分割し、空要素も保持して返す
 * @param value 分割対象の文字列
 * @return 分割した各要素のビュー
 */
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

/**
 * @brief 10 進数字列が安全整数の範囲に収まるか判定する
 * @param digits 判定対象の数字列
 * @return 安全整数範囲なら true
 */
inline constexpr auto is_safe_integer_string(std::string_view digits) noexcept -> bool {
  digits = strip_leading_zeroes(digits);
  if (digits.size() != MAX_SAFE_INTEGER.size()) {
    return digits.size() < MAX_SAFE_INTEGER.size();
  }
  return digits <= MAX_SAFE_INTEGER;
}

/**
 * @brief 10 進数字列を base62 文字列へ変換する
 * @param digits 変換対象の 10 進数字列
 * @return base62 文字列
 */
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

/**
 * @brief 文字列の先頭へ別の文字列を付加する
 * @param target 付加先の文字列
 * @param prefix 先頭に追加する文字列
 */
inline constexpr auto prepend_string(std::string& target, std::string const& prefix) -> void {
  auto combined = std::string{};
  combined.reserve(prefix.size() + target.size());
  combined += prefix;
  combined += target;
  target = std::move(combined);
}

/**
 * @brief 10 進数字列を小さな定数倍する
 * @param digits 更新対象の 10 進数字列
 * @param factor 掛ける値
 */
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

/**
 * @brief 10 進数字列に小さな値を加算する
 * @param digits 更新対象の 10 進数字列
 * @param addend 加算する値
 */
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

/// @brief 数値デコードの処理量上限（バイト上限を超えたことを示す番兵値）
inline constexpr auto kMaxNumberDecodeCost = kMaxDecompressedBytes + 1;

/**
 * @brief 数値デコードの処理量を上限付きで加算する
 * @param total 現在の処理量
 * @param part 加算する処理量
 * @return 加算結果（上限を超えたら kMaxNumberDecodeCost）
 */
inline constexpr auto add_decode_cost(size_t const total, size_t const part) noexcept -> size_t {
  if (part >= kMaxNumberDecodeCost || total > kMaxNumberDecodeCost - part) {
    return kMaxNumberDecodeCost;
  }
  return total + part;
}

/**
 * @brief base62 セグメント 1 つ分のデコード処理量を見積もる
 * @param length セグメントの桁数
 * @return 見積もり処理量（上限超過時は kMaxNumberDecodeCost）
 */
inline constexpr auto base62_segment_cost(size_t const length) noexcept -> size_t {
  if (length <= 11) {
    return length + 1;
  }
  if (length > 8192) {
    return kMaxNumberDecodeCost;
  }
  return length * length;
}

/**
 * @brief 圧縮数値トークンのデコード処理量を見積もる
 * @param encoded "n|" 以降の数値エンコード
 * @return 見積もり処理量（上限超過時は kMaxNumberDecodeCost）
 */
inline constexpr auto number_decode_cost(std::string_view encoded) noexcept -> size_t {
  auto cost = size_t{0};
  auto segment_index = size_t{0};
  auto pos = size_t{0};
  while (pos <= encoded.size()) {
    auto prefix = size_t{0};
    if (pos < encoded.size() && encoded[pos] == '-' && (segment_index == 0 || segment_index == 2)) {
      ++pos;
      ++prefix;
    }
    if (pos < encoded.size() && encoded[pos] == ':') {
      ++pos;
      ++prefix;
    }
    while (pos < encoded.size() && encoded[pos] == '0') {
      ++pos;
      ++prefix;
      if (prefix >= kMaxNumberDecodeCost) {
        return kMaxNumberDecodeCost;
      }
    }
    auto significant = size_t{0};
    while (pos < encoded.size() && encoded[pos] != '.') {
      ++pos;
      ++significant;
      if (significant > 8192) {
        return kMaxNumberDecodeCost;
      }
    }
    auto const effective = (significant == 0 && prefix > 0) ? size_t{1} : significant;
    cost = add_decode_cost(cost, prefix);
    if (cost >= kMaxNumberDecodeCost) {
      return kMaxNumberDecodeCost;
    }
    cost = add_decode_cost(cost, base62_segment_cost(effective));
    if (cost >= kMaxNumberDecodeCost) {
      return kMaxNumberDecodeCost;
    }
    if (pos < encoded.size() && encoded[pos] == '.') {
      ++pos;
      ++segment_index;
      continue;
    }
    break;
  }
  return cost;
}

/**
 * @brief base62 文字列を 10 進文字列へ変換する
 * @param encoded base62 文字列
 * @return 10 進文字列、またはエラー
 */
inline constexpr auto base62_to_decimal(std::string_view encoded) -> result<std::string> {
  if (encoded.empty()) {
    return err("Empty base62 string");
  }
  encoded = strip_leading_zeroes(encoded);
  if (encoded.size() > kMaxBase62Digits) {
    return err("Base62 string too long");
  }
  if (encoded.size() <= 10) {
    auto value = from_base62(encoded);
    if (!value) {
      return std::unexpected(std::move(value).error());
    }
    auto decimal = std::string{};
    append_uint_decimal(decimal, *value);
    return decimal;
  }
  if (encoded.size() == 11) {
    auto value = from_base62(encoded);
    if (value) {
      auto decimal = std::string{};
      append_uint_decimal(decimal, *value);
      return decimal;
    }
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

/**
 * @brief 10 進数字列を compress-json の整数表現へ変換する
 * @param digits 10 進数字列
 * @return 整数エンコード文字列
 */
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

/**
 * @brief compress-json の整数表現を 10 進文字列へ変換する
 * @param encoded 整数エンコード文字列
 * @return 10 進文字列、またはエラー
 */
inline constexpr auto s_to_int_str(std::string_view encoded) -> result<std::string> {
  if (!encoded.empty() && encoded.front() == ':') {
    encoded.remove_prefix(1);
  }
  return base62_to_decimal(encoded);
}

/**
 * @brief 予約接頭辞と衝突する文字列をエスケープしてエンコードする
 * @param value 元の文字列
 * @return エスケープ済み文字列
 */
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

/**
 * @brief 文字列を逆順にしたコピーを返す
 * @param value 対象の文字列
 * @return 逆順文字列
 */
inline constexpr auto reverse_string(std::string_view value) -> std::string {
  auto reversed = std::string{};
  reversed.reserve(value.size());
  for (size_t i = value.size(); i-- > 0;) {
    reversed.push_back(value[i]);
  }
  return reversed;
}

/**
 * @brief キー一覧からスキーマキャッシュ用の署名を生成する
 * @param keys オブジェクトのキー一覧
 * @return キー長と内容を連結した署名
 */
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
