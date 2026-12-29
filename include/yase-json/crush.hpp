#pragma once

#include <algorithm>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "yase-json/detail/crush_common.hpp"
#include "yase-json/detail/error.hpp"

namespace yase_json {

namespace detail {

inline auto build_initial_candidates(std::u16string_view const string, int64_t const max_len) {
  std::vector<OrderedCandidate> candidates;
  if (string.size() < 2) return candidates;

  // To avoid O(N*L) string creations, we can use RollingHash to find repeats quickly.
  // But to match official JSONCrush's tie-breaking/order, we iterate in order of encounter.
  RollingHash const hasher(string);
  struct PairHash {
    auto operator()(std::pair<uint64_t, size_t> const& p) const noexcept -> std::size_t {
      auto seed = p.first;
      seed ^= std::hash<size_t>{}(p.second)
               + uint64_t{0x9e3779b9} + (seed << 6) + (seed >> 2);
      return seed;
    }
  };
  std::unordered_map<std::pair<uint64_t, size_t>,
                     std::vector<size_t>, PairHash> buckets;

  for (size_t len = 2; len < static_cast<size_t>(max_len); ++len) {
    if (string.size() < len) break;
    for (size_t i = 0; i <= string.size() - len; ++i) {
      buckets[{hasher.slice(i, len), len}].push_back(i);
    }
  }

  std::unordered_set<std::u16string_view> processed;
  for (size_t i = 0; i < string.size(); ++i) {
    for (size_t len = 2; len < static_cast<size_t>(max_len) && i + len <= string.size(); ++len) {
      auto sub = string.substr(i, len);
      if (processed.count(sub)) continue;

      auto const h = hasher.slice(i, len);
      auto& positions = buckets[{h, len}];
      if (positions.size() <= 1) continue;

      std::vector<size_t> matching;
      matching.reserve(positions.size());
      for (auto const pos : positions) {
        if (string.substr(pos, len) == sub) {
          matching.push_back(pos);
        }
      }
      if (matching.size() <= 1) continue;
      if (has_unmatched_surrogate(sub)) continue;

      int64_t count = greedy_non_overlapping_count(matching, len);
      if (count > 1) {
        candidates.push_back({std::u16string(sub), count, encoded_uri_length(sub)});
      }
      processed.insert(sub);
    }
  }
  return candidates;
}

inline auto count_candidates(std::u16string_view const string, std::vector<OrderedCandidate>& candidates) {
  if (candidates.empty()) return;
  for (auto& c : candidates) {
    std::vector<size_t> positions;
    size_t pos = string.find(c.value);
    while (pos != std::u16string_view::npos) {
      positions.push_back(pos);
      pos = string.find(c.value, pos + 1);
    }
    c.count = greedy_non_overlapping_count(positions, c.value.size());
  }
  candidates.erase(std::remove_if(candidates.begin(), candidates.end(), [](auto const& c) { return c.count <= 1; }), candidates.end());
}

template <typename OnReplacement>
auto run_greedy_loop(std::u16string string, int64_t const max_len, OnReplacement&& on_replacement)
  -> JSCrushResult {
  auto split_string = std::u16string{};
  auto candidates = build_initial_candidates(string, max_len);
  auto replace_pos = static_cast<int>(replacement_characters_utf16.size());
  std::bitset<65536> present;
  std::vector<uint16_t> present_chars;

  while (true) {
    present_chars.clear();
    for (auto const c : string) {
      auto const value = static_cast<uint16_t>(c);
      if (!present.test(value)) {
        present.set(value);
        present_chars.push_back(value);
      }
    }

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

    auto write_idx = size_t{0};
    for (auto read_idx = size_t{0}; read_idx < candidates.size(); ++read_idx) {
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

    auto const& best_sub = candidates[best_idx].value;
    on_replacement(best_sub, replace_char);
    string = replace_all_with_char<char16_t>(string, best_sub, replace_char);
    string.push_back(replace_char);
    string.append(best_sub);
    split_string.push_back(replace_char);

    auto next_cands = std::vector<OrderedCandidate>{};
    auto seen = std::unordered_map<std::u16string, size_t>{};
    for (auto& c : candidates) {
      auto rewritten = replace_all_with_char<char16_t>(c.value, best_sub, replace_char);
      if (rewritten.size() < 2) {
        continue;
      }
      if (!seen.count(rewritten)) {
        seen[rewritten] = next_cands.size();
        next_cands.push_back({rewritten, 0, encoded_uri_length(rewritten)});
      }
    }
    candidates = std::move(next_cands);
    count_candidates(string, candidates);
    for (auto const value : present_chars) {
      present.reset(value);
    }
  }
  std::ranges::reverse(split_string);
  return {std::move(string), std::move(split_string)};
}

inline constexpr auto js_crush_utf16 = [](std::u16string string, int64_t const max_len = 50) {
  return run_greedy_loop(std::move(string), max_len, [](std::u16string const&, char16_t) {});
};

} // namespace detail

[[nodiscard]] inline auto try_crush(std::string_view input) -> Result<std::string> {
  if (detail::contains_crush_delimiter(input)) {
    return detail::err("Input contains reserved delimiter U+0001");
  }
  if (input.size() > detail::kMaxCrushInputSize) {
    return detail::err("Crush input size limit exceeded");
  }
  auto string_result = detail::utf8_to_utf16(input);
  if (!string_result) {
    return std::unexpected(std::move(string_result).error());
  }
  auto string = std::move(*string_result);
  string = detail::json_crush_swap(string);
  auto crushed = detail::js_crush_utf16(std::move(string));
  auto output = std::move(crushed.crushed);
  if (!crushed.split.empty()) { output.push_back(detail::JSON_CRUSH_DELIMITER); output += crushed.split; }
  output.push_back(u'_');
  return detail::utf16_to_utf8(output);
}

[[nodiscard]] inline auto try_uncrush(std::string_view input) -> Result<std::string> {
  auto string_result = detail::utf8_to_utf16(input);
  if (!string_result) {
    return std::unexpected(std::move(string_result).error());
  }
  auto string = std::move(*string_result);
  if (string.empty() || string.back() != u'_') {
    return detail::err("Invalid crushed input: missing trailing '_'");
  }
  string.pop_back();

  if (std::count(string.begin(), string.end(), detail::JSON_CRUSH_DELIMITER) > 1) {
    return detail::err("Invalid crushed input: multiple delimiters");
  }

  auto const delimiter_pos = string.find(detail::JSON_CRUSH_DELIMITER);
  auto uncrushed = delimiter_pos == std::u16string::npos
                     ? std::move(string)
                     : string.substr(0, delimiter_pos);
  if (delimiter_pos != std::u16string::npos) {
    for (auto const replacement : std::u16string_view{string}.substr(delimiter_pos + 1)) {
      auto const last = uncrushed.rfind(replacement);
      if (last == std::u16string::npos) {
        return detail::err("Invalid crushed input: replacement token not found");
      }

      auto const original = std::u16string_view{uncrushed}.substr(last + 1);
      auto const prefix = std::u16string_view{uncrushed}.substr(0, last);
      auto count = size_t{0};
      for (auto pos = prefix.find(replacement); pos != std::u16string_view::npos;
           pos = prefix.find(replacement, pos + 1)) {
        ++count;
      }

      if (prefix.size() > detail::kMaxUncrushSize ||
          (original.size() > 1 &&
           count > (detail::kMaxUncrushSize - prefix.size()) / (original.size() - 1))) {
        return detail::err("Uncrush output size limit exceeded");
      }
      auto const new_size = original.empty()
                              ? prefix.size() - count
                              : prefix.size() + count * (original.size() - 1);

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

  return detail::utf16_to_utf8(detail::json_crush_swap(uncrushed, false));
}

} // namespace yase_json
