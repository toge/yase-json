#pragma once

#include <algorithm>
#include <cstddef>
#include <expected>
#include <functional>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

#include <glaze/glaze.hpp>

#include "yase-json/compress.hpp"
#include "yase-json/crush.hpp"
#include "yase-json/detail/compress_json_compat.hpp"
#include "yase-json/detail/error.hpp"
#include "yase-json/fixed_string.hpp"

namespace yase_json {

/**
 * @brief 同一キー集合のJSONオブジェクトを高速に圧縮するクラス。
 *
 * 初回呼び出し時にスキーマ（キー→valuesテーブルインデックス）を学習し、
 * 2回目以降はスキーマ解決コストをスキップして compress を行う。
 * 出力は try_decompress() で復元できる compress-json 互換形式。
 */
class FastCompressor {
public:
  /** @brief 圧縮する。初回呼び出し時にスキーマを学習する。 */
  [[nodiscard]] auto try_compress(std::string_view json_str) -> Result<std::string>;

  /** @brief キャッシュをリセットする（キー集合が変わる場合に呼ぶ） */
  auto reset() noexcept -> void;

  /** @brief 直前の try_compress がキャッシュ済みスキーマを使ったか返す */
  [[nodiscard]] auto last_schema_hit() const noexcept -> bool { return last_schema_hit_; }

  /** @brief スキーマ学習・リセットごとに増加する世代番号を返す */
  [[nodiscard]] auto schema_generation() const noexcept -> size_t { return schema_generation_; }

  /** @brief 圧縮対象のフィールドを設定する */
  auto set_fields(std::vector<std::string> fields) -> void {
    reset();
    target_fields_ = std::move(fields);
    is_selective_ = true;
  }

private:
  detail::CompressionMemory memory_{};
  size_t schema_snapshot_size_{0};
  size_t schema_generation_{0};
  bool schema_cached_{false};
  bool last_schema_hit_{false};
  std::vector<std::string> cached_keys_{};
  std::string cached_schema_key_{};
  std::unordered_map<std::string, std::string,
                     detail::string_hash, std::equal_to<>> snapshot_value_cache_{};
  std::unordered_map<std::string, std::string,
                     detail::string_hash, std::equal_to<>> snapshot_schema_cache_{};

  std::vector<std::string> target_fields_{};
  bool is_selective_{false};

  /** @brief オブジェクトのキーがスキーマと一致するか確認する */
  auto keys_match_schema(glz::generic::object_t const& object) const -> bool;

  /** @brief 学習済みスキーマキーを使ってトップレベルオブジェクトをエンコードする */
  auto encode_object(glz::generic::object_t const& object) -> detail::result<std::string>;
};

template<FixedString... Fields>
class StaticFastCompressor : private FastCompressor {
public:
  StaticFastCompressor() {
    set_fields({std::string(Fields)...});
  }

  using FastCompressor::try_compress;
  using FastCompressor::reset;
  using FastCompressor::last_schema_hit;
  using FastCompressor::schema_generation;
};

// --- FastCompressor 実装 ---

inline auto FastCompressor::try_compress(std::string_view json_str) -> Result<std::string> {
  last_schema_hit_ = false;
  auto prepared = detail::prepare_json(json_str);
  if (!prepared) {
    return std::unexpected(std::move(prepared).error());
  }
  auto data = glz::generic{};
  if (auto const ec = glz::read_json(data, prepared->view(json_str))) {
    return detail::err("Failed to parse JSON: " + glz::format_error(ec, prepared->view(json_str)));
  }

  // オブジェクト以外の入力は通常の compress に委譲
  if (!data.is_object()) {
    return detail::compress_generic(data, prepared->marker_prefix);
  }

  // フィールド選択が有効な場合、オブジェクトをフィルタリング
  if (is_selective_) {
    auto const& original_object = data.get<glz::generic::object_t>();
    auto filtered_object = glz::generic::object_t{};
    for (auto const& field : target_fields_) {
      if (original_object.contains(field)) {
        filtered_object[field] = original_object.at(field);
      }
    }
    data = std::move(filtered_object);
  }

  auto const& object = data.get<glz::generic::object_t>();

  if (object.empty()) {
    auto memory = detail::CompressionMemory{};
    auto const root_key = memory.get_value_key("o|");
    return detail::write_compressed(memory.values, root_key);
  }

  // 初回、またはキー集合が変化した場合
  if (!schema_cached_ || !keys_match_schema(object)) {
    reset();
    memory_.marker_prefix = prepared->marker_prefix;

    // スキーマ関連のエントリのみを登録してスナップショットを取得
    cached_keys_.clear();
    for (auto const& [key, _] : object) {
      std::ignore = _;
      cached_keys_.emplace_back(key);
    }
    cached_schema_key_ = memory_.get_schema(cached_keys_);
    schema_snapshot_size_ = memory_.values.size();
    snapshot_value_cache_ = memory_.value_cache;
    snapshot_schema_cache_ = memory_.schema_cache;
    schema_cached_ = true;

    return encode_object(object);
  }

  // 2回目以降: スナップショット時点の状態に復元してから値部分のみをエンコード
  last_schema_hit_ = true;
  memory_.values.resize(schema_snapshot_size_);
  memory_.value_cache = snapshot_value_cache_;
  memory_.schema_cache = snapshot_schema_cache_;
  memory_.marker_prefix = prepared->marker_prefix;

  return encode_object(object);
}

inline auto FastCompressor::encode_object(glz::generic::object_t const& object) -> detail::result<std::string> {
  auto encoded = std::string{"o|"};
  encoded += cached_schema_key_;
  for (auto const& [key, child] : object) {
    std::ignore = key;
    encoded.push_back('|');
    auto value_key = memory_.add_value(child, false, 1);
    if (!value_key) {
      return std::unexpected(std::move(value_key).error());
    }
    encoded += *value_key;
  }
  auto const root_key = memory_.get_value_key(std::move(encoded));
  return detail::write_compressed(memory_.values, root_key);
}

inline auto FastCompressor::reset() noexcept -> void {
  // コンテナを再利用してバケット再確保を避け、noexcept を保証する
  memory_.values.clear();
  memory_.value_cache.clear();
  memory_.schema_cache.clear();
  memory_.marker_prefix.clear();
  schema_snapshot_size_ = 0;
  ++schema_generation_;
  schema_cached_ = false;
  last_schema_hit_ = false;
  cached_keys_.clear();
  cached_schema_key_.clear();
  snapshot_value_cache_.clear();
  snapshot_schema_cache_.clear();
}

inline auto FastCompressor::keys_match_schema(glz::generic::object_t const& object) const -> bool {
  if (object.size() != cached_keys_.size()) {
    return false;
  }
  size_t index = 0;
  for (auto const& [key, _] : object) {
    std::ignore = _;
    if (key != cached_keys_[index]) {
      return false;
    }
    ++index;
  }
  return true;
}

/**
 * @brief 同一キー集合のJSONを高速にcrushするクラス。
 *
 * 初回crush呼び出し時に辞書（パターン→置換文字のペアリスト）を構築し、
 * 2回目以降は辞書を再利用して O(N) で crush を行う。
 * 出力は try_uncrush() で復元できる JSONCrush 互換形式。
 */
class FastCrusher {
public:
  /** @brief テンプレートJSONで辞書を事前構築する（任意。省略時は初回 try_crush() で構築） */
  [[nodiscard]] auto warm_up(std::string_view template_json) -> Result<void>;

  /** @brief crush する。warm_up() 済みか初回呼び出し後は辞書を再利用する。 */
  [[nodiscard]] auto try_crush(std::string_view input) -> Result<std::string>;

  /** @brief 通常の try_uncrush() に委譲する（互換性のためメンバ関数として提供） */
  [[nodiscard]] auto try_uncrush(std::string_view input) const -> Result<std::string>;

  /** @brief 辞書キャッシュをリセットする */
  auto reset() noexcept -> void;

private:
  /** @brief 辞書の1エントリ（パターンと置換文字のペア） */
  struct DictEntry {
    std::u16string pattern;
    char16_t replacement_char{};
  };

  std::vector<DictEntry> dictionary_{};
  bool dictionary_built_{false};

  /** @brief 通常の crush ルーチンで辞書を構築し、初回 crush 結果を返す */
  auto build_dictionary(std::string_view template_json) -> Result<std::string>;

  /** @brief 辞書を入力文字列に適用する */
  [[nodiscard]] auto apply_dictionary(std::u16string string) const -> detail::result<std::string>;
};

// --- FastCrusher 実装 ---

inline auto FastCrusher::warm_up(std::string_view template_json) -> Result<void> {
  if (template_json.size() > detail::kMaxCrushInputSize) {
    return detail::err("Crush input size limit exceeded");
  }
  reset();
  auto result = build_dictionary(template_json);
  if (!result) {
    return std::unexpected(std::move(result).error());
  }
  return {};
}

inline auto FastCrusher::try_crush(std::string_view input) -> Result<std::string> {
  if (detail::contains_crush_delimiter(input)) {
    return detail::err("Input contains reserved delimiter U+0001");
  }
  if (input.size() > detail::kMaxCrushInputSize) {
    return detail::err("Crush input size limit exceeded");
  }
  if (!dictionary_built_) {
    reset();
    return build_dictionary(input);
  }

  auto string_result = detail::utf8_to_utf16(input);
  if (!string_result) {
    return std::unexpected(std::move(string_result).error());
  }
  auto string = std::move(*string_result);
  string = detail::json_crush_swap(string);

  return apply_dictionary(std::move(string));
}

inline auto FastCrusher::try_uncrush(std::string_view input) const -> Result<std::string> {
  return yase_json::try_uncrush(input);
}

inline auto FastCrusher::reset() noexcept -> void {
  dictionary_.clear();
  dictionary_built_ = false;
}

inline auto FastCrusher::build_dictionary(std::string_view template_json) -> Result<std::string> {
  if (detail::contains_crush_delimiter(template_json)) {
    return detail::err("Input contains reserved delimiter U+0001");
  }
  if (template_json.size() > detail::kMaxCrushInputSize) {
    return detail::err("Crush input size limit exceeded");
  }
  auto string_result = detail::utf8_to_utf16(template_json);
  if (!string_result) {
    return std::unexpected(std::move(string_result).error());
  }
  auto string = std::move(*string_result);
  string = detail::json_crush_swap(string);

  auto crushed = detail::run_greedy_loop(
    std::move(string), 50,
    [this](std::u16string const& pattern, char16_t const replace_char) {
      dictionary_.push_back({pattern, replace_char});
    }
  );
  dictionary_built_ = true;

  auto output = std::move(crushed.crushed);
  if (!crushed.split.empty()) {
    output.push_back(detail::JSON_CRUSH_DELIMITER);
    output += crushed.split;
  }
  output.push_back(u'_');
  return detail::utf16_to_utf8(output);
}

inline auto FastCrusher::apply_dictionary(std::u16string string) const -> detail::result<std::string> {
  // split 文字列を構築（先頭に挿入する順序で作成）
  auto split_string = std::u16string{};

  // 辞書の各エントリを順に適用。置換文字が入力に自然に含まれる場合は
  // uncrush の区切り文字と衝突して復元が破損するため、そのエントリをスキップする
  // 復元可能性を優先してエントリ単位でスキップする。
  for (auto const& entry : dictionary_) {
    if (entry.pattern.size() < 2 || string.find(entry.replacement_char) != std::u16string::npos) {
      continue;
    }
    auto count = size_t{0};
    for (auto pos = string.find(entry.pattern); pos != std::u16string::npos;
         pos = string.find(entry.pattern, pos + entry.pattern.size())) {
      ++count;
    }
    if (count == 0 || count * (entry.pattern.size() - 1) <= entry.pattern.size() + 2) {
      continue;
    }
    string = detail::replace_all_with_char<char16_t>(
      std::u16string_view{string}, entry.pattern, entry.replacement_char
    );
    string.push_back(entry.replacement_char);
    string.append(entry.pattern);
    // 標準の crush と同一の順序で split 文字列を構築
    split_string.insert(split_string.begin(), entry.replacement_char);
  }

  // split 文字列を付加
  if (!split_string.empty()) {
    string.push_back(detail::JSON_CRUSH_DELIMITER);
    string += split_string;
  }

  // 末尾に '_' を追加
  string.push_back(u'_');

  return detail::utf16_to_utf8(string);
}

} // namespace yase_json
