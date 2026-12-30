#pragma once

#include <cstdint>
#include <expected>
#include <string>
#include <string_view>
#include <utility>

#include "yase-json/detail/crush_common.hpp"
#include "yase-json/detail/error.hpp"

namespace yase_json {

namespace detail {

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
  if (!crushed.split.empty()) {
    output.push_back(detail::JSON_CRUSH_DELIMITER);
    output += crushed.split;
  }
  output.push_back(u'_');
  return detail::utf16_to_utf8(output);
}

[[nodiscard]] inline auto try_uncrush(std::string_view input) -> Result<std::string> {
  return detail::uncrush_with_limit(input, detail::kMaxUncrushSize);
}

} // namespace yase_json
