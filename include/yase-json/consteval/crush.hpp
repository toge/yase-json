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
using yase_json::detail::JSCrushResult;
using yase_json::detail::OrderedCandidate;
using yase_json::detail::RollingHash;
using yase_json::detail::encoded_uri_length;
using yase_json::detail::greedy_non_overlapping_count;
using yase_json::detail::has_unmatched_surrogate;
using yase_json::detail::json_crush_swap;
using yase_json::detail::kMaxUncrushSize;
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
      auto delta = (candidate.count - 1) * candidate.encoded_length - (candidate.count + 1) * rep_len;
      if (split_string.empty()) {
        delta -= delim_len;
      }
      if (delta <= 0) {
        continue;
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
  auto string_result = utf8_to_utf16(input);
  if (!string_result) {
    consteval_fail("yase-json: ct::crush: invalid UTF-8 input");
  }
  auto string = std::move(*string_result);
  string.erase(std::remove(string.begin(), string.end(), JSON_CRUSH_DELIMITER), string.end());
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
 * @note swap で最大 2 倍、UTF-8 化で最大 3 倍、辞書・終端記号の余裕を含む上界
 */
template <FixedString Input>
struct crush_buffer {
  static constexpr size_t MAX_LENGTH = Input.sv().size() * 6 + 704;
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

/// @brief crush 前処理済みの UTF-16 文字列とデリミタ位置
struct PreparedCrushed {
  std::u16string string;
  size_t delimiter_pos = std::u16string::npos;
};

/**
 * @brief uncrush の共通入力検証と UTF-16 変換を行う
 * @param input crush 済み文字列
 * @return 末尾 '_' を除去した UTF-16 とデリミタ位置
 */
[[nodiscard]] consteval auto prepare_crushed(std::string_view const input) -> PreparedCrushed {
  auto string_result = utf8_to_utf16(input);
  if (!string_result) {
    consteval_fail("yase-json: ct::uncrush: invalid UTF-8 input");
  }
  auto string = std::move(*string_result);
  if (string.empty() || string.back() != u'_') {
    consteval_fail("yase-json: ct::uncrush: missing trailing '_'");
  }
  string.pop_back();

  if (std::count(string.begin(), string.end(), JSON_CRUSH_DELIMITER) > 1) {
    consteval_fail("yase-json: ct::uncrush: multiple delimiters");
  }
  auto const delimiter_pos = string.find(JSON_CRUSH_DELIMITER);
  return {std::move(string), delimiter_pos};
}

/**
 * @brief JSONCrush 圧縮文字列を元の JSON へ復元する（コンパイル時）
 * @param input crush 済み文字列
 * @return 復元した UTF-8 文字列
 */
[[nodiscard]] consteval auto uncrush_to_string(std::string_view const input) -> std::string {
  auto prepared = prepare_crushed(input);
  auto string = std::move(prepared.string);
  auto const delimiter_pos = prepared.delimiter_pos;
  auto uncrushed = delimiter_pos == std::u16string::npos ? std::move(string) : string.substr(0, delimiter_pos);
  if (delimiter_pos != std::u16string::npos) {
    for (auto const replacement : std::u16string_view{string}.substr(delimiter_pos + 1)) {
      auto const last = uncrushed.rfind(replacement);
      if (last == std::u16string::npos) {
        consteval_fail("yase-json: ct::uncrush: replacement token not found");
      }
      auto const original = std::u16string_view{uncrushed}.substr(last + 1);
      auto const prefix = std::u16string_view{uncrushed}.substr(0, last);
      auto count = size_t{0};
      for (auto pos = prefix.find(replacement); pos != std::u16string_view::npos;
           pos = prefix.find(replacement, pos + 1)) {
        ++count;
      }
      if (prefix.size() > kMaxUncrushSize ||
          (original.size() > 1 && count > (kMaxUncrushSize - prefix.size()) / (original.size() - 1))) {
        consteval_fail("yase-json: ct::uncrush: output size limit exceeded");
      }
      auto const new_size =
        original.empty() ? prefix.size() - count : prefix.size() + count * (original.size() - 1);
      auto rebuilt = std::u16string{};
      rebuilt.reserve(new_size);
      auto pos = size_t{0};
      for (size_t i = 0; i < count; ++i) {
        auto const found = prefix.find(replacement, pos);
        rebuilt.append(prefix.substr(pos, found - pos));
        if (!original.empty()) {
          rebuilt.append(original);
        }
        pos = found + 1;
      }
      rebuilt.append(prefix.substr(pos));
      uncrushed = std::move(rebuilt);
    }
  }

  auto converted = utf16_to_utf8(json_crush_swap(uncrushed, false));
  if (!converted) {
    consteval_fail("yase-json: ct::uncrush: invalid UTF-16 input");
  }
  return std::move(*converted);
}

/**
 * @brief セグメント列へ文字列ビューを追記する
 * @param segments 追記先
 * @param segment 追記するビュー
 * @details 元文字列上で連続している場合は結合してセグメント数を抑える
 */
constexpr auto append_rope_segment(std::vector<std::u16string_view>& segments, std::u16string_view const segment) {
  if (segment.empty()) return;
  if (!segments.empty() && segments.back().data() + segments.back().size() == segment.data()) {
    segments.back() = std::u16string_view{segments.back().data(), segments.back().size() + segment.size()};
    return;
  }
  segments.push_back(segment);
}

/**
 * @brief 展開後の UTF-16 長だけを算出する（バッファ長計算用）
 *
 * @param input crush 済み文字列
 * @return 展開後（swap・UTF-8 変換前）の UTF-16 コードユニット数
 * @details 展開結果を文字列としてコピーせず、元入力へのビュー列で置換を模擬する。
 * uncrush と同じ検証・サイズ上限チェックもここで行う。
 */
[[nodiscard]] consteval auto uncrushed_units(std::string_view const input) -> size_t {
  auto prepared = prepare_crushed(input);
  auto const& string = prepared.string;
  auto const delimiter_pos = prepared.delimiter_pos;
  auto const full = std::u16string_view{string};
  auto const body = delimiter_pos == std::u16string::npos ? full : full.substr(0, delimiter_pos);

  auto rope = std::vector<std::u16string_view>{};
  append_rope_segment(rope, body);
  if (delimiter_pos != std::u16string::npos) {
    for (auto const replacement : full.substr(delimiter_pos + 1)) {
      auto last_segment = size_t{0};
      auto last_pos = size_t{0};
      auto found_last = false;
      for (auto index = rope.size(); index-- > 0;) {
        auto const pos = rope[index].rfind(replacement);
        if (pos != std::u16string_view::npos) {
          last_segment = index;
          last_pos = pos;
          found_last = true;
          break;
        }
      }
      if (!found_last) {
        consteval_fail("yase-json: ct::uncrush: replacement token not found");
      }

      auto const last_view = rope[last_segment];
      auto original_segments = std::vector<std::u16string_view>{};
      append_rope_segment(original_segments, last_view.substr(last_pos + 1));
      for (size_t i = last_segment + 1; i < rope.size(); ++i) {
        append_rope_segment(original_segments, rope[i]);
      }
      auto original_units = size_t{0};
      for (auto const seg : original_segments) {
        original_units += seg.size();
      }

      auto prefix_segments = std::vector<std::u16string_view>{};
      for (size_t i = 0; i < last_segment; ++i) {
        append_rope_segment(prefix_segments, rope[i]);
      }
      append_rope_segment(prefix_segments, last_view.substr(0, last_pos));

      auto prefix_units = size_t{0};
      auto count = size_t{0};
      for (auto const seg : prefix_segments) {
        prefix_units += seg.size();
        for (auto pos = seg.find(replacement); pos != std::u16string_view::npos;
             pos = seg.find(replacement, pos + 1)) {
          ++count;
        }
      }
      if (prefix_units > kMaxUncrushSize ||
          (original_units > 1 && count > (kMaxUncrushSize - prefix_units) / (original_units - 1))) {
        consteval_fail("yase-json: ct::uncrush: output size limit exceeded");
      }

      auto rebuilt = std::vector<std::u16string_view>{};
      for (auto const seg : prefix_segments) {
        auto start = size_t{0};
        while (true) {
          auto const pos = seg.find(replacement, start);
          if (pos == std::u16string_view::npos) {
            append_rope_segment(rebuilt, seg.substr(start));
            break;
          }
          append_rope_segment(rebuilt, seg.substr(start, pos - start));
          for (auto const orig : original_segments) {
            append_rope_segment(rebuilt, orig);
          }
          start = pos + 1;
        }
      }
      rope = std::move(rebuilt);
    }
  }

  auto units = size_t{0};
  for (auto const seg : rope) {
    units += seg.size();
  }
  return units;
}

/**
 * @brief uncrush 出力用のバッファ長上限を算出する
 * @tparam Input crush 済み入力
 * @return 終端 '\0' を含むバッファ長の上限
 * @details swap の逆変換で最大 2 倍の UTF-16 ユニット、UTF-8 化で最大 3 バイト/ユニット
 * になるため `6 * units + 1` を上限とする
 */
template <FixedString Input>
[[nodiscard]] consteval auto uncrushed_capacity() -> size_t {
  return uncrushed_units(Input.sv()) * 6 + 1;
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
  constexpr auto capacity = detail::uncrushed_capacity<Input>();
  auto const result = detail::uncrush_to_string(Input.sv());
  if (result.size() >= capacity) {
    detail::consteval_fail("yase-json: ct::uncrush: output exceeds internal buffer");
  }
  auto out = FixedString<capacity>{};
  for (size_t i = 0; i < result.size(); ++i) {
    out.buf[i] = result[i];
  }
  out.buf[result.size()] = '\0';
  out.length = result.size();
  return out;
}

} // namespace yase_json::ct
