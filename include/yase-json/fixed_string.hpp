#pragma once

#include <cstddef>
#include <cstdlib>
#include <string_view>

// frozenchars が利用可能な場合は FrozenString を NTTP として直接受け取れるようにする
#if __has_include(<frozenchars/string.hpp>)
#include <frozenchars/string.hpp>
#define YASE_JSON_HAS_FROZENCHARS 1
#elif __has_include(<frozenchars.hpp>)
#include <frozenchars.hpp>
#define YASE_JSON_HAS_FROZENCHARS 1
#elif __has_include(<frozenchars/frozenchars.hpp>)
#include <frozenchars/frozenchars.hpp>
#define YASE_JSON_HAS_FROZENCHARS 1
#endif

namespace yase_json {

namespace detail {

/**
 * @brief FrozenString 変換時の境界違反通知
 * @note 定数評価中は非 constexpr 関数の呼び出しとなりコンパイルエラーになる
 */
[[noreturn]] inline void fixed_string_bounds_violation() noexcept {
  std::abort();
}

} // namespace detail

/**
 * @brief コンパイル時固定長文字列
 *
 * @tparam N 終端 '\0' を含むバッファ長
 * @details 文字列リテラルを NTTP として渡すための構造的型。
 * `buf` は N 要素で、`sv()` は `length` 文字を返す。
 * frozenchars が利用可能な場合は `frozenchars::FrozenString` からの変換と
 * NTTP としての直接指定に対応する。
 */
template<size_t N>
struct FixedString {
  char buf[N]{};
  size_t length = 0;

  /// @brief ゼロ初期化された空の固定長文字列を生成する
  constexpr FixedString() noexcept = default;

  /**
   * @brief 文字列リテラルからの変換
   * @param s 終端 '\0' を含む文字列リテラル
   */
  constexpr FixedString(char const (&s)[N]) noexcept {
    for (size_t i = 0; i < N; ++i) {
      buf[i] = s[i];
    }
    length = N - 1;
  }

#ifdef YASE_JSON_HAS_FROZENCHARS
  /**
   * @brief frozenchars::FrozenString からの変換
   * @param src 変換元の FrozenString
   * @note 容量 M は元のバッファ長を引き継ぎ、`length` に実際の文字列長を保持する
   */
  template<size_t M>
    requires(M <= N)
  constexpr FixedString(frozenchars::FrozenString<M> const& src) noexcept {
    auto const s = src.sv();
    if (s.size() >= N) {
      detail::fixed_string_bounds_violation();
    }
    for (size_t i = 0; i < s.size(); ++i) {
      buf[i] = s[i];
    }
    buf[s.size()] = '\0';
    length = s.size();
  }
#endif

  /**
   * @brief string_view を取得する
   * @return 終端 '\0' を除いた文字列ビュー
   */
  [[nodiscard]] constexpr auto sv() const noexcept -> std::string_view {
    return {buf, length};
  }

  /// @brief string_view への暗黙変換
  [[nodiscard]] constexpr operator std::string_view() const noexcept {
    return sv();
  }
};

#ifdef YASE_JSON_HAS_FROZENCHARS
/// @brief frozenchars::FrozenString を NTTP として FixedString に変換するための推論補助
template<size_t M>
FixedString(frozenchars::FrozenString<M> const&) -> FixedString<M>;
#endif

} // namespace yase_json
