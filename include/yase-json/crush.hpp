#pragma once

#include <algorithm>
#include <array>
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

#include "yase-json/detail/error.hpp"

namespace yase_json {

namespace detail {

inline constexpr auto JSON_CRUSH_DELIMITER = char16_t{u'\x0001'};
inline constexpr auto kMaxUncrushSize = size_t{64 * 1024 * 1024};

struct JSCrushResult {
  std::u16string crushed;
  std::u16string split;
};

struct OrderedCandidate {
  std::u16string value;
  int64_t count = 0;
  int64_t encoded_length = 0;
};

inline constexpr auto is_high_surrogate = [](char16_t const value) noexcept {
  return value >= 0xD800 && value <= 0xDBFF;
};

inline constexpr auto is_low_surrogate = [](char16_t const value) noexcept {
  return value >= 0xDC00 && value <= 0xDFFF;
};

inline constexpr auto is_uri_unescaped = [](char32_t const value) noexcept {
  return (value >= U'0' && value <= U'9') ||
         (value >= U'A' && value <= U'Z') ||
         (value >= U'a' && value <= U'z') ||
         value == U'-' || value == U'_' || value == U'.' || value == U'!' ||
         value == U'~' || value == U'*' || value == U'\'' || value == U'(' ||
         value == U')';
};

inline constexpr auto utf8_length = [](char32_t const value) noexcept -> int64_t {
  if (value <= 0x7F) return 1;
  if (value <= 0x7FF) return 2;
  if (value <= 0xFFFF) return 3;
  return 4;
};

inline constexpr auto append_utf16 = [](std::u16string& output, char32_t const value) {
  if (value <= 0xFFFF) {
    output.push_back(static_cast<char16_t>(value));
  } else {
    auto const shifted = value - 0x10000;
    output.push_back(static_cast<char16_t>(0xD800 + (shifted >> 10)));
    output.push_back(static_cast<char16_t>(0xDC00 + (shifted & 0x3FF)));
  }
};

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

inline constexpr auto decode_utf8_code_point = [](std::string_view const input, size_t& index) -> result<char32_t> {
  auto const lead = static_cast<unsigned char>(input[index]);
  if (lead <= 0x7F) {
    ++index;
    return static_cast<char32_t>(lead);
  }
  auto read_continuation = [&](size_t const offset) -> result<unsigned char> {
    if (index + offset >= input.size()) {
      return err("Invalid UTF-8");
    }
    auto const byte = static_cast<unsigned char>(input[index + offset]);
    if ((byte & 0xC0) != 0x80) {
      return err("Invalid UTF-8");
    }
    return byte;
  };
  if ((lead & 0xE0) == 0xC0) {
    auto b1 = read_continuation(1);
    if (!b1) return std::unexpected(std::move(b1).error());
    auto const v = static_cast<char32_t>(((lead & 0x1F) << 6) | (*b1 & 0x3F));
    if (v < 0x80) return err("Invalid UTF-8");
    index += 2; return v;
  }
  if ((lead & 0xF0) == 0xE0) {
    auto b1 = read_continuation(1);
    if (!b1) return std::unexpected(std::move(b1).error());
    auto b2 = read_continuation(2);
    if (!b2) return std::unexpected(std::move(b2).error());
    auto const v = static_cast<char32_t>(((lead & 0x0F) << 12) | ((*b1 & 0x3F) << 6) | (*b2 & 0x3F));
    if (v < 0x800 || (v >= 0xD800 && v <= 0xDFFF)) return err("Invalid UTF-8");
    index += 3; return v;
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
    index += 4; return v;
  }
  return err("Invalid UTF-8");
};

inline constexpr auto utf8_to_utf16 = [](std::string_view const input) -> result<std::u16string> {
  auto output = std::u16string{};
  output.reserve(input.size());
  size_t index = 0;
  while (index < input.size()) {
    auto code_point = decode_utf8_code_point(input, index);
    if (!code_point) {
      return std::unexpected(std::move(code_point).error());
    }
    append_utf16(output, *code_point);
  }
  return output;
};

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

inline constexpr auto encoded_uri_length = [](std::u16string_view const input) noexcept -> int64_t {
  int64_t length = 0;
  for (size_t i = 0; i < input.size(); ++i) {
    char32_t cp = input[i];
    // 入力は通常ペア済み UTF-16 (utf8_to_utf16 生成 + 非ペア候補は除外済み)。
    // 非ペアは 1 文字として概算する。
    if (i + 1 < input.size() && is_high_surrogate(input[i]) && is_low_surrogate(input[i + 1])) {
      cp = 0x10000 + ((static_cast<char32_t>(input[i] - 0xD800) << 10) | (input[i + 1] - 0xDC00));
      ++i;
    }
    if (is_uri_unescaped(cp)) ++length;
    else length += 3 * utf8_length(cp);
  }
  return length;
};

inline constexpr auto has_unmatched_surrogate = [](std::u16string_view const input) noexcept {
  if (input.empty()) return false;
  return is_low_surrogate(input.front()) || is_high_surrogate(input.back());
};

template <typename CharT>
auto split_on_char(std::basic_string_view<CharT> const input, CharT const delimiter)
  -> std::vector<std::basic_string<CharT>> {
  auto parts = std::vector<std::basic_string<CharT>>{};
  size_t start = 0;
  while (true) {
    auto const pos = input.find(delimiter, start);
    if (pos == std::basic_string_view<CharT>::npos) {
      parts.emplace_back(input.substr(start));
      return parts;
    }
    parts.emplace_back(input.substr(start, pos - start));
    start = pos + 1;
  }
}

template <typename CharT>
auto join_strings(std::vector<std::basic_string<CharT>> const& parts,
                  std::basic_string_view<CharT> const separator)
  -> std::basic_string<CharT> {
  if (parts.empty()) return {};
  size_t total_size = (parts.size() > 1 ? (parts.size() - 1) * separator.size() : 0);
  for (auto const& s : parts) total_size += s.size();
  std::basic_string<CharT> output;
  output.reserve(total_size);
  for (size_t i = 0; i < parts.size(); ++i) {
    if (i != 0) output.append(separator);
    output.append(parts[i]);
  }
  return output;
}

template <typename CharT>
auto replace_all(std::basic_string_view<CharT> const input,
                 std::basic_string_view<CharT> const target,
                 std::basic_string_view<CharT> const replacement)
  -> std::basic_string<CharT> {
  if (target.empty()) return std::basic_string<CharT>{input};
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

template <typename CharT>
auto replace_all_with_char(std::basic_string_view<CharT> const input,
                           std::basic_string_view<CharT> const target,
                           CharT const replacement)
  -> std::basic_string<CharT> {
  return replace_all(input, target, std::basic_string_view<CharT>{&replacement, 1});
}

template <typename CharT>
auto swap_internal(std::basic_string_view<CharT> const input,
                   std::basic_string_view<CharT> const left,
                   std::basic_string_view<CharT> const right)
  -> std::basic_string<CharT> {
  std::basic_string<CharT> output;
  output.reserve(input.size());
  size_t pos = 0;
  while (pos < input.size()) {
    if (pos + left.size() <= input.size() && input.substr(pos, left.size()) == left) {
      output.append(right); pos += left.size();
    } else if (pos + right.size() <= input.size() && input.substr(pos, right.size()) == right) {
      output.append(left); pos += right.size();
    } else {
      output.push_back(input[pos++]);
    }
  }
  return output;
}

inline constexpr auto json_crush_swap = [](std::u16string_view const input, bool const forward = true) {
  auto string = std::u16string{input};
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

class RollingHash {
public:
  explicit RollingHash(std::u16string_view const input) {
    prefix_.resize(input.size() + 1);
    powers_.resize(input.size() + 1);
    prefix_[0] = 0;
    powers_[0] = 1;
    for (size_t i = 0; i < input.size(); ++i) {
      prefix_[i + 1] = prefix_[i] * kBase + code_unit(input[i]);
      powers_[i + 1] = powers_[i] * kBase;
    }
  }
  [[nodiscard]] auto slice(size_t const pos, size_t const length) const noexcept -> uint64_t {
    return prefix_[pos + length] - prefix_[pos] * powers_[length];
  }
  static auto hash(std::u16string_view const input) noexcept -> uint64_t {
    uint64_t v = 0;
    for (auto const ch : input) v = v * kBase + code_unit(ch);
    return v;
  }
private:
  static auto code_unit(char16_t const v) noexcept -> uint64_t {
    return static_cast<uint64_t>(v) + 1;
  }
  static constexpr auto kBase = uint64_t{11400714819323198485ull};
  std::vector<uint64_t> prefix_;
  std::vector<uint64_t> powers_;
};

inline constexpr auto greedy_non_overlapping_count = [](std::vector<size_t> const& positions, size_t const length) noexcept {
  int64_t count = 0; size_t next_allowed = 0; bool first = true;
  for (auto const pos : positions) {
    if (first || pos >= next_allowed) {
      ++count; next_allowed = pos + length; first = false;
    }
  }
  return count;
};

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
      auto delta = (candidate.count - 1) * candidate.encoded_length - (candidate.count + 1) * rep_len;
      if (split_string.empty()) {
        delta -= delim_len;
      }
      if (delta <= 0) {
        continue;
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
  auto string_result = detail::utf8_to_utf16(input);
  if (!string_result) {
    return std::unexpected(std::move(string_result).error());
  }
  auto string = std::move(*string_result);
  string.erase(std::remove(string.begin(), string.end(), detail::JSON_CRUSH_DELIMITER), string.end());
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
