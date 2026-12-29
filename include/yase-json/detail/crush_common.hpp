#pragma once

#include <algorithm>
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

/// @brief JSONCrush の辞書区切りに使う U+0001
inline constexpr auto JSON_CRUSH_DELIMITER = char16_t{u'\x0001'};
/// @brief uncrush の展開結果サイズ上限
inline constexpr auto kMaxUncrushSize = size_t{64 * 1024 * 1024};
/// @brief uncrush の総処理量上限（32bit 環境では size_t 上限まで）
inline constexpr auto kMaxUncrushWork = [] {
  if constexpr (sizeof(size_t) >= 8) {
    return size_t{8} * 1024 * 1024 * 1024;
  } else {
    return std::numeric_limits<size_t>::max();
  }
}();
/// @brief crush の入力サイズ上限（候補構築のメモリ増幅に合わせた専用上限）
inline constexpr auto kMaxCrushInputSize = size_t{1024 * 1024};
/// @brief consteval の compress / decompress / uncrush 出力バッファ上限
inline constexpr auto kMaxConstevalOutputSize = size_t{64 * 1024};
/// @brief consteval uncrush の総処理量上限
inline constexpr auto kMaxConstevalUncrushWork = kMaxConstevalOutputSize * 1024;
/// @brief UTF-16/UTF-8 変換の初期 reserve 上限
inline constexpr auto kMaxConversionReserve = size_t{64 * 1024};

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
inline constexpr auto utf8_to_utf16 = [](std::string_view const input,
                                        size_t const max_units = std::numeric_limits<size_t>::max(),
                                        bool* const size_exceeded = nullptr)
  -> result<std::u16string> {
  auto output = std::u16string{};
  auto const reserve_size = input.size() < max_units ? input.size() : max_units;
  output.reserve(reserve_size < kMaxConversionReserve ? reserve_size : kMaxConversionReserve);
  size_t index = 0;
  while (index < input.size()) {
    auto code_point = decode_utf8_code_point(input, index);
    if (!code_point) return std::unexpected(std::move(code_point).error());
    auto const units = *code_point > 0xFFFF ? size_t{2} : size_t{1};
    if (units > max_units - output.size()) {
      if (size_exceeded != nullptr) {
        *size_exceeded = true;
      }
      return err("UTF-16 output size limit exceeded");
    }
    append_utf16(output, *code_point);
  }
  return output;
};

/// @brief UTF-16 文字列を UTF-8 へ変換する
inline constexpr auto utf16_to_utf8 = [](std::u16string_view const input,
                                         size_t const max_bytes = std::numeric_limits<size_t>::max(),
                                         bool* const size_exceeded = nullptr)
  -> result<std::string> {
  auto output = std::string{};
  auto const reserve_size = input.size() < max_bytes ? input.size() : max_bytes;
  output.reserve(reserve_size < kMaxConversionReserve ? reserve_size : kMaxConversionReserve);
  for (size_t i = 0; i < input.size();) {
    auto const v = input[i];
    char32_t code_point = v;
    if (is_high_surrogate(v)) {
      if (i + 1 >= input.size() || !is_low_surrogate(input[i + 1])) return err("Invalid UTF-16");
      code_point = 0x10000 + ((static_cast<char32_t>(v - 0xD800) << 10) | (input[i + 1] - 0xDC00));
      i += 2;
    } else if (is_low_surrogate(v)) {
      return err("Invalid UTF-16");
    } else {
      ++i;
    }
    auto const length = static_cast<size_t>(utf8_length(code_point));
    if (length > max_bytes - output.size()) {
      if (size_exceeded != nullptr) {
        *size_exceeded = true;
      }
      return err("UTF-8 output size limit exceeded");
    }
    append_utf8(output, code_point);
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

/// @brief reverse 方向の json_crush_swap を上限付きで実行する
inline constexpr auto json_crush_swap_reverse_limited = [](std::u16string input,
                                                           size_t const max_size) -> result<std::u16string> {
  auto output = std::u16string{};
  output.reserve(input.size() < max_size ? input.size() : max_size);
  auto append_raw = [&](char16_t const c) -> bool {
    if (output.size() >= max_size) return false;
    output.push_back(c);
    return true;
  };
  auto emit_final = [&](char16_t const c) -> bool {
    if (c == u'"') return append_raw(u'\'');
    if (c == u'\'') return append_raw(u'"');
    return append_raw(c);
  };
  auto pending_quote = false;
  auto feed = [&](char16_t const c) -> bool {
    while (true) {
      if (pending_quote) {
        if (c == u':') {
          pending_quote = false;
          return emit_final(u'!');
        }
        pending_quote = false;
        if (!emit_final(u'\'')) return false;
        continue;
      }
      if (c == u'\'') {
        pending_quote = true;
        return true;
      }
      if (c == u'!') {
        return emit_final(u'\'') && emit_final(u':');
      }
      return emit_final(c);
    }
  };
  auto map_brace = [](char16_t const c) -> char16_t {
    if (c == u'{') return u'(';
    if (c == u'(') return u'{';
    if (c == u'}') return u')';
    if (c == u')') return u'}';
    return c;
  };
  auto ok = true;
  for (size_t pos = 0; pos < input.size() && ok;) {
    if (pos + 1 < input.size() && input[pos] == u',' && input[pos + 1] == u'\'') {
      ok = feed(u'~');
      pos += 2;
    } else if (input[pos] == u'~') {
      ok = feed(u',') && feed(u'\'');
      ++pos;
    } else {
      ok = feed(map_brace(input[pos]));
      ++pos;
    }
  }
  if (ok && pending_quote) ok = emit_final(u'\'');
  if (!ok) return err("Swap output size limit exceeded");
  return output;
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

/// @brief uncrush の辞書トークン数上限
inline constexpr auto kMaxUncrushSplitTokens = replacement_characters_utf16.size();

inline constexpr auto uncrush_with_limit(std::string_view const input, size_t const max_size,
                                         size_t const max_work = kMaxUncrushWork) -> result<std::string> {
  auto const max_intermediate_size = max_size <= std::numeric_limits<size_t>::max() / 2
                                       ? max_size * 2
                                       : std::numeric_limits<size_t>::max();
  auto const overhead = kMaxUncrushSplitTokens + 2;
  auto const max_input_units = max_intermediate_size <= std::numeric_limits<size_t>::max() - overhead
                                 ? max_intermediate_size + overhead
                                 : std::numeric_limits<size_t>::max();
  auto const input_bytes_overhead = kMaxUncrushSplitTokens * 4 + 2;
  auto const max_input_bytes = max_intermediate_size <= std::numeric_limits<size_t>::max() - input_bytes_overhead
                                 ? max_intermediate_size + input_bytes_overhead
                                 : std::numeric_limits<size_t>::max();
  if (input.size() > max_input_bytes) {
    return err("Uncrush input size limit exceeded");
  }
  auto input_size_exceeded = false;
  auto string_result = utf8_to_utf16(input, max_input_units, &input_size_exceeded);
  if (!string_result) {
    if (input_size_exceeded) {
      return err("Uncrush input size limit exceeded");
    }
    return std::unexpected(std::move(string_result).error());
  }
  auto string = std::move(*string_result);
  if (string.empty() || string.back() != u'_') {
    return err("Invalid crushed input: missing trailing '_'");
  }
  string.pop_back();

  auto const delimiter_pos = string.find(JSON_CRUSH_DELIMITER);
  if (delimiter_pos != std::u16string::npos &&
      string.find(JSON_CRUSH_DELIMITER, delimiter_pos + 1) != std::u16string::npos) {
    return err("Invalid crushed input: multiple delimiters");
  }

  auto split = std::u16string{};
  auto uncrushed = std::u16string{};
  if (delimiter_pos == std::u16string::npos) {
    uncrushed = std::move(string);
  } else {
    split.assign(string.begin() + static_cast<std::ptrdiff_t>(delimiter_pos + 1), string.end());
    uncrushed = std::move(string);
    uncrushed.resize(delimiter_pos);
  }
  if (split.size() > kMaxUncrushSplitTokens) {
    return err("Invalid crushed input: too many replacement tokens");
  }
  if (uncrushed.size() > max_intermediate_size) {
    return err("Uncrush output size limit exceeded");
  }

  auto work = size_t{0};
  if (delimiter_pos != std::u16string::npos) {
    for (auto const replacement : split) {
      if (uncrushed.size() > (max_work - work) / 2) {
        return err("Uncrush work limit exceeded");
      }
      work += uncrushed.size() * 2;
      auto const last = uncrushed.rfind(replacement);
      if (last == std::u16string::npos) {
        return err("Invalid crushed input: replacement token not found");
      }

      auto const original = std::u16string_view{uncrushed}.substr(last + 1);
      auto const prefix = std::u16string_view{uncrushed}.substr(0, last);
      auto count = size_t{0};
      for (auto pos = prefix.find(replacement); pos != std::u16string_view::npos;
           pos = prefix.find(replacement, pos + 1)) {
        ++count;
      }

      if (prefix.size() > max_intermediate_size ||
          (original.size() > 1 &&
           count > (max_intermediate_size - prefix.size()) / (original.size() - 1))) {
        return err("Uncrush output size limit exceeded");
      }
      auto const new_size = original.empty()
                              ? prefix.size() - count
                              : prefix.size() + count * (original.size() - 1);
      if (new_size > max_work - work) {
        return err("Uncrush work limit exceeded");
      }
      work += new_size;

      auto rebuilt = std::u16string{};
      rebuilt.reserve(new_size);
      auto pos = size_t{0};
      for (size_t i = 0; i < count; ++i) {
        auto const found = uncrushed.find(replacement, pos);
        rebuilt.append(uncrushed, pos, found - pos);
        if (!original.empty()) {
          rebuilt.append(original.data(), original.size());
        }
        pos = found + 1;
      }
      rebuilt.append(uncrushed, pos, last - pos);
      uncrushed = std::move(rebuilt);
    }
  }

  auto swapped = json_crush_swap_reverse_limited(std::move(uncrushed), max_size);
  if (!swapped) {
    return err("Uncrush output size limit exceeded");
  }
  auto output_size_exceeded = false;
  auto converted = utf16_to_utf8(*swapped, max_size, &output_size_exceeded);
  if (!converted) {
    if (output_size_exceeded) {
      return err("Uncrush output size limit exceeded");
    }
    return std::unexpected(std::move(converted).error());
  }
  return std::move(*converted);
}

} // namespace yase_json::detail
