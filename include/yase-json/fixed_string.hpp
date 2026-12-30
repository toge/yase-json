#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdlib>
#include <string_view>
#include <type_traits>
#include <utility>

namespace yase_json {

namespace detail {

/**
 * @brief 固定長文字列変換時の境界違反通知
 * @note 定数評価中は非 constexpr 関数の呼び出しとなりコンパイルエラーになる
 */
[[noreturn]] inline void fixed_string_bounds_violation() noexcept {
  std::abort();
}

/**
 * @brief `std::array<char, N>` バッファ容量の取得
 */
template <typename T>
struct fixed_char_buffer_capacity : std::integral_constant<size_t, 0> {};

/// @brief `std::array<char, N>` のバッファ容量を N として返す
template <size_t N>
struct fixed_char_buffer_capacity<std::array<char, N>> : std::integral_constant<size_t, N> {};

/**
 * @brief `sv()` と `std::array<char, N>` バッファを持つ型（FrozenString 等）の判定
 */
template <typename T>
concept fixed_string_like = requires(T const& value) {
  { value.sv() } noexcept -> std::convertible_to<std::string_view>;
  requires (fixed_char_buffer_capacity<std::remove_cvref_t<decltype(value.buffer)>>::value > 0);
};

/// @brief `fixed_string_like` 型が持つ固定長バッファの容量
template <fixed_string_like T>
inline constexpr auto fixed_string_capacity_v =
  fixed_char_buffer_capacity<std::remove_cvref_t<decltype(std::declval<T const&>().buffer)>>::value;

} // namespace detail

/**
 * @brief コンパイル時固定長文字列
 *
 * @tparam N 終端 '\0' を含むバッファ長
 * @details 文字列リテラルを NTTP として渡すための構造的型。
 * `buf` は N 要素で、`sv()` は `length` 文字を返す。
 * `sv()` と固定長 `buffer` を持つ互換型（frozenchars::FrozenString 等）からの
 * 変換と NTTP としての直接指定に対応する。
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

  /**
   * @brief 互換固定長文字列型からの変換
   * @param src 変換元（frozenchars::FrozenString 等）
   * @note 元のバッファ容量以下であることを要求し、`length` に実際の文字列長を保持する
   */
  template <detail::fixed_string_like S>
    requires (detail::fixed_string_capacity_v<S> <= N)
  constexpr FixedString(S const& src) noexcept {
    std::string_view const s = src.sv();
    if (s.size() >= N) {
      detail::fixed_string_bounds_violation();
    }
    for (size_t i = 0; i < s.size(); ++i) {
      buf[i] = s[i];
    }
    buf[s.size()] = '\0';
    length = s.size();
  }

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

/**
 * @brief 互換固定長文字列型を NTTP として FixedString に変換するための推論補助
 */
template <detail::fixed_string_like S>
FixedString(S const&) -> FixedString<detail::fixed_string_capacity_v<S>>;

} // namespace yase_json
