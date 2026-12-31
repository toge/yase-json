#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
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

  std::vector<std::string> target_fields_{};
  bool is_selective_{false};

  /** @brief スキーマキャッシュと内部状態を消去する（世代番号は増やさない） */
  auto clear_state() noexcept -> void;

  /** @brief オブジェクトのキーがスキーマと一致するか確認する */
  auto keys_match_schema(glz::generic::object_t const& object) const -> bool;

  /** @brief スキーマスナップショット以降の動的エントリのみを巻き戻す */
  auto restore_schema_snapshot() -> void;

  /** @brief 学習済みスキーマキーを使ってトップレベルオブジェクトをエンコードする */
  auto encode_object(glz::generic::object_t const& object) -> detail::result<std::string>;
};

/**
 * @brief コンパイル時に固定したフィールド集合で圧縮する FastCompressor
 * @tparam Fields 圧縮対象として残すフィールド名
 */
template<FixedString... Fields>
class StaticFastCompressor : private FastCompressor {
public:
  /// @brief テンプレート引数のフィールド集合を選択対象として設定する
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
  auto data_result = detail::parse_json_document(prepared->view(json_str));
  if (!data_result) {
    return std::unexpected(std::move(data_result).error());
  }
  auto data = std::move(*data_result);

  // オブジェクト以外の入力は通常の compress に委譲
  if (!data.is_object()) {
    return detail::compress_generic(data, prepared->marker_prefix, json_str.size());
  }

  // フィールド選択が有効な場合、オブジェクトをフィルタリング
  if (is_selective_) {
    auto& original_object = data.get<glz::generic::object_t>();
    auto filtered_object = glz::generic::object_t{};
    for (auto const& field : target_fields_) {
      if (filtered_object.contains(field)) {
        continue;
      }
      if (auto const it = original_object.find(field); it != original_object.end()) {
        filtered_object.emplace(field, std::move(it->second));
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
    memory_.reserve_for_input(json_str.size());
    memory_.marker_prefix = prepared->marker_prefix;

    // スキーマ関連のエントリのみを登録してスナップショット境界を記録
    cached_keys_.clear();
    cached_keys_.reserve(object.size());
    for (auto const& [key, _] : object) {
      std::ignore = _;
      cached_keys_.emplace_back(key);
    }
    cached_schema_key_ = memory_.get_schema(cached_keys_);
    schema_snapshot_size_ = memory_.values.size();
    auto encoded = encode_object(object);
    if (!encoded) {
      clear_state();
      return encoded;
    }
    schema_cached_ = true;
    return encoded;
  }

  // 2回目以降: スナップショット以降の追加分のみ巻き戻して値部分をエンコード
  restore_schema_snapshot();
  memory_.marker_prefix = prepared->marker_prefix;

  auto encoded = encode_object(object);
  if (!encoded) {
    restore_schema_snapshot();
    return encoded;
  }
  last_schema_hit_ = true;
  return encoded;
}

inline auto FastCompressor::restore_schema_snapshot() -> void {
  for (auto i = schema_snapshot_size_; i < memory_.values.size(); ++i) {
    if (auto const it = memory_.value_cache.find(std::string_view{memory_.values[i]});
        it != memory_.value_cache.end()) {
      memory_.value_cache.erase(it);
    }
  }
  memory_.values.resize(schema_snapshot_size_);
  if (memory_.schema_cache.size() > 1) {
    for (auto it = memory_.schema_cache.begin(); it != memory_.schema_cache.end();) {
      if (it->second != cached_schema_key_) {
        it = memory_.schema_cache.erase(it);
      } else {
        ++it;
      }
    }
  }
}

inline auto FastCompressor::encode_object(glz::generic::object_t const& object) -> detail::result<std::string> {
  auto encoded = std::string{};
  encoded.reserve(object.size() * 4 + cached_schema_key_.size() + 4);
  encoded += "o|";
  encoded += cached_schema_key_;
  for (auto const& [key, child] : object) {
    std::ignore = key;
    encoded.push_back('|');
    auto res = memory_.add_value_into(child, encoded, false, 1);
    if (!res) {
      return std::unexpected(std::move(res).error());
    }
  }
  auto const root_key = memory_.get_value_key(std::move(encoded));
  return detail::write_compressed(memory_.values, root_key);
}

inline auto FastCompressor::clear_state() noexcept -> void {
  // コンテナを再利用してバケット再確保を避け、noexcept を保証する
  memory_.values.clear();
  memory_.value_cache.clear();
  memory_.schema_cache.clear();
  memory_.marker_prefix.clear();
  schema_snapshot_size_ = 0;
  schema_cached_ = false;
  last_schema_hit_ = false;
  cached_keys_.clear();
  cached_schema_key_.clear();
}

inline auto FastCompressor::reset() noexcept -> void {
  clear_state();
  ++schema_generation_;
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
  auto result = build_dictionary(template_json);
  if (!result) {
    return std::unexpected(std::move(result).error());
  }
  return {};
}

inline auto FastCrusher::try_crush(std::string_view input) -> Result<std::string> {
  if (!dictionary_built_) {
    return build_dictionary(input);
  }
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

  auto next_dictionary = std::vector<DictEntry>{};
  auto crushed = detail::run_greedy_loop(
    std::move(string), 50,
    [&next_dictionary](std::u16string const& pattern, char16_t const replace_char) {
      next_dictionary.push_back({pattern, replace_char});
    }
  );

  auto output = std::move(crushed.crushed);
  if (!crushed.split.empty()) {
    output.push_back(detail::JSON_CRUSH_DELIMITER);
    output += crushed.split;
  }
  output.push_back(u'_');
  auto utf8 = detail::utf16_to_utf8(output);
  if (!utf8) {
    return utf8;
  }
  dictionary_ = std::move(next_dictionary);
  dictionary_built_ = true;
  return utf8;
}

inline auto FastCrusher::apply_dictionary(std::u16string string) const -> detail::result<std::string> {
  // U+0000..U+00FF の出現ビットテーブルを 1 パスで構築（置換文字の衝突判定を O(1) 化）
  auto present = std::array<uint8_t, 256>{};
  for (auto const ch : string) {
    if (ch < 256) {
      present[static_cast<size_t>(ch)] = 1;
    }
  }

  auto split_chars = std::u16string{};
  split_chars.reserve(dictionary_.size());
  auto match_positions = std::vector<size_t>{};
  auto scratch = std::u16string{};

  // 辞書の各エントリを順に適用。置換文字が入力に自然に含まれる場合は
  // uncrush の区切り文字と衝突して復元が破損するため、エントリ単位でスキップする。
  for (auto const& entry : dictionary_) {
    auto const pat_len = entry.pattern.size();
    if (pat_len < 2) {
      continue;
    }
    if (entry.replacement_char < 256) {
      if (present[static_cast<size_t>(entry.replacement_char)] != 0) {
        continue;
      }
    } else if (string.find(entry.replacement_char) != std::u16string::npos) {
      continue;
    }
    if ((entry.pattern.front() < 256 && present[static_cast<size_t>(entry.pattern.front())] == 0) ||
        (entry.pattern.back() < 256 && present[static_cast<size_t>(entry.pattern.back())] == 0)) {
      continue;
    }

    match_positions.clear();
    for (auto pos = string.find(entry.pattern); pos != std::u16string::npos;
         pos = string.find(entry.pattern, pos + pat_len)) {
      match_positions.push_back(pos);
    }
    auto const count = match_positions.size();
    if (count == 0 || count * (pat_len - 1) <= pat_len + 2) {
      continue;
    }

    auto const new_size = string.size() - count * (pat_len - 1) + 1 + pat_len;
    scratch.clear();
    scratch.reserve(new_size);
    auto cursor = size_t{0};
    for (auto const pos : match_positions) {
      scratch.append(string.data() + cursor, pos - cursor);
      scratch.push_back(entry.replacement_char);
      cursor = pos + pat_len;
    }
    scratch.append(string.data() + cursor, string.size() - cursor);
    scratch.push_back(entry.replacement_char);
    scratch.append(entry.pattern);
    string.swap(scratch);

    if (entry.replacement_char < 256) {
      present[static_cast<size_t>(entry.replacement_char)] = 1;
    }
    split_chars.push_back(entry.replacement_char);
  }

  // 標準の crush と同一の順序（逆順）で split 文字列を付加
  if (!split_chars.empty()) {
    string.push_back(detail::JSON_CRUSH_DELIMITER);
    for (auto it = split_chars.rbegin(); it != split_chars.rend(); ++it) {
      string.push_back(*it);
    }
  }

  // 末尾に '_' を追加
  string.push_back(u'_');

  return detail::utf16_to_utf8(string);
}

} // namespace yase_json
