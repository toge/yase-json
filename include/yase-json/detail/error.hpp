#pragma once

#include <expected>
#include <string>
#include <utility>

namespace yase_json {

/// @brief ライブラリが返すエラー情報
struct Error {
  /// @brief 人間が読めるエラー理由
  std::string message;
};

/**
 * @brief 成功値または Error を保持する結果型
 * @tparam T 成功時の値型
 */
template <typename T>
using Result = std::expected<T, Error>;

} // namespace yase_json

namespace yase_json::detail {

/// @brief 内部実装用のエラー型エイリアス
using error = Error;

/// @brief 内部実装用の結果型エイリアス
template <typename T>
using result = Result<T>;

/**
 * @brief エラーメッセージから失敗結果を生成する
 * @param message エラーメッセージ
 * @return 指定メッセージを持つ std::unexpected
 */
constexpr auto err(std::string message) -> std::unexpected<error> {
  return std::unexpected{error{std::move(message)}};
}

} // namespace yase_json::detail
