#pragma once

#include <cstddef>
#include <expected>
#include <string>
#include <string_view>
#include <utility>

#include <glaze/glaze.hpp>

#include "yase-json/detail/compress_json_compat.hpp"
#include "yase-json/detail/error.hpp"

namespace yase_json::detail {

inline auto compress_generic(glz::generic const& data, std::string_view const marker_prefix = {},
                             size_t const input_bytes_hint = 0) -> result<std::string> {
  auto memory = CompressionMemory{};
  if (input_bytes_hint > 0) {
    memory.reserve_for_input(input_bytes_hint);
  }
  memory.marker_prefix = std::string{marker_prefix};
  auto root_key = memory.add_value(data);
  if (!root_key) {
    return std::unexpected(std::move(root_key).error());
  }
  return write_compressed(memory.values, *root_key);
}

} // namespace yase_json::detail

namespace yase_json {

[[nodiscard]] inline auto try_compress(std::string_view json_str) -> Result<std::string> {
  auto prepared = detail::prepare_json(json_str);
  if (!prepared) {
    return std::unexpected(std::move(prepared).error());
  }
  auto data = detail::parse_json_document(prepared->view(json_str));
  if (!data) {
    return std::unexpected(std::move(data).error());
  }
  return detail::compress_generic(*data, prepared->marker_prefix, json_str.size());
}

} // namespace yase_json
