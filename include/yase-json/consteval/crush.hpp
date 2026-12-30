#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <utility>

#include "yase-json/detail/crush_common.hpp"
#include "yase-json/fixed_string.hpp"

namespace yase_json::ct {

namespace detail {

using yase_json::detail::ConstevalOutputBuffer;
using yase_json::detail::JSON_CRUSH_DELIMITER;
using yase_json::detail::JSCrushResult;
using yase_json::detail::contains_crush_delimiter;
using yase_json::detail::json_crush_swap;
using yase_json::detail::kMaxConstevalOutputSize;
using yase_json::detail::kMaxConstevalUncrushWork;
using yase_json::detail::kMaxCrushInputSize;
using yase_json::detail::run_greedy_loop;
using yase_json::detail::uncrush_with_limit;
using yase_json::detail::utf16_to_utf8;
using yase_json::detail::utf8_to_utf16;

/**
 * @brief consteval 評価中の失敗通知
 * @param message 診断メッセージ
 * @note 非 constexpr 関数の呼び出しなので、定数評価中はコンパイルエラーになる
 */
[[noreturn]] inline void consteval_fail(char const* message) noexcept {
  (void)message;
  std::abort();
}

/**
 * @brief 実行時版と同じ貪欲法で置換ループを回す
 * @param string 対象文字列（UTF-16）
 * @param max_len 候補とする部分文字列の最大長
 * @return 圧縮本体と復元用 split 文字列
 */
[[nodiscard]] constexpr auto js_crush_utf16(std::u16string string, int64_t const max_len = 50)
  -> JSCrushResult {
  return run_greedy_loop(std::move(string), max_len, [](std::u16string const&, char16_t) {});
}

/**
 * @brief JSON 文字列を JSONCrush 形式へ変換する（コンパイル時）
 * @param input UTF-8 入力
 * @return 圧縮結果
 */
[[nodiscard]] consteval auto crush_to_string(std::string_view const input) -> std::string {
  if (contains_crush_delimiter(input)) {
    consteval_fail("yase-json: ct::crush: input contains reserved delimiter U+0001");
  }
  if (input.size() > kMaxCrushInputSize) {
    consteval_fail("yase-json: ct::crush: input size limit exceeded");
  }
  auto string_result = utf8_to_utf16(input);
  if (!string_result) {
    consteval_fail("yase-json: ct::crush: invalid UTF-8 input");
  }
  auto string = std::move(*string_result);
  string = json_crush_swap(string);
  auto crushed = js_crush_utf16(std::move(string));
  auto output = std::move(crushed.crushed);
  if (!crushed.split.empty()) {
    output.push_back(JSON_CRUSH_DELIMITER);
    output += crushed.split;
  }
  output.push_back(u'_');
  auto converted = utf16_to_utf8(output);
  if (!converted) {
    consteval_fail("yase-json: ct::crush: invalid UTF-16 output");
  }
  return std::move(*converted);
}

/**
 * @brief crush 結果を保持する固定長バッファ
 * @tparam Input 入力の FixedString
 * @note swap で最大 2 倍、UTF-8 化で最大 3 倍、辞書追記 (最大 222 回 × 51 単位) と
 *       split・終端記号の UTF-8 化余裕を含む上界
 */
template <FixedString Input>
struct crush_buffer {
  static constexpr size_t MAX_LENGTH = Input.sv().size() * 6 + 34'000;
  std::array<char, MAX_LENGTH> data{};
  size_t length = 0;
};

/**
 * @brief JSON 文字列を 1 回だけ crush して固定長バッファへ格納する
 * @tparam Input 入力の FixedString
 * @return 圧縮結果と長さ
 */
template <FixedString Input>
[[nodiscard]] consteval auto crush_to_buffer() -> crush_buffer<Input> {
  auto const result = crush_to_string(Input.sv());
  crush_buffer<Input> out{};
  if (result.size() >= out.data.size()) {
    consteval_fail("yase-json: ct::crush: output exceeds internal buffer");
  }
  out.length = result.size();
  for (size_t i = 0; i < result.size(); ++i) {
    out.data[i] = result[i];
  }
  return out;
}

/**
 * @brief crush 済み文字列を元の JSON へ復元する（コンパイル時）
 * @param input crush 済み文字列
 * @return 復元した UTF-8 文字列
 */
[[nodiscard]] consteval auto uncrush_to_string(std::string_view const input) -> std::string {
  auto result = uncrush_with_limit(input, kMaxConstevalOutputSize, kMaxConstevalUncrushWork);
  if (!result) {
    auto const& msg = result.error().message;
    if (msg == "Invalid UTF-8") {
      consteval_fail("yase-json: ct::uncrush: invalid UTF-8 input");
    }
    if (msg == "Invalid UTF-16") {
      consteval_fail("yase-json: ct::uncrush: invalid UTF-16 input");
    }
    if (msg == "Invalid crushed input: missing trailing '_'") {
      consteval_fail("yase-json: ct::uncrush: missing trailing '_'");
    }
    if (msg == "Invalid crushed input: multiple delimiters") {
      consteval_fail("yase-json: ct::uncrush: multiple delimiters");
    }
    if (msg == "Invalid crushed input: too many replacement tokens") {
      consteval_fail("yase-json: ct::uncrush: too many replacement tokens");
    }
    if (msg == "Invalid crushed input: replacement token not found") {
      consteval_fail("yase-json: ct::uncrush: replacement token not found");
    }
    if (msg == "Uncrush input size limit exceeded") {
      consteval_fail("yase-json: ct::uncrush: input size limit exceeded");
    }
    if (msg == "Uncrush output size limit exceeded") {
      consteval_fail("yase-json: ct::uncrush: output size limit exceeded");
    }
    if (msg == "Uncrush work limit exceeded") {
      consteval_fail("yase-json: ct::uncrush: work limit exceeded");
    }
    consteval_fail("yase-json: ct::uncrush: invalid crushed input");
  }
  return std::move(*result);
}

/**
 * @brief crush 済み文字列を 1 回だけ復元して固定長バッファへ格納する
 */
template <FixedString Input>
[[nodiscard]] consteval auto uncrush_to_buffer() -> ConstevalOutputBuffer {
  auto const result = uncrush_to_string(Input.sv());
  ConstevalOutputBuffer out{};
  if (result.size() > out.data.size()) {
    consteval_fail("yase-json: ct::uncrush: output exceeds internal buffer");
  }
  out.length = result.size();
  for (size_t i = 0; i < result.size(); ++i) {
    out.data[i] = result[i];
  }
  return out;
}

} // namespace detail

/**
 * @brief JSON 文字列をコンパイル時に JSONCrush 圧縮する
 *
 * @tparam Input 圧縮対象の JSON 文字列（FixedString NTTP）
 * @return 実行時版 try_crush() とバイト一致する FixedString
 * @details 不正な UTF-8 はコンパイルエラーになる。
 */
template <FixedString Input>
[[nodiscard]] consteval auto crush() {
  constexpr auto raw = detail::crush_to_buffer<Input>();
  auto result = FixedString<raw.length + 1>{};
  for (size_t i = 0; i < raw.length; ++i) {
    result.buf[i] = raw.data[i];
  }
  result.buf[raw.length] = '\0';
  result.length = raw.length;
  return result;
}

/**
 * @brief JSONCrush 圧縮文字列をコンパイル時に復元する
 *
 * @tparam Input crush 済み入力（FixedString NTTP）
 * @return 復元した JSON 文字列の FixedString
 * @details 実行時版 try_uncrush() と同じ検証・復元手順を使う。
 */
template <FixedString Input>
[[nodiscard]] consteval auto uncrush() {
  constexpr auto raw = detail::uncrush_to_buffer<Input>();
  auto out = FixedString<raw.length + 1>{};
  for (size_t i = 0; i < raw.length; ++i) {
    out.buf[i] = raw.data[i];
  }
  out.buf[raw.length] = '\0';
  out.length = raw.length;
  return out;
}

} // namespace yase_json::ct
