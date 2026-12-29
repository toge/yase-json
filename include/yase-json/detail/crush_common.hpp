#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "yase-json/detail/error.hpp"

namespace yase_json::detail {

/// @brief JSONCrush の辞書区切りに使う U+0001
inline constexpr auto JSON_CRUSH_DELIMITER = char16_t{u'\x0001'};
/// @brief uncrush の展開結果サイズ上限
inline constexpr auto kMaxUncrushSize = size_t{64 * 1024 * 1024};
/// @brief crush の入力サイズ上限（候補構築のメモリ増幅に合わせた専用上限）
inline constexpr auto kMaxCrushInputSize = size_t{1024 * 1024};
/// @brief consteval の compress / decompress / uncrush 出力バッファ上限
inline constexpr auto kMaxConstevalOutputSize = size_t{64 * 1024};

/// @brief consteval の単一評価結果を格納する共通バッファ
struct ConstevalOutputBuffer {
  std::array<char, kMaxConstevalOutputSize> data{};
  size_t length = 0;
};

/// @brief JSONCrush の予約区切り文字 U+0001 が入力に含まれるか判定する
inline constexpr auto contains_crush_delimiter(std::string_view const input) noexcept -> bool {
  return input.find('\x01') != std::string_view::npos;
}

/// @brief JSONCrush の圧縮結果
struct JSCrushResult {
  std::u16string crushed;
  std::u16string split;
};

/// @brief 圧縮候補の部分文字列と出現情報
struct OrderedCandidate {
  std::u16string value;
  int64_t count = 0;
  int64_t encoded_length = 0;
};

/**
 * @brief string_view から basic_string へコピーする
 * @note libstdc++ の string_view コンストラクタは constexpr 評価で Clang から使えないため、
 * イテレータ範囲コンストラクタを使う
 */
template <typename CharT>
constexpr auto to_basic_string(std::basic_string_view<CharT> const input) -> std::basic_string<CharT> {
  return std::basic_string<CharT>{input.begin(), input.end()};
}

/// @brief UTF-16 上位サロゲート判定
inline constexpr auto is_high_surrogate = [](char16_t const value) noexcept {
  return value >= 0xD800 && value <= 0xDBFF;
};

/// @brief UTF-16 下位サロゲート判定
inline constexpr auto is_low_surrogate = [](char16_t const value) noexcept {
  return value >= 0xDC00 && value <= 0xDFFF;
};

/// @brief URI エンコードで展開されない文字か判定
inline constexpr auto is_uri_unescaped = [](char32_t const value) noexcept {
  return (value >= U'0' && value <= U'9') ||
         (value >= U'A' && value <= U'Z') ||
         (value >= U'a' && value <= U'z') ||
         value == U'-' || value == U'_' || value == U'.' || value == U'!' ||
         value == U'~' || value == U'*' || value == U'\'' || value == U'(' ||
         value == U')';
};

/// @brief コードポイントの UTF-8 バイト長を返す
inline constexpr auto utf8_length = [](char32_t const value) noexcept -> int64_t {
  if (value <= 0x7F) return 1;
  if (value <= 0x7FF) return 2;
  if (value <= 0xFFFF) return 3;
  return 4;
};

/// @brief code point を UTF-16 文字列へ追記する
inline constexpr auto append_utf16 = [](std::u16string& output, char32_t const value) {
  if (value <= 0xFFFF) {
    output.push_back(static_cast<char16_t>(value));
  } else {
    auto const shifted = value - 0x10000;
    output.push_back(static_cast<char16_t>(0xD800 + (shifted >> 10)));
    output.push_back(static_cast<char16_t>(0xDC00 + (shifted & 0x3FF)));
  }
};

/// @brief code point を UTF-8 文字列へ追記する
inline constexpr auto append_utf8 = [](std::string& output, char32_t const value) {
  if (value <= 0x7F) {
    output.push_back(static_cast<char>(value));
  } else if (value <= 0x7FF) {
    output.push_back(static_cast<char>(0xC0 | (value >> 6)));
    output.push_back(static_cast<char>(0x80 | (value & 0x3F)));
  } else if (value <= 0xFFFF) {
    output.push_back(static_cast<char>(0xE0 | (value >> 12)));
    output.push_back(static_cast<char>(0x80 | ((value >> 6) & 0x3F)));
    output.push_back(static_cast<char>(0x80 | (value & 0x3F)));
  } else {
    output.push_back(static_cast<char>(0xF0 | (value >> 18)));
    output.push_back(static_cast<char>(0x80 | ((value >> 12) & 0x3F)));
    output.push_back(static_cast<char>(0x80 | ((value >> 6) & 0x3F)));
    output.push_back(static_cast<char>(0x80 | (value & 0x3F)));
  }
};

/// @brief UTF-8 からコードポイントを 1 つデコードする（厳密検証あり）
inline constexpr auto decode_utf8_code_point = [](std::string_view const input, size_t& index) -> result<char32_t> {
  auto const lead = static_cast<unsigned char>(input[index]);
  if (lead <= 0x7F) {
    ++index;
    return static_cast<char32_t>(lead);
  }
  auto read_continuation = [&](size_t const offset) -> result<unsigned char> {
    if (index + offset >= input.size()) return err("Invalid UTF-8");
    auto const byte = static_cast<unsigned char>(input[index + offset]);
    if ((byte & 0xC0) != 0x80) return err("Invalid UTF-8");
    return byte;
  };
  if ((lead & 0xE0) == 0xC0) {
    auto b1 = read_continuation(1);
    if (!b1) return std::unexpected(std::move(b1).error());
    auto const v = static_cast<char32_t>(((lead & 0x1F) << 6) | (*b1 & 0x3F));
    if (v < 0x80) return err("Invalid UTF-8");
    index += 2;
    return v;
  }
  if ((lead & 0xF0) == 0xE0) {
    auto b1 = read_continuation(1);
    if (!b1) return std::unexpected(std::move(b1).error());
    auto b2 = read_continuation(2);
    if (!b2) return std::unexpected(std::move(b2).error());
    auto const v = static_cast<char32_t>(((lead & 0x0F) << 12) | ((*b1 & 0x3F) << 6) | (*b2 & 0x3F));
    if (v < 0x800 || (v >= 0xD800 && v <= 0xDFFF)) return err("Invalid UTF-8");
    index += 3;
    return v;
  }
  if ((lead & 0xF8) == 0xF0) {
    auto b1 = read_continuation(1);
    if (!b1) return std::unexpected(std::move(b1).error());
    auto b2 = read_continuation(2);
    if (!b2) return std::unexpected(std::move(b2).error());
    auto b3 = read_continuation(3);
    if (!b3) return std::unexpected(std::move(b3).error());
    auto const v = static_cast<char32_t>(((lead & 0x07) << 18) | ((*b1 & 0x3F) << 12) | ((*b2 & 0x3F) << 6) | (*b3 & 0x3F));
    if (v < 0x10000 || v > 0x10FFFF) return err("Invalid UTF-8");
    index += 4;
    return v;
  }
  return err("Invalid UTF-8");
};

/// @brief UTF-8 文字列を UTF-16 へ変換する
inline constexpr auto utf8_to_utf16 = [](std::string_view const input) -> result<std::u16string> {
  auto output = std::u16string{};
  output.reserve(input.size());
  size_t index = 0;
  while (index < input.size()) {
    auto code_point = decode_utf8_code_point(input, index);
    if (!code_point) return std::unexpected(std::move(code_point).error());
    append_utf16(output, *code_point);
  }
  return output;
};

/// @brief UTF-16 文字列を UTF-8 へ変換する
inline constexpr auto utf16_to_utf8 = [](std::u16string_view const input) -> result<std::string> {
  auto output = std::string{};
  output.reserve(input.size());
  for (size_t i = 0; i < input.size(); ++i) {
    auto const v = input[i];
    if (is_high_surrogate(v)) {
      if (i + 1 >= input.size() || !is_low_surrogate(input[i + 1])) return err("Invalid UTF-16");
      append_utf8(output, 0x10000 + ((static_cast<char32_t>(v - 0xD800) << 10) | (input[i + 1] - 0xDC00)));
      ++i;
    } else if (is_low_surrogate(v)) {
      return err("Invalid UTF-16");
    } else {
      append_utf8(output, static_cast<char32_t>(v));
    }
  }
  return output;
};

/// @brief URI エンコード後の長さを算出する
inline constexpr auto encoded_uri_length = [](std::u16string_view const input) noexcept -> int64_t {
  int64_t length = 0;
  for (size_t i = 0; i < input.size(); ++i) {
    char32_t cp = input[i];
    if (i + 1 < input.size() && is_high_surrogate(input[i]) && is_low_surrogate(input[i + 1])) {
      cp = 0x10000 + ((static_cast<char32_t>(input[i] - 0xD800) << 10) | (input[i + 1] - 0xDC00));
      ++i;
    }
    if (is_uri_unescaped(cp)) ++length;
    else length += 3 * utf8_length(cp);
  }
  return length;
};

/// @brief 先頭または末尾が孤立サロゲートか判定する
inline constexpr auto has_unmatched_surrogate = [](std::u16string_view const input) noexcept {
  if (input.empty()) return false;
  return is_low_surrogate(input.front()) || is_high_surrogate(input.back());
};

/**
 * @brief 部分文字列をすべて置換する
 * @param input 対象文字列
 * @param target 置換対象
 * @param replacement 置換後文字列
 * @return 置換結果
 */
template <typename CharT>
constexpr auto replace_all(std::basic_string_view<CharT> const input,
                           std::basic_string_view<CharT> const target,
                           std::basic_string_view<CharT> const replacement)
  -> std::basic_string<CharT> {
  if (target.empty()) return to_basic_string(input);
  std::basic_string<CharT> output;
  output.reserve(input.size());
  size_t pos = 0;
  while (true) {
    auto const found = input.find(target, pos);
    if (found == std::basic_string_view<CharT>::npos) {
      output.append(input.substr(pos));
      break;
    }
    output.append(input.substr(pos, found - pos));
    output.append(replacement);
    pos = found + target.size();
  }
  return output;
}

/**
 * @brief 部分文字列をすべて 1 文字へ置換する
 * @param input 対象文字列
 * @param target 置換対象
 * @param replacement 置換後文字
 * @return 置換結果
 */
template <typename CharT>
constexpr auto replace_all_with_char(std::basic_string_view<CharT> const input,
                                     std::basic_string_view<CharT> const target,
                                     CharT const replacement)
  -> std::basic_string<CharT> {
  return replace_all(input, target, std::basic_string_view<CharT>{&replacement, 1});
}

/**
 * @brief 2 つの文字列を相互置換する
 * @param input 対象文字列
 * @param left 置換対象その 1
 * @param right 置換対象その 2
 * @return 相互置換結果
 */
template <typename CharT>
constexpr auto swap_internal(std::basic_string_view<CharT> const input,
                             std::basic_string_view<CharT> const left,
                             std::basic_string_view<CharT> const right)
  -> std::basic_string<CharT> {
  std::basic_string<CharT> output;
  output.reserve(input.size());
  size_t pos = 0;
  while (pos < input.size()) {
    if (pos + left.size() <= input.size() && input.substr(pos, left.size()) == left) {
      output.append(right);
      pos += left.size();
    } else if (pos + right.size() <= input.size() && input.substr(pos, right.size()) == right) {
      output.append(left);
      pos += right.size();
    } else {
      output.push_back(input[pos++]);
    }
  }
  return output;
}

/// @brief JSON 構造文字と短縮記号を相互置換する
inline constexpr auto json_crush_swap = [](std::u16string_view const input, bool const forward = true) {
  auto string = to_basic_string(input);
  auto const groups = std::array{
    std::pair{std::u16string_view{u"\""}, std::u16string_view{u"'"}},
    std::pair{std::u16string_view{u"':"}, std::u16string_view{u"!"}},
    std::pair{std::u16string_view{u",'"}, std::u16string_view{u"~"}},
    std::pair{std::u16string_view{u"}"}, std::u16string_view{u")"}},
    std::pair{std::u16string_view{u"{"}, std::u16string_view{u"("}},
  };
  if (forward) {
    for (auto const& [l, r] : groups) string = swap_internal(std::u16string_view{string}, l, r);
  } else {
    for (int i = 4; i >= 0; --i) string = swap_internal(std::u16string_view{string}, groups[i].first, groups[i].second);
  }
  return string;
};

/// @brief 文字列の部分文字列ハッシュ計算器
class RollingHash {
public:
  explicit constexpr RollingHash(std::u16string_view const input) {
    prefix_.resize(input.size() + 1);
    powers_.resize(input.size() + 1);
    prefix_[0] = 0;
    powers_[0] = 1;
    for (size_t i = 0; i < input.size(); ++i) {
      prefix_[i + 1] = prefix_[i] * kBase + code_unit(input[i]);
      powers_[i + 1] = powers_[i] * kBase;
    }
  }
  [[nodiscard]] constexpr auto slice(size_t const pos, size_t const length) const noexcept -> uint64_t {
    return prefix_[pos + length] - prefix_[pos] * powers_[length];
  }
  static constexpr auto hash(std::u16string_view const input) noexcept -> uint64_t {
    uint64_t v = 0;
    for (auto const ch : input) v = v * kBase + code_unit(ch);
    return v;
  }
private:
  static constexpr auto code_unit(char16_t const v) noexcept -> uint64_t {
    return static_cast<uint64_t>(v) + 1;
  }
  static constexpr auto kBase = uint64_t{11400714819323198485ull};
  std::vector<uint64_t> prefix_;
  std::vector<uint64_t> powers_;
};

/// @brief 重ならない出現回数を貪欲に数える
inline constexpr auto greedy_non_overlapping_count = [](std::vector<size_t> const& positions, size_t const length) noexcept {
  int64_t count = 0;
  size_t next_allowed = 0;
  bool first = true;
  for (auto const pos : positions) {
    if (first || pos >= next_allowed) {
      ++count;
      next_allowed = pos + length;
      first = false;
    }
  }
  return count;
};

/// @brief JSONCrush の置換文字候補テーブル（URI 安全文字を優先）
inline constexpr auto replacement_characters_utf16 = [] {
  std::array<char16_t, 222> chars{};
  size_t idx = 0;
  auto const is_loop1 = [](int i) {
    if (i <= 0) return false;
    std::u16string_view const unescaped = u"-_.!~*'()";
    return (i >= 48 && i <= 57) || (i >= 65 && i <= 90) || (i >= 97 && i <= 122) ||
           unescaped.find(static_cast<char16_t>(i)) != std::u16string_view::npos;
  };
  for (int i = 254; i >= 32; --i) {
    if (i != 92 && !is_loop1(i)) {
      chars[idx++] = static_cast<char16_t>(i);
    }
  }
  for (int i = 126; i > 0; --i) {
    if (is_loop1(i)) {
      chars[idx++] = static_cast<char16_t>(i);
    }
  }
  return chars;
}();

} // namespace yase_json::detail
