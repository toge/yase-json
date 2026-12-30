#pragma once

#include <expected>
#include <string>
#include <string_view>
#include <utility>

#include "yase-json/compress.hpp"
#include "yase-json/crush.hpp"
#include "yase-json/decompress.hpp"
#include "yase-json/detail/error.hpp"

namespace yase_json::pipeline {

/**
 * @brief 構造圧縮の後に JSONCrush の置換圧縮を適用する
 * @param input 元の JSON 文字列
 * @return 構造圧縮と crush を適用した文字列、またはエラー
 */
[[nodiscard]] inline auto try_compress_and_crush(std::string_view input) -> Result<std::string> {
  auto compressed_result = try_compress(input);
  if (!compressed_result) {
    return std::unexpected(std::move(compressed_result).error());
  }
  return try_crush(*compressed_result);
}

/**
 * @brief JSONCrush の置換圧縮を戻した後に構造圧縮を展開する
 * @param input crush 済みの構造圧縮文字列
 * @return 元の JSON 文字列、またはエラー
 */
[[nodiscard]] inline auto try_uncrush_and_decompress(std::string_view input) -> Result<std::string> {
  auto uncrushed_result = try_uncrush(input);
  if (!uncrushed_result) {
    return std::unexpected(std::move(uncrushed_result).error());
  }
  return try_decompress(*uncrushed_result);
}

} // namespace yase_json::pipeline
