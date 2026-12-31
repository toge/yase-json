#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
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

/// @brief double で正確に表現できる最大の整数値
inline constexpr auto kMaxSafeDoubleInteger = 9007199254740991.0;

/// @brief 透過的な string_view 検索に対応する文字列ハッシュ
struct string_hash {
  using is_transparent = void;
  /**
   * @brief 文字列ビューのハッシュ値を計算する
   * @param sv 対象の文字列ビュー
   * @return ハッシュ値
   */
  auto operator()(std::string_view sv) const noexcept -> std::size_t {
    return std::hash<std::string_view>{}(sv);
  }
};

/**
 * @brief 数値が有限値であることを検証する
 * @param value 検証する値
 * @param number エラーメッセージに載せる元の数値文字列
 * @return 値、または非有限値エラー
 */
inline auto validate_finite_number(double const value, std::string_view const number) -> result<double> {
  if (!std::isfinite(value)) {
    return err("Non-finite number: " + std::string{number});
  }
  return value;
}

/**
 * @brief JSON 数値トークンを double としてパースする
 * @param token 数値トークン
 * @param value パース結果の格納先
 * @return パース結果のエラーコード
 * @note vcpkg baseline で固定した glaze 同梱 fast_float は、桁あふれ・アンダーフロー時に
 *       result_out_of_range を返しつつ有限値または inf を value へ格納する前提
 */
inline auto parse_json_double(std::string_view const token, double& value) noexcept -> std::errc {
  auto const [ptr, ec] = glz::fast_float::from_chars(
    token.data(), token.data() + token.size(), value, glz::fast_float::chars_format::json);
  if (ptr != token.data() + token.size()) {
    return std::errc::invalid_argument;
  }
  return ec;
}

/**
 * @brief 数値文字列を double としてパースする
 * @param number 数値文字列
 * @return パースした有限値、またはエラー
 * @note glaze 内蔵の数値パーサーで strtod/std::stod を置き換える（freestanding 安全）
 */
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

/// @brief 安全整数範囲の非負整数を直接 "n|[-]<base62>" 形式へフォーマットする
inline auto format_safe_integer_encoded(uint64_t value, bool const negative, char* buf) noexcept -> size_t {
  auto pos = size_t{0};
  buf[pos++] = 'n';
  buf[pos++] = '|';
  if (negative && value != 0) {
    buf[pos++] = '-';
  }
  if (value == 0) {
    buf[pos++] = '0';
    return pos;
  }
  auto const digits_start = pos;
  while (value > 0) {
    buf[pos++] = BASE62_CHARS[value % 62];
    value /= 62;
  }
  for (size_t i = 0, n = pos - digits_start; i < n / 2; ++i) {
    std::swap(buf[digits_start + i], buf[pos - 1 - i]);
  }
  return pos;
}

/// @brief 文字列が "x|" 形式の予約接頭辞エスケープを要するか判定する
inline constexpr auto needs_string_prefix_escape(std::string_view const value) noexcept -> bool {
  if (value.size() > 1 && value[1] == '|') {
    switch (value.front()) {
      case 'a':
      case 'b':
      case 'n':
      case 'N':
      case 'o':
      case 's':
        return true;
      default:
        break;
    }
  }
  return false;
}

/**
 * @brief 有限値を JSON の数値リテラル表現へ変換する
 * @param value 変換する値
 * @return JSON 数値文字列、またはエラー
 */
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

/**
 * @brief 数値を compress-json の浮動小数点エンコードへ変換する
 * @param value 変換する値
 * @return エンコード結果、またはエラー
 */
inline auto num_to_s(double const value) -> result<std::string> {
  if (value == 0.0) {
    return std::string{"0"};
  }
  if (value >= -kMaxSafeDoubleInteger && value <= kMaxSafeDoubleInteger) {
    auto const negative = value < 0.0;
    auto const abs_val = negative ? -value : value;
    auto const int_val = static_cast<uint64_t>(abs_val);
    if (static_cast<double>(int_val) == abs_val) {
      auto buf = std::array<char, 24>{};
      auto const len = format_safe_integer_encoded(int_val, negative, buf.data());
      return std::string{buf.data() + 2, len - 2};
    }
  }
  if (value < 0) {
    auto positive = num_to_s(-value);
    if (!positive) {
      return positive;
    }
    auto out = std::string{};
    out.reserve(positive->size() + 1);
    out.push_back('-');
    out += *positive;
    return out;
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

  auto encoded = int_str_to_s(a);
  encoded.push_back('.');
  encoded += int_str_to_s(reverse_string(b));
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

/**
 * @brief compress-json の浮動小数点エンコードを数値へ変換する
 * @param encoded エンコード文字列
 * @return 変換結果、またはエラー
 */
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

/// @brief ワイド整数退避用マーカー文字の選択結果
struct MarkerChoice {
  /// @brief 選んだ制御文字のコード（未選択時は -1）
  int code = -1;
  /// @brief 衝突を避けるために必要なマーカー連長
  size_t length = 0;
};

/**
 * @brief 16 進 1 文字を数値へ変換する
 * @param c 16 進文字
 * @return 変換結果（不正文字なら -1）
 */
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

/**
 * @brief 入力 JSON と衝突しない退避用マーカー文字を選ぶ
 * @param json 対象の JSON 文字列
 * @return 選んだマーカー文字と必要連長
 */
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

/**
 * @brief 64bit 整数として安全に扱う必要がある 10 進整数トークンか判定する
 * @param token 数値トークン
 * @return 16 桁以上で 64bit 範囲に収まる整数なら true
 */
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

/**
 * @brief 10 進整数トークンを compress-json の整数表現へ変換する
 * @param token 10 進整数トークン
 * @return 整数エンコード文字列
 */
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

/// @brief パース前の JSON 前処理結果
struct PreparedJson {
  /// @brief 書き換え後の JSON バッファ
  std::string buffer{};
  /// @brief ワイド整数を退避するために使ったマーカー接頭辞
  std::string marker_prefix{};
  /// @brief バッファへ書き換えたかどうか
  bool rewritten = false;

  /**
   * @brief 前処理後の JSON ビューを返す
   * @param original 元の JSON 文字列
   * @return 書き換え済みならバッファ、未書き換えなら元の文字列
   */
  auto view(std::string_view const original) const noexcept -> std::string_view {
    return rewritten ? std::string_view{buffer} : original;
  }
};

/**
 * @brief 指定位置の後続の空白を除いて ':' が続くか判定する
 * @param json 対象の JSON 文字列
 * @param pos 判定開始位置
 * @return ':' が続くなら true
 */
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

/**
 * @brief ワイド整数リテラルを文字列へ退避してパース可能な JSON に前処理する
 * @param json 元の JSON 文字列
 * @return 前処理結果、またはエラー
 * @note 64bit 整数の範囲に収まる 16 桁以上の平文整数リテラルを衝突しない文字列へ置換し、
 *       glz::generic (f64) の安全なパーサーを通して数値リテラルを失わずに済ませる
 */
inline auto prepare_json(std::string_view const json) -> result<PreparedJson> {
  auto prepared = PreparedJson{};
  auto out = std::string{};
  auto copy_from = size_t{0};
  auto const size = json.size();
  for (size_t i = 0; i < size; ++i) {
    auto const ch = json[i];
    if (ch == '"') {
      ++i;
      while (i < size) {
        auto const sc = json[i];
        if (sc == '"') {
          break;
        }
        if (sc == '\\') {
          ++i;
        }
        ++i;
      }
      continue;
    }
    if (ch != '-' && (ch < '0' || ch > '9')) {
      continue;
    }

    auto j = i;
    auto has_dot = false;
    auto has_exp = false;
    auto digit_count = size_t{0};
    while (j < size) {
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
        out.reserve(size + 32);
      }
      constexpr auto hex = std::string_view{"0123456789abcdef"};
      auto const code = static_cast<unsigned char>(prepared.marker_prefix.front());
      out.append(json.data() + copy_from, i - copy_from);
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
    out.append(json.data() + copy_from, size - copy_from);
    prepared.buffer = std::move(out);
    prepared.rewritten = true;
  }
  return prepared;
}

/**
 * @brief 文字列が JSON の数値リテラルとして妥当か判定する
 * @param token 判定対象のトークン
 * @return 妥当な数値リテラルなら true
 */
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

/**
 * @brief アンダーフローする小数リテラルを 0 へ書き換える
 * @param json 対象の JSON 文字列
 * @return 書き換えの有無と書き換え後の文字列
 */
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

/**
 * @brief JSON 文字列を glaze の汎用 DOM へパースする
 * @param view 前処理済みの JSON 文字列
 * @return パース結果、またはエラー
 */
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

/**
 * @brief 数値を compress-json の "n|" 付き表現へ変換する
 * @param value 変換する値
 * @return エンコード結果、またはエラー
 */
inline auto encode_number(double const value) -> result<std::string> {
  if (!std::isfinite(value)) {
    return err("Non-finite numbers are not supported in JSON");
  }
  if (value == 0.0) {
    return std::string{"n|0"};
  }
  if (value >= -kMaxSafeDoubleInteger && value <= kMaxSafeDoubleInteger) {
    auto const negative = value < 0.0;
    auto const abs_val = negative ? -value : value;
    auto const int_val = static_cast<uint64_t>(abs_val);
    if (static_cast<double>(int_val) == abs_val) {
      auto buf = std::array<char, 24>{};
      auto const len = format_safe_integer_encoded(int_val, negative, buf.data());
      return std::string{buf.data(), len};
    }
  }
  auto encoded = num_to_s(value);
  if (!encoded) {
    return encoded;
  }
  auto out = std::string{};
  out.reserve(encoded->size() + 2);
  out += "n|";
  out += *encoded;
  return out;
}

/// @brief values 配列へのインデックス参照型フラットハッシュテーブル
class FlatValueIndex {
public:
  /// @brief オープンアドレス法の 1 スロット
  struct Slot {
    size_t hash = 0;
    uint32_t index = 0;
    uint32_t gen = 0;
  };

  /// @brief 想定要素数に応じてテーブル容量を予約する
  auto reserve(size_t const expected) -> void {
    if (expected == 0) {
      return;
    }
    auto capacity = size_t{16};
    while (capacity * 7 < expected * 10) {
      capacity <<= 1;
    }
    if (slots_.size() < capacity) {
      rehash(capacity);
    }
  }

  /// @brief 文字列ビューで検索し、未登録なら所有文字列を values へ追加する
  auto find_or_insert_view(std::vector<std::string>& values, std::string_view const value) -> uint32_t {
    if (slots_.empty()) {
      slots_.assign(16, Slot{});
    }
    auto const h = hash_value(value);
    auto const mask = slots_.size() - 1;
    auto pos = static_cast<size_t>(h) & mask;
    while (slots_[pos].gen == gen_) {
      if (slots_[pos].hash == h && std::string_view{values[slots_[pos].index]} == value) {
        return slots_[pos].index;
      }
      pos = (pos + 1) & mask;
    }
    if ((count_ + 1) * 10 >= slots_.size() * 7) {
      rehash(slots_.size() * 2);
      auto const new_mask = slots_.size() - 1;
      pos = static_cast<size_t>(h) & new_mask;
      while (slots_[pos].gen == gen_) {
        pos = (pos + 1) & new_mask;
      }
    }
    auto const index = static_cast<uint32_t>(values.size());
    values.emplace_back(value.data(), value.size());
    slots_[pos] = {h, index, gen_};
    ++count_;
    return index;
  }

  /// @brief 所有済み文字列で検索し、未登録なら values へムーブして追加する
  auto find_or_insert_owned(std::vector<std::string>& values, std::string&& value) -> uint32_t {
    if (slots_.empty()) {
      slots_.assign(16, Slot{});
    }
    auto const h = hash_value(value);
    auto const mask = slots_.size() - 1;
    auto pos = static_cast<size_t>(h) & mask;
    while (slots_[pos].gen == gen_) {
      if (slots_[pos].hash == h && std::string_view{values[slots_[pos].index]} == value) {
        return slots_[pos].index;
      }
      pos = (pos + 1) & mask;
    }
    if ((count_ + 1) * 10 >= slots_.size() * 7) {
      rehash(slots_.size() * 2);
      auto const new_mask = slots_.size() - 1;
      pos = static_cast<size_t>(h) & new_mask;
      while (slots_[pos].gen == gen_) {
        pos = (pos + 1) & new_mask;
      }
    }
    auto const index = static_cast<uint32_t>(values.size());
    values.emplace_back(std::move(value));
    slots_[pos] = {h, index, gen_};
    ++count_;
    return index;
  }

  /// @brief 指定値に対応するスロットをバックワードシフトで削除する
  auto erase(std::string_view const value, std::vector<std::string> const& values) noexcept -> void {
    if (slots_.empty()) {
      return;
    }
    auto const h = hash_value(value);
    auto const mask = slots_.size() - 1;
    auto pos = static_cast<size_t>(h) & mask;
    while (slots_[pos].gen == gen_) {
      if (slots_[pos].hash == h && std::string_view{values[slots_[pos].index]} == value) {
        auto hole = pos;
        auto next = (pos + 1) & mask;
        while (slots_[next].gen == gen_) {
          auto const ideal = static_cast<size_t>(slots_[next].hash) & mask;
          if (((hole - ideal) & mask) < ((next - ideal) & mask)) {
            slots_[hole] = slots_[next];
            hole = next;
          }
          next = (next + 1) & mask;
        }
        slots_[hole].gen = 0;
        --count_;
        return;
      }
      pos = (pos + 1) & mask;
    }
  }

  /// @brief 世代番号を進めてインデックスを O(1) で論理クリアする
  auto clear() noexcept -> void {
    ++gen_;
    if (gen_ == 0) {
      for (auto& slot : slots_) {
        slot.gen = 0;
      }
      gen_ = 1;
    }
    count_ = 0;
  }

private:
  /// @brief 文字列のハッシュ値を計算する
  static auto hash_value(std::string_view const value) noexcept -> size_t {
    return std::hash<std::string_view>{}(value);
  }

  /// @brief スロット表を指定サイズへ再構築する
  auto rehash(size_t const new_size) -> void {
    auto old = std::move(slots_);
    slots_.assign(new_size, Slot{});
    auto const mask = new_size - 1;
    for (auto const& slot : old) {
      if (slot.gen != gen_) {
        continue;
      }
      auto pos = static_cast<size_t>(slot.hash) & mask;
      while (slots_[pos].gen == gen_) {
        pos = (pos + 1) & mask;
      }
      slots_[pos] = slot;
    }
  }

  std::vector<Slot> slots_{};
  uint32_t gen_ = 1;
  size_t count_ = 0;
};

/// @brief 構造圧縮中の値テーブルとスキーマキャッシュを保持するコンテキスト
struct CompressionMemory {
  /// @brief 圧縮後の各値文字列
  std::vector<std::string> values{};
  FlatValueIndex value_index{};
  std::unordered_map<std::string, std::string,
                     string_hash, std::equal_to<>> schema_cache{};
  std::string marker_prefix{};
  std::string schema_sig_scratch{};
  std::string string_escape_scratch{};

  /// @brief 入力サイズに応じたテーブル初期容量を予約する
  auto reserve_for_input(size_t const input_bytes) -> void {
    auto const estimated_values = std::min<size_t>(input_bytes / 16 + 16, 65536);
    values.reserve(estimated_values);
    value_index.reserve(estimated_values);
  }

  /// @brief 文字列ビューを値テーブルへ登録し、base62 キーを out へ直接追記する
  auto append_value_key(std::string& out, std::string_view const value) -> void {
    auto const index = value_index.find_or_insert_view(values, value);
    append_base62(out, index);
  }

  /// @brief 所有済み文字列を値テーブルへ登録し、base62 キーを out へ直接追記する
  auto append_value_key_owned(std::string& out, std::string&& value) -> void {
    auto const index = value_index.find_or_insert_owned(values, std::move(value));
    append_base62(out, index);
  }

  /**
   * @brief 所有文字列を値テーブルへ登録し、そのキーを返す
   * @param value 登録する文字列
   * @return 値テーブルのキー
   */
  auto get_value_key(std::string value) -> std::string {
    auto const index = value_index.find_or_insert_owned(values, std::move(value));
    auto key = std::string{};
    append_base62(key, index);
    return key;
  }

  /// @brief 予約接頭辞が必要な場合のみスクラッチへ "s|" を付与してビューを返す
  auto encode_string_view(std::string_view const value) -> std::string_view {
    if (!needs_string_prefix_escape(value)) {
      return value;
    }
    string_escape_scratch.clear();
    string_escape_scratch.reserve(value.size() + 2);
    string_escape_scratch += "s|";
    string_escape_scratch.append(value.data(), value.size());
    return string_escape_scratch;
  }

  /// @brief オブジェクトから直接スキーマキーを解決する（ヒット時はアロケーション 0）
  auto get_schema_view(glz::generic::object_t const& object) -> std::string_view {
    schema_sig_scratch.clear();
    for (auto const& [key, ignored] : object) {
      std::ignore = ignored;
      append_uint_decimal(schema_sig_scratch, key.size());
      schema_sig_scratch.push_back(':');
      schema_sig_scratch.append(key.data(), key.size());
    }

    if (auto const it = schema_cache.find(std::string_view{schema_sig_scratch}); it != schema_cache.end()) {
      return it->second;
    }

    auto signature = schema_sig_scratch;
    auto encoded = std::string{};
    encoded.reserve(object.size() * 4 + 2);
    encoded.push_back('a');
    for (auto const& [key, ignored] : object) {
      std::ignore = ignored;
      encoded.push_back('|');
      append_value_key(encoded, encode_string_view(key));
    }
    if (encoded.size() == 1) {
      encoded.push_back('|');
    }

    auto const schema_key = get_value_key(std::move(encoded));
    auto [it, inserted] = schema_cache.emplace(std::move(signature), schema_key);
    (void)inserted;
    return it->second;
  }

  /**
   * @brief キー一覧をスキーマとして登録し、そのキーを返す
   * @param keys オブジェクトのキー一覧
   * @return スキーマのキー
   */
  auto get_schema(std::vector<std::string> const& keys) -> std::string {
    schema_sig_scratch.clear();
    for (auto const& key : keys) {
      append_uint_decimal(schema_sig_scratch, key.size());
      schema_sig_scratch.push_back(':');
      schema_sig_scratch.append(key.data(), key.size());
    }

    if (auto const it = schema_cache.find(std::string_view{schema_sig_scratch}); it != schema_cache.end()) {
      return it->second;
    }

    auto signature = schema_sig_scratch;
    auto encoded = std::string{};
    encoded.reserve(keys.size() * 4 + 2);
    encoded.push_back('a');
    for (auto const& key : keys) {
      encoded.push_back('|');
      append_value_key(encoded, encode_string_view(key));
    }
    if (encoded.size() == 1) {
      encoded.push_back('|');
    }

    auto const schema_key = get_value_key(std::move(encoded));
    schema_cache.emplace(std::move(signature), schema_key);
    return schema_key;
  }

  /// @brief 値を圧縮してキー文字列を out へ直接追記する
  auto add_value_into(glz::generic const& value, std::string& out, bool const array_element = false,
                      size_t const depth = 0) -> result<void> {
    if (depth >= kMaxDepth) {
      return err("Compression depth limit exceeded");
    }
    if (value.is_null()) {
      if (array_element) {
        out.push_back('_');
      }
      return {};
    }

    if (value.is_object()) {
      auto const& object = value.get<glz::generic::object_t>();
      if (object.empty()) {
        append_value_key(out, "o|");
        return {};
      }

      auto encoded = std::string{};
      encoded.reserve(object.size() * 4 + 8);
      encoded += "o|";
      auto const schema_key = get_schema_view(object);
      encoded.append(schema_key.data(), schema_key.size());
      for (auto const& [key, child] : object) {
        std::ignore = key;
        encoded.push_back('|');
        auto res = add_value_into(child, encoded, false, depth + 1);
        if (!res) {
          return res;
        }
      }
      append_value_key_owned(out, std::move(encoded));
      return {};
    }

    if (value.is_array()) {
      auto const& arr = value.get<glz::generic::array_t>();
      if (arr.empty()) {
        append_value_key(out, "a|");
        return {};
      }
      auto encoded = std::string{};
      encoded.reserve(arr.size() * 4 + 2);
      encoded.push_back('a');
      for (auto const& child : arr) {
        encoded.push_back('|');
        auto res = add_value_into(child, encoded, true, depth + 1);
        if (!res) {
          return res;
        }
      }
      append_value_key_owned(out, std::move(encoded));
      return {};
    }

    if (value.is_boolean()) {
      append_value_key(out, value.get<bool>() ? "b|T" : "b|F");
      return {};
    }

    if (value.is_number()) {
      auto const num = value.get<double>();
      if (!std::isfinite(num)) {
        return err("Non-finite numbers are not supported in JSON");
      }
      if (num == 0.0) {
        append_value_key(out, "n|0");
        return {};
      }
      if (num >= -kMaxSafeDoubleInteger && num <= kMaxSafeDoubleInteger) {
        auto const negative = num < 0.0;
        auto const abs_val = negative ? -num : num;
        auto const int_val = static_cast<uint64_t>(abs_val);
        if (static_cast<double>(int_val) == abs_val) {
          auto buf = std::array<char, 24>{};
          auto const len = format_safe_integer_encoded(int_val, negative, buf.data());
          append_value_key(out, std::string_view{buf.data(), len});
          return {};
        }
      }
      auto encoded_number = encode_number(num);
      if (!encoded_number) {
        return std::unexpected(std::move(encoded_number).error());
      }
      append_value_key_owned(out, std::move(*encoded_number));
      return {};
    }

    if (value.is_string()) {
      auto const& string_value = value.get<std::string>();
      if (!marker_prefix.empty() && string_value.size() > marker_prefix.size() &&
          string_value.compare(0, marker_prefix.size(), marker_prefix) == 0) {
        append_value_key(out, std::string_view{string_value}.substr(marker_prefix.size()));
        return {};
      }
      append_value_key(out, encode_string_view(string_value));
      return {};
    }

    return err("Unsupported JSON value");
  }

  /**
   * @brief 値を圧縮してキー文字列として返す
   * @param value 圧縮対象の値
   * @param array_element 配列要素として null を "null" 扱いするか
   * @param depth 現在の入れ子の深さ
   * @return 圧縮後のキー、またはエラー
   */
  auto add_value(glz::generic const& value, bool const array_element = false, size_t const depth = 0) -> result<std::string> {
    auto out = std::string{};
    auto res = add_value_into(value, out, array_element, depth);
    if (!res) {
      return std::unexpected(std::move(res).error());
    }
    return out;
  }
};

/**
 * @brief 圧縮結果の値テーブルとルートキーを JSON 配列へシリアライズする
 * @param values 値テーブル
 * @param root_key ルートキー
 * @return 圧縮 JSON 文字列、またはエラー
 * @note 3 箇所で重複していた圧縮結果のシリアライズを集約
 */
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
