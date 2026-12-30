#pragma once

#include <cstddef>
#include <expected>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "yase-json/crush.hpp"
#include "yase-json/decompress.hpp"
#include "yase-json/detail/error.hpp"
#include "yase-json/fast_compress.hpp"

namespace yase_json {

/**
 * @brief compress → crush パイプラインを一体管理するクラス。
 *
 * FastCompressor と FastCrusher を組み合わせ、compress 出力の安定性を観察して
 * crush 辞書を自動的に構築する。
 * 呼び出し側は JSON を渡すだけで、compress → crush の全処理が実行される。
 */
class FastCompressCrusher {
public:
  /**
   * @brief コンストラクタ
   * @param warmup_threshold 辞書構築を開始するまでのフォールバック回数（デフォルト: 2）
   */
  explicit FastCompressCrusher(std::size_t const warmup_threshold = 2)
    : warmup_threshold_{warmup_threshold} {}

  /**
   * @brief JSON を compress して crush した文字列を返す
   * @param json_str 圧縮対象の JSON 文字列
   * @return try_uncrush() → try_decompress() で復元可能な文字列
   */
  [[nodiscard]] auto try_compress_crush(std::string_view json_str) -> Result<std::string>;

  /**
   * @brief compress_crush の逆変換
   * @param crushed compress_crush() の出力
   * @return 元の JSON と意味的に等価な JSON 文字列
   */
  [[nodiscard]] auto try_uncrush_decompress(std::string_view crushed) const -> Result<std::string>;

  /**
   * @brief 圧縮対象のフィールドを設定する
   */
  auto set_fields(std::vector<std::string> fields) -> void {
    fast_crusher_.reset();
    stable_count_ = 0;
    crusher_ready_ = false;
    fast_compressor_.set_fields(std::move(fields));
    last_schema_generation_ = fast_compressor_.schema_generation();
  }

  /** @brief crush 辞書が構築済みか返す */
  [[nodiscard]] auto dictionary_ready() const noexcept -> bool { return crusher_ready_; }

  /**
   * @brief 全キャッシュをリセットする
   */
  auto reset() noexcept -> void;

private:
  FastCompressor fast_compressor_{};
  FastCrusher    fast_crusher_{};
  std::size_t    warmup_threshold_{};
  std::size_t    stable_count_{};
  std::size_t    last_schema_generation_{};
  bool           crusher_ready_{};
};

/**
 * @brief コンパイル時に固定したフィールド集合で圧縮する FastCompressCrusher
 * @tparam Fields 圧縮対象として残すフィールド名
 */
template<FixedString... Fields>
class StaticFastCompressCrusher : private FastCompressCrusher {
public:
  /**
   * @brief コンストラクタ
   * @param warmup_threshold 辞書構築を開始するまでのフォールバック回数
   */
  explicit StaticFastCompressCrusher(std::size_t const warmup_threshold = 2)
    : FastCompressCrusher(warmup_threshold) {
    set_fields({std::string(Fields)...});
  }

  using FastCompressCrusher::try_compress_crush;
  using FastCompressCrusher::try_uncrush_decompress;
  using FastCompressCrusher::dictionary_ready;
  using FastCompressCrusher::reset;
};

// --- FastCompressCrusher 実装 ---

inline auto FastCompressCrusher::try_compress_crush(std::string_view json_str) -> Result<std::string> {
  auto compressed_result = fast_compressor_.try_compress(json_str);
  if (!compressed_result) {
    return std::unexpected(std::move(compressed_result).error());
  }
  auto const& compressed = *compressed_result;

  if (fast_compressor_.schema_generation() != last_schema_generation_) {
    last_schema_generation_ = fast_compressor_.schema_generation();
    fast_crusher_.reset();
    stable_count_ = 0;
    crusher_ready_ = false;
  }

  if (!crusher_ready_) {
    // 同一スキーマの連続ヒット回数で辞書構築を判定
    if (fast_compressor_.last_schema_hit()) {
      ++stable_count_;
    }
    else {
      stable_count_ = 0;
    }

    if (stable_count_ >= warmup_threshold_) {
      fast_crusher_.reset();
      auto warm_result = fast_crusher_.try_crush(compressed);
      if (!warm_result) {
        return std::unexpected(std::move(warm_result).error());
      }
      crusher_ready_ = true;
      return warm_result;
    }
    else {
      return yase_json::try_crush(compressed);
    }
  }

  return fast_crusher_.try_crush(compressed);
}

inline auto FastCompressCrusher::try_uncrush_decompress(std::string_view crushed) const -> Result<std::string> {
  auto uncrushed_result = yase_json::try_uncrush(crushed);
  if (!uncrushed_result) {
    return std::unexpected(std::move(uncrushed_result).error());
  }
  return yase_json::try_decompress(*uncrushed_result);
}

inline auto FastCompressCrusher::reset() noexcept -> void {
  fast_compressor_.reset();
  fast_crusher_.reset();
  stable_count_ = 0;
  last_schema_generation_ = fast_compressor_.schema_generation();
  crusher_ready_ = false;
}

} // namespace yase_json
