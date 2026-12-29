#pragma once

#include <algorithm>
#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "yase-json/detail/crush_common.hpp"
#include "yase-json/fixed_string.hpp"

namespace yase_json::ct {

namespace detail {

using yase_json::detail::JSON_CRUSH_DELIMITER;
using yase_json::detail::contains_crush_delimiter;
using yase_json::detail::JSCrushResult;
using yase_json::detail::OrderedCandidate;
using yase_json::detail::RollingHash;
using yase_json::detail::encoded_uri_length;
using yase_json::detail::greedy_non_overlapping_count;
using yase_json::detail::has_unmatched_surrogate;
using yase_json::detail::json_crush_swap;
using yase_json::detail::ConstevalOutputBuffer;
using yase_json::detail::kMaxCrushInputSize;
using yase_json::detail::kMaxUncrushSize;
using yase_json::detail::replace_all;
using yase_json::detail::replace_all_with_char;
using yase_json::detail::replacement_characters_utf16;
using yase_json::detail::to_basic_string;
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
 * @brief 圧縮候補を列挙する
 *
 * @details 実行時版と同じ (hash, length) グループ、実文字列一致によるハッシュ衝突除外、
 * 初出位置・長さ順を保つ。
 */
[[nodiscard]] constexpr auto build_initial_candidates(std::u16string_view const string,
                                                      int64_t const max_len) {
  struct BucketEntry {
    uint64_t hash;
    size_t len;
    size_t pos;
  };

  auto entries = std::vector<BucketEntry>{};
  auto const size = string.size();
  auto const max_length = static_cast<size_t>(max_len);
  RollingHash const hasher{string};
  for (size_t len = 2; len < max_length && len <= size; ++len) {
    for (size_t i = 0; i + len <= size; ++i) {
      entries.push_back({hasher.slice(i, len), len, i});
    }
  }
  std::sort(entries.begin(), entries.end(), [](auto const& a, auto const& b) {
    if (a.hash != b.hash) {
      return a.hash < b.hash;
    }
    if (a.len != b.len) {
      return a.len < b.len;
    }
    return a.pos < b.pos;
  });

  struct FoundCandidate {
    OrderedCandidate candidate;
    size_t first_pos;
    size_t len;
  };
  auto found = std::vector<FoundCandidate>{};
  for (size_t gi = 0; gi < entries.size();) {
    auto const hash = entries[gi].hash;
    auto const len = entries[gi].len;
    auto positions = std::vector<size_t>{};
    while (gi < entries.size() && entries[gi].hash == hash && entries[gi].len == len) {
      positions.push_back(entries[gi].pos);
      ++gi;
    }
    // ハッシュ衝突を除外するため、同一 (hash, len) 内を実文字列で分類する
    struct SubGroup {
      std::u16string_view sub;
      std::vector<size_t> positions;
    };
    auto subgroups = std::vector<SubGroup>{};
    for (auto const pos : positions) {
      auto const sub = string.substr(pos, len);
      auto matched = false;
      for (auto& group : subgroups) {
        if (group.sub == sub) {
          group.positions.push_back(pos);
          matched = true;
          break;
        }
      }
      if (!matched) {
        subgroups.push_back({sub, {pos}});
      }
    }
    for (auto const& group : subgroups) {
      if (group.positions.size() <= 1) {
        continue;
      }
      if (has_unmatched_surrogate(group.sub)) {
        continue;
      }
      auto const count = greedy_non_overlapping_count(group.positions, len);
      if (count > 1) {
        found.push_back({OrderedCandidate{to_basic_string(group.sub), count, encoded_uri_length(group.sub)},
                         group.positions[0], len});
      }
    }
  }
  std::sort(found.begin(), found.end(), [](auto const& a, auto const& b) {
    if (a.first_pos != b.first_pos) {
      return a.first_pos < b.first_pos;
    }
    return a.len < b.len;
  });

  auto candidates = std::vector<OrderedCandidate>{};
  candidates.reserve(found.size());
  for (auto& entry : found) {
    candidates.push_back(std::move(entry.candidate));
  }
  return candidates;
}

/**
 * @brief 候補の出現回数を再計算し、1 回以下の候補を除去する
 * @param string 現在の文字列
 * @param candidates 更新対象の候補一覧
 */
constexpr auto count_candidates(std::u16string_view const string, std::vector<OrderedCandidate>& candidates) {
  if (candidates.empty()) {
    return;
  }
  for (auto& candidate : candidates) {
    auto count = int64_t{0};
    auto pos = size_t{0};
    while ((pos = string.find(candidate.value, pos)) != std::u16string_view::npos) {
      ++count;
      pos += candidate.value.size();
    }
    candidate.count = count;
  }
  candidates.erase(std::remove_if(candidates.begin(), candidates.end(),
                                  [](auto const& candidate) { return candidate.count <= 1; }),
                   candidates.end());
}

/**
 * @brief 実行時版と同じ貪欲法で置換ループを回す
 * @param string 対象文字列（UTF-16）
 * @param max_len 候補とする部分文字列の最大長
 * @return 圧縮本体と復元用 split 文字列
 */
[[nodiscard]] constexpr auto js_crush_utf16(std::u16string string, int64_t const max_len = 50)
  -> JSCrushResult {
  auto split_string = std::u16string{};
  auto candidates = build_initial_candidates(string, max_len);
  auto replace_pos = static_cast<int>(replacement_characters_utf16.size());

  // 置換で新たに出現する文字は replace_char のみ（候補部分文字列は辞書へ再追記される）
  std::bitset<65536> present;
  for (auto const c : string) {
    present.set(static_cast<uint16_t>(c));
  }

  while (true) {
    auto replace_char = char16_t{0};
    while (replace_pos > 0) {
      auto const c = replacement_characters_utf16[--replace_pos];
      if (!present.test(static_cast<uint16_t>(c))) {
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
    auto const delim_len = encoded_uri_length(std::u16string_view{&JSON_CRUSH_DELIMITER, 1});

    auto kept = std::vector<OrderedCandidate>{};
    kept.reserve(candidates.size());
    for (auto& candidate : candidates) {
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
        best_idx = kept.size();
      }
      kept.push_back(std::move(candidate));
    }
    candidates = std::move(kept);
    if (best_delta <= 0 || candidates.empty()) {
      break;
    }

    auto const best_sub = candidates[best_idx].value;
    string = replace_all_with_char<char16_t>(string, best_sub, replace_char);
    string.push_back(replace_char);
    string.append(best_sub);
    split_string.push_back(replace_char);
    present.set(static_cast<uint16_t>(replace_char));

    auto next_candidates = std::vector<OrderedCandidate>{};
    // shortcut: consteval では候補重複除去を線形探索で行う。大入力でコンパイル時間が問題ならハッシュ化する
    auto seen = std::vector<std::u16string>{};
    for (auto& candidate : candidates) {
      auto rewritten = replace_all_with_char<char16_t>(candidate.value, best_sub, replace_char);
      if (rewritten.size() < 2) {
        continue;
      }
      auto matched = false;
      for (auto const& entry : seen) {
        if (entry == rewritten) {
          matched = true;
          break;
        }
      }
      if (!matched) {
        auto const encoded_length = encoded_uri_length(rewritten);
        seen.push_back(rewritten);
        next_candidates.push_back({std::move(rewritten), 0, encoded_length});
      }
    }
    candidates = std::move(next_candidates);
    count_candidates(string, candidates);
  }
  std::ranges::reverse(split_string);
  return {std::move(string), std::move(split_string)};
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
  auto string_result = utf8_to_utf16(input);
  if (!string_result) {
    consteval_fail("yase-json: ct::uncrush: invalid UTF-8 input");
  }
  auto string = *string_result;
  if (string.empty() || string.back() != u'_') {
    consteval_fail("yase-json: ct::uncrush: missing trailing '_'");
  }
  string.pop_back();

  if (std::count(string.begin(), string.end(), JSON_CRUSH_DELIMITER) > 1) {
    consteval_fail("yase-json: ct::uncrush: multiple delimiters");
  }

  auto body = std::u16string_view{string};
  auto split = std::u16string_view{};
  if (auto const delimiter_pos = string.rfind(JSON_CRUSH_DELIMITER);
      delimiter_pos != std::u16string::npos) {
    body = std::u16string_view{string.data(), delimiter_pos};
    split = std::u16string_view{string.data() + delimiter_pos + 1, string.size() - delimiter_pos - 1};
  }
  auto data = to_basic_string(body);
  for (auto const replacement : split) {
    auto const last = data.rfind(replacement);
    if (last == std::u16string::npos) {
      consteval_fail("yase-json: ct::uncrush: replacement token not found");
    }
    auto const original = data.substr(last + 1);
    auto const prefix = std::u16string_view{data}.substr(0, last);
    auto count = size_t{0};
    for (auto pos = prefix.find(replacement); pos != std::u16string_view::npos;
         pos = prefix.find(replacement, pos + 1)) {
      ++count;
    }
    if (prefix.size() > kMaxUncrushSize ||
        (original.size() > 1 && count > (kMaxUncrushSize - prefix.size()) / (original.size() - 1))) {
      consteval_fail("yase-json: ct::uncrush: output size limit exceeded");
    }
    data.resize(last);
    data = replace_all<char16_t>(
      data, std::u16string_view{&replacement, 1}, original);
  }

  auto converted = utf16_to_utf8(json_crush_swap(data, false));
  if (!converted) {
    consteval_fail("yase-json: ct::uncrush: invalid UTF-16 input");
  }
  return *converted;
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
