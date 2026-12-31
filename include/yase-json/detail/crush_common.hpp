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
  uint64_t hash = 0;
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
  if (!forward) {
    auto string = to_basic_string(input);
    auto const groups = std::array{
      std::pair{std::u16string_view{u"\""}, std::u16string_view{u"'"}},
      std::pair{std::u16string_view{u"':"}, std::u16string_view{u"!"}},
      std::pair{std::u16string_view{u",'"}, std::u16string_view{u"~"}},
      std::pair{std::u16string_view{u"}"}, std::u16string_view{u")"}},
      std::pair{std::u16string_view{u"{"}, std::u16string_view{u"("}},
    };
    for (int i = 4; i >= 0; --i) {
      string = swap_internal(std::u16string_view{string}, groups[i].first, groups[i].second);
    }
    return string;
  }

  // forward 方向の 5 組の相互置換を 1 パスへ融合して走査・確保回数を削減する
  auto output = std::u16string{};
  output.reserve(input.size());
  auto emit_final = [&](char16_t const c) {
    if (c == u'}') {
      output.push_back(u')');
    } else if (c == u')') {
      output.push_back(u'}');
    } else if (c == u'{') {
      output.push_back(u'(');
    } else if (c == u'(') {
      output.push_back(u'{');
    } else {
      output.push_back(c);
    }
  };
  auto pending_comma = false;
  auto feed_stage3 = [&](char16_t const c) {
    while (true) {
      if (pending_comma) {
        if (c == u'\'') {
          pending_comma = false;
          emit_final(u'~');
          return;
        }
        pending_comma = false;
        emit_final(u',');
        continue;
      }
      if (c == u',') {
        pending_comma = true;
        return;
      }
      if (c == u'~') {
        emit_final(u',');
        emit_final(u'\'');
        return;
      }
      emit_final(c);
      return;
    }
  };
  auto pending_quote = false;
  auto feed_stage2 = [&](char16_t const c) {
    while (true) {
      if (pending_quote) {
        if (c == u':') {
          pending_quote = false;
          feed_stage3(u'!');
          return;
        }
        pending_quote = false;
        feed_stage3(u'\'');
        continue;
      }
      if (c == u'\'') {
        pending_quote = true;
        return;
      }
      if (c == u'!') {
        feed_stage3(u'\'');
        feed_stage3(u':');
        return;
      }
      feed_stage3(c);
      return;
    }
  };
  for (auto const raw : input) {
    auto const c = raw == u'"' ? u'\'' : (raw == u'\'' ? u'"' : raw);
    feed_stage2(c);
  }
  if (pending_quote) {
    feed_stage3(u'\'');
  }
  if (pending_comma) {
    emit_final(u',');
  }
  return output;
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
  /// @brief 空のハッシュ計算器を生成する
  constexpr RollingHash() noexcept = default;

  /**
   * @brief 対象文字列のローリングハッシュ表を構築する
   * @param input 対象の UTF-16 文字列
   */
  explicit constexpr RollingHash(std::u16string_view const input) { reset(input); }

  /**
   * @brief 対象文字列のローリングハッシュ表を再構築する
   * @param input 対象の UTF-16 文字列
   */
  constexpr auto reset(std::u16string_view const input) -> void {
    auto const needed = input.size() + 1;
    if (powers_.size() < needed) {
      auto const old_size = powers_.size();
      powers_.resize(needed);
      if (old_size == 0) {
        powers_[0] = 1;
        for (size_t i = 1; i < needed; ++i) {
          powers_[i] = powers_[i - 1] * kBase;
        }
      } else {
        for (size_t i = old_size; i < needed; ++i) {
          powers_[i] = powers_[i - 1] * kBase;
        }
      }
    }
    prefix_.resize(needed);
    prefix_[0] = 0;
    for (size_t i = 0; i < input.size(); ++i) {
      prefix_[i + 1] = prefix_[i] * kBase + code_unit(input[i]);
    }
  }
  /**
   * @brief 指定位置・長さの部分文字列のハッシュ値を返す
   * @param pos 開始位置
   * @param length 部分文字列の長さ
   * @return ハッシュ値
   */
  [[nodiscard]] constexpr auto slice(size_t const pos, size_t const length) const noexcept -> uint64_t {
    return prefix_[pos + length] - prefix_[pos] * powers_[length];
  }
  /**
   * @brief 文字列全体のハッシュ値を計算する
   * @param input 対象の UTF-16 文字列
   * @return ハッシュ値
   */
  static constexpr auto hash(std::u16string_view const input) noexcept -> uint64_t {
    uint64_t v = 0;
    for (auto const ch : input) v = v * kBase + code_unit(ch);
    return v;
  }
private:
  /**
   * @brief 1 文字をハッシュ計算用の数値へ変換する
   * @param v 対象文字
   * @return 0 を避けた数値
   */
  static constexpr auto code_unit(char16_t const v) noexcept -> uint64_t {
    return static_cast<uint64_t>(v) + 1;
  }
  /// @brief ローリングハッシュの乗数（黄金比由来の奇数定数）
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

/**
 * @brief 出力サイズ・処理量の上限付きで JSONCrush 文字列を復元する
 * @param input crush 済み文字列
 * @param max_size 展開結果の最大バイト数
 * @param max_work 展開処理の総処理量上限
 * @return 復元結果、またはエラー
 */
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
    auto scratch = std::u16string{};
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

      scratch.clear();
      scratch.reserve(new_size);
      auto pos = size_t{0};
      for (size_t i = 0; i < count; ++i) {
        auto const found = uncrushed.find(replacement, pos);
        scratch.append(uncrushed, pos, found - pos);
        if (!original.empty()) {
          scratch.append(original.data(), original.size());
        }
        pos = found + 1;
      }
      scratch.append(uncrushed, pos, last - pos);
      std::swap(uncrushed, scratch);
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

/// @brief 候補文字列の重複判定用 constexpr オープンアドレス法ハッシュ集合
class CandidateIndexSet {
public:
  /// @brief オープンアドレス法の 1 スロット
  struct Slot {
    /// @brief 登録キーのハッシュ値
    uint64_t hash = 0;
    /// @brief 候補プール内のインデックス
    size_t index = 0;
    /// @brief スロットが有効な世代番号
    uint32_t gen = 0;
  };

  /// @brief 空の集合を生成する
  constexpr CandidateIndexSet() noexcept = default;

  /**
   * @brief 想定要素数に合わせた容量で集合を初期化する
   * @param expected_count 登録見込みの要素数
   */
  explicit constexpr CandidateIndexSet(size_t const expected_count) { reset(expected_count); }

  /**
   * @brief 既存容量を再利用して集合を論理クリアする
   * @param expected_count 登録見込みの要素数
   */
  constexpr auto reset(size_t const expected_count) -> void {
    auto capacity = size_t{16};
    while (capacity < expected_count * 2) {
      capacity <<= 1;
    }
    if (slots_.size() < capacity) {
      slots_.resize(capacity);
    }
    ++gen_;
    if (gen_ == 0) {
      for (auto& slot : slots_) {
        slot.gen = 0;
      }
      gen_ = 1;
    }
    count_ = 0;
  }

  /// @brief 未登録なら index を登録して true、既存なら false を返す
  [[nodiscard]] constexpr auto try_insert(std::u16string_view const key, uint64_t const h,
                                          std::vector<OrderedCandidate> const& pool,
                                          size_t const index) -> bool {
    if ((count_ + 1) * 2 > slots_.size()) {
      rehash(slots_.empty() ? 16 : slots_.size() * 2);
    }
    auto const mask = slots_.size() - 1;
    auto pos = static_cast<size_t>(h) & mask;
    while (slots_[pos].gen == gen_) {
      if (slots_[pos].hash == h && pool[slots_[pos].index].value == key) {
        return false;
      }
      pos = (pos + 1) & mask;
    }
    slots_[pos] = {h, index, gen_};
    ++count_;
    return true;
  }

private:
  /**
   * @brief スロット表を指定サイズへ再構築する
   * @param new_size 新しいスロット数（2 の累乗）
   */
  constexpr auto rehash(size_t const new_size) -> void {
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

  std::vector<Slot> slots_;
  uint32_t gen_ = 1;
  size_t count_ = 0;
};

/**
 * @brief 圧縮候補を列挙する（長さ別の段階的枝刈り＋シングルトン早期スキップ）
 * @param string 対象文字列（UTF-16）
 * @param max_len 候補とする部分文字列の最大長（排他）
 * @return 初出位置・長さ順に並んだ候補一覧
 */
[[nodiscard]] constexpr auto build_initial_candidates(std::u16string_view const string,
                                                      int64_t const max_len) -> std::vector<OrderedCandidate> {
  auto candidates = std::vector<OrderedCandidate>{};
  auto const size = string.size();
  if (size < 2 || max_len <= 2) {
    return candidates;
  }

  /// @brief ハッシュグルーピング用のオープンアドレススロット
  struct GroupSlot {
    uint64_t hash = 0;
    uint32_t gen = 0;
    uint32_t group_idx = 0;
  };
  /// @brief 同一部分文字列の出現位置を連結リストで保持するグループ
  struct Group {
    size_t first_pos = 0;
    size_t head = 0;
    size_t tail = 0;
    size_t count = 0;
    uint64_t hash = 0;
  };
  /// @brief 列挙した候補のメタデータ（文字列構築は最後にまとめて行う）
  struct FoundMeta {
    size_t first_pos = 0;
    size_t len = 0;
    uint64_t hash = 0;
    int64_t count = 0;
    int64_t encoded_length = 0;
  };

  auto hasher = RollingHash{string};
  auto const max_length = static_cast<size_t>(max_len);

  // 先頭が下位サロゲートの位置はどの長さでも孤立サロゲートになるため最初から除外
  auto active_positions = std::vector<size_t>{};
  active_positions.reserve(size - 1);
  for (size_t i = 0; i + 2 <= size; ++i) {
    if (!is_low_surrogate(string[i])) {
      active_positions.push_back(i);
    }
  }

  auto table_capacity = size_t{16};
  while (table_capacity < active_positions.size() * 2) {
    table_capacity <<= 1;
  }
  auto group_slots = std::vector<GroupSlot>(table_capacity);
  auto table_gen = uint32_t{0};
  auto groups = std::vector<Group>{};
  groups.reserve(active_positions.size());
  auto const kNone = std::numeric_limits<size_t>::max();
  auto next_in_group = std::vector<size_t>(size, kNone);
  auto active_mark = std::vector<uint32_t>(size, 0);
  auto mark_gen = uint32_t{0};
  auto next_active = std::vector<size_t>{};
  auto found = std::vector<FoundMeta>{};

  for (size_t len = 2; len < max_length && len <= size; ++len) {
    if (active_positions.size() < 2) {
      break;
    }

    ++table_gen;
    if (table_gen == 0) {
      for (auto& slot : group_slots) {
        slot.gen = 0;
      }
      table_gen = 1;
    }
    groups.clear();
    auto const table_mask = group_slots.size() - 1;
    auto valid_count = size_t{0};

    for (auto const pos : active_positions) {
      if (pos + len > size) {
        continue;
      }
      ++valid_count;
      auto const h = hasher.slice(pos, len);
      auto slot_pos = static_cast<size_t>(h) & table_mask;
      auto matched = false;
      while (group_slots[slot_pos].gen == table_gen) {
        auto const gi = static_cast<size_t>(group_slots[slot_pos].group_idx);
        if (group_slots[slot_pos].hash == h &&
            string.substr(groups[gi].first_pos, len) == string.substr(pos, len)) {
          next_in_group[groups[gi].tail] = pos;
          next_in_group[pos] = kNone;
          groups[gi].tail = pos;
          ++groups[gi].count;
          matched = true;
          break;
        }
        slot_pos = (slot_pos + 1) & table_mask;
      }
      if (!matched) {
        auto const gi = static_cast<uint32_t>(groups.size());
        groups.push_back({pos, pos, pos, 1, h});
        next_in_group[pos] = kNone;
        group_slots[slot_pos] = {h, table_gen, gi};
      }
    }
    if (valid_count < 2) {
      break;
    }

    auto const can_extend = (len + 1 < max_length) && (len + 1 <= size);
    if (can_extend) {
      ++mark_gen;
      if (mark_gen == 0) {
        for (auto& mark : active_mark) {
          mark = 0;
        }
        mark_gen = 1;
      }
    }

    for (auto const& group : groups) {
      if (group.count <= 1) {
        continue;
      }
      auto count = int64_t{0};
      auto next_allowed = size_t{0};
      auto first = true;
      for (auto pos = group.head; pos != kNone; pos = next_in_group[pos]) {
        if (first || pos >= next_allowed) {
          ++count;
          next_allowed = pos + len;
          first = false;
        }
      }
      if (count <= 1) {
        continue;
      }
      if (can_extend) {
        for (auto pos = group.head; pos != kNone; pos = next_in_group[pos]) {
          if (pos + len + 1 <= size) {
            active_mark[pos] = mark_gen;
          }
        }
      }
      auto const sub = string.substr(group.first_pos, len);
      if (!has_unmatched_surrogate(sub)) {
        found.push_back({group.first_pos, len, group.hash, count, encoded_uri_length(sub)});
      }
    }

    if (can_extend) {
      next_active.clear();
      next_active.reserve(active_positions.size());
      for (auto const pos : active_positions) {
        if (active_mark[pos] == mark_gen) {
          next_active.push_back(pos);
        }
      }
      std::swap(active_positions, next_active);
    }
  }

  if (found.empty()) {
    return candidates;
  }

  // first_pos 昇順・同一位置では len 昇順を保つ安定計数ソート
  auto counts = std::vector<size_t>(size + 1, 0);
  for (auto const& entry : found) {
    ++counts[entry.first_pos + 1];
  }
  for (size_t i = 1; i <= size; ++i) {
    counts[i] += counts[i - 1];
  }
  auto ordered = std::vector<FoundMeta>(found.size());
  for (auto const& entry : found) {
    ordered[counts[entry.first_pos]++] = entry;
  }

  candidates.reserve(ordered.size());
  for (auto const& entry : ordered) {
    auto const sub = string.substr(entry.first_pos, entry.len);
    candidates.push_back(
      {to_basic_string(sub), entry.count, entry.encoded_length, entry.hash});
  }
  return candidates;
}

/// @brief count_candidates() の作業領域（ループ間で再利用する）
struct CountCandidatesWorkspace {
  /// @brief 候補のハッシュと出現回数を保持するスロット
  struct Slot {
    uint64_t hash = 0;
    size_t len = 0;
    size_t cand_idx = 0;
    int64_t count = 0;
    size_t next_allowed = 0;
    uint32_t gen = 0;
  };

  std::vector<Slot> slots{};
  std::vector<std::vector<size_t>> by_len{};
  std::vector<size_t> lengths{};
  RollingHash hasher{};
  uint32_t gen = 0;

  /// @brief 前回使用した長さ別バケットを空にする
  constexpr auto clear_lengths() -> void {
    for (auto const len : lengths) {
      by_len[len].clear();
    }
    lengths.clear();
  }
};

/**
 * @brief 候補の非重複出現回数を再計算し、1 回以下の候補を除去する
 * @param string 現在の文字列
 * @param candidates 更新対象の候補一覧
 * @param workspace ループ間で再利用する作業領域
 */
constexpr auto count_candidates(std::u16string_view const string, std::vector<OrderedCandidate>& candidates,
                                CountCandidatesWorkspace& workspace) -> void {
  if (candidates.empty()) {
    return;
  }

  // 候補数が少ない場合は単純な find ループの方が高速
  if (candidates.size() <= 64 || string.size() < 2) {
    auto write_idx = size_t{0};
    for (size_t read_idx = 0; read_idx < candidates.size(); ++read_idx) {
      auto& c = candidates[read_idx];
      auto count = int64_t{0};
      auto pos = size_t{0};
      auto const pattern = std::u16string_view{c.value};
      auto const step = pattern.size();
      while ((pos = string.find(pattern, pos)) != std::u16string_view::npos) {
        ++count;
        pos += step;
      }
      if (count > 1) {
        c.count = count;
        if (write_idx != read_idx) {
          candidates[write_idx] = std::move(c);
        }
        ++write_idx;
      }
    }
    candidates.resize(write_idx);
    return;
  }

  // 候補数が多い場合は RollingHash + 長さ別バケットで O(L * distinct_lengths + C) へ削減
  auto max_cand_len = size_t{0};
  for (auto const& c : candidates) {
    if (c.value.size() > max_cand_len) {
      max_cand_len = c.value.size();
    }
  }
  auto const scan_max_len = std::min(max_cand_len, string.size());

  workspace.clear_lengths();
  if (workspace.by_len.size() < scan_max_len + 1) {
    workspace.by_len.resize(scan_max_len + 1);
  }
  for (size_t i = 0; i < candidates.size(); ++i) {
    auto& candidate = candidates[i];
    candidate.count = 0;
    auto const len = candidate.value.size();
    if (len < 2 || len > scan_max_len) {
      continue;
    }
    if (workspace.by_len[len].empty()) {
      workspace.lengths.push_back(len);
    }
    workspace.by_len[len].push_back(i);
  }

  auto big_count = size_t{0};
  for (auto const len : workspace.lengths) {
    auto const count = workspace.by_len[len].size();
    if (count > 4) {
      big_count += count;
    }
  }

  auto active_capacity = size_t{0};
  auto mask = size_t{0};
  if (big_count > 0) {
    auto capacity = size_t{16};
    while (capacity < big_count * 2) {
      capacity <<= 1;
    }
    if (workspace.slots.size() < capacity) {
      workspace.slots.resize(capacity);
    }
    ++workspace.gen;
    if (workspace.gen == 0) {
      for (auto& slot : workspace.slots) {
        slot.gen = 0;
      }
      workspace.gen = 1;
    }
    active_capacity = capacity;
    mask = active_capacity - 1;
  }
  auto const mix_key = [](uint64_t const h, size_t const len) noexcept -> size_t {
    return static_cast<size_t>(h ^ (static_cast<uint64_t>(len) * uint64_t{0x9e3779b97f4a7c15ull}));
  };

  for (auto const len : workspace.lengths) {
    auto const& indices = workspace.by_len[len];
    if (indices.size() <= 4) {
      // 少数候補はハッシュテーブルとローリング走査を省き find で直接数える
      for (auto const idx : indices) {
        auto& candidate = candidates[idx];
        auto count = int64_t{0};
        auto pos = size_t{0};
        auto const pattern = std::u16string_view{candidate.value};
        while ((pos = string.find(pattern, pos)) != std::u16string_view::npos) {
          ++count;
          pos += len;
        }
        candidate.count = count;
      }
      continue;
    }
    for (auto const idx : indices) {
      auto const h = candidates[idx].hash;
      auto slot_pos = mix_key(h, len) & mask;
      while (workspace.slots[slot_pos].gen == workspace.gen) {
        slot_pos = (slot_pos + 1) & mask;
      }
      workspace.slots[slot_pos] = {h, len, idx, 0, 0, workspace.gen};
    }
  }

  if (big_count > 0) {
    workspace.hasher.reset(string);
    for (auto const len : workspace.lengths) {
      if (workspace.by_len[len].size() <= 4) {
        continue;
      }
      auto const limit = string.size() - len;
      for (size_t pos = 0; pos <= limit; ++pos) {
        auto const h = workspace.hasher.slice(pos, len);
        auto slot_pos = mix_key(h, len) & mask;
        while (workspace.slots[slot_pos].gen == workspace.gen) {
          auto& slot = workspace.slots[slot_pos];
          if (slot.hash == h && slot.len == len &&
              string.substr(pos, len) == candidates[slot.cand_idx].value) {
            if (slot.count == 0 || pos >= slot.next_allowed) {
              ++slot.count;
              slot.next_allowed = pos + len;
            }
            break;
          }
          slot_pos = (slot_pos + 1) & mask;
        }
      }
    }

    for (size_t i = 0; i < active_capacity; ++i) {
      auto const& slot = workspace.slots[i];
      if (slot.gen == workspace.gen) {
        candidates[slot.cand_idx].count = slot.count;
      }
    }
  }

  auto write_idx = size_t{0};
  for (size_t read_idx = 0; read_idx < candidates.size(); ++read_idx) {
    if (candidates[read_idx].count > 1) {
      if (write_idx != read_idx) {
        candidates[write_idx] = std::move(candidates[read_idx]);
      }
      ++write_idx;
    }
  }
  candidates.resize(write_idx);
}

/**
 * @brief JSONCrush の貪欲置換ループを実行する（runtime / consteval 共通）
 * @param string 対象文字列（UTF-16）
 * @param max_len 候補とする部分文字列の最大長
 * @param on_replacement 置換決定時に呼ばれるコールバック
 * @return 圧縮本体と復元用 split 文字列
 */
template <typename OnReplacement>
constexpr auto run_greedy_loop(std::u16string string, int64_t const max_len, OnReplacement&& on_replacement)
  -> JSCrushResult {
  auto split_string = std::u16string{};
  auto candidates = build_initial_candidates(string, max_len);
  auto replace_pos = static_cast<int>(replacement_characters_utf16.size());

  // 置換で新たに出現する文字は replace_char のみ（候補部分文字列は辞書へ再追記される）
  auto present = std::array<uint64_t, 4>{};
  auto mark_present = [&](char16_t const c) noexcept {
    auto const v = static_cast<uint16_t>(c);
    if (v < 256) {
      present[v >> 6] |= (uint64_t{1} << (v & 63));
    }
  };
  auto is_present = [&](char16_t const c) noexcept -> bool {
    auto const v = static_cast<uint16_t>(c);
    return v < 256 && (present[v >> 6] & (uint64_t{1} << (v & 63))) != 0;
  };
  for (auto const c : string) {
    mark_present(c);
  }

  auto const delim_len = encoded_uri_length(std::u16string_view{&JSON_CRUSH_DELIMITER, 1});
  auto next_candidates = std::vector<OrderedCandidate>{};
  auto seen = CandidateIndexSet{};
  auto count_workspace = CountCandidatesWorkspace{};

  while (true) {
    auto replace_char = char16_t{0};
    while (replace_pos > 0) {
      auto const c = replacement_characters_utf16[--replace_pos];
      if (!is_present(c)) {
        replace_char = c;
        break;
      }
    }
    if (replace_char == 0) {
      break;
    }

    auto best_idx = size_t{0};
    auto best_delta = int64_t{0};
    auto const rep_len = encoded_uri_length(std::u16string_view{&replace_char, 1});

    auto write_idx = size_t{0};
    for (size_t read_idx = 0; read_idx < candidates.size(); ++read_idx) {
      auto& candidate = candidates[read_idx];
      auto const base_delta =
        (candidate.count - 1) * candidate.encoded_length - (candidate.count + 2) * rep_len;
      if (base_delta <= 0) {
        continue;
      }
      auto delta = base_delta;
      if (split_string.empty()) {
        delta -= delim_len;
      }
      if (delta > best_delta) {
        best_delta = delta;
        best_idx = write_idx;
      }
      if (write_idx != read_idx) {
        candidates[write_idx] = std::move(candidate);
      }
      ++write_idx;
    }
    candidates.resize(write_idx);
    if (best_delta <= 0 || candidates.empty()) {
      break;
    }

    auto const best_sub = candidates[best_idx].value;
    on_replacement(best_sub, replace_char);
    string = replace_all_with_char<char16_t>(string, best_sub, replace_char);
    string.push_back(replace_char);
    string.append(best_sub);
    split_string.push_back(replace_char);
    mark_present(replace_char);

    next_candidates.clear();
    next_candidates.reserve(candidates.size());
    seen.reset(candidates.size());
    for (auto& candidate : candidates) {
      if (candidate.value.find(best_sub) == std::u16string::npos) {
        if (candidate.value.size() < 2) {
          continue;
        }
        if (seen.try_insert(candidate.value, candidate.hash, next_candidates, next_candidates.size())) {
          next_candidates.push_back(
            {std::move(candidate.value), 0, candidate.encoded_length, candidate.hash});
        }
      } else {
        auto rewritten = replace_all_with_char<char16_t>(candidate.value, best_sub, replace_char);
        if (rewritten.size() < 2) {
          continue;
        }
        auto const h = RollingHash::hash(rewritten);
        if (seen.try_insert(rewritten, h, next_candidates, next_candidates.size())) {
          auto const encoded_length = encoded_uri_length(rewritten);
          next_candidates.push_back({std::move(rewritten), 0, encoded_length, h});
        }
      }
    }
    std::swap(candidates, next_candidates);
    count_candidates(string, candidates, count_workspace);
  }
  std::ranges::reverse(split_string);
  return {std::move(string), std::move(split_string)};
}

} // namespace yase_json::detail
