#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "yase-json/detail/crush_common.hpp"
#include "yase-json/detail/json_compress_common.hpp"
#include "yase-json/fixed_string.hpp"

namespace yase_json::ct {

namespace detail {

using yase_json::detail::append_utf8;
using yase_json::detail::ConstevalOutputBuffer;
using yase_json::detail::count_delimiters;
using yase_json::detail::encode_string;
using yase_json::detail::from_base62;
using yase_json::detail::int_str_to_s;
using yase_json::detail::kMaxBase62DecimalDigits;
using yase_json::detail::kMaxBase62Digits;
using yase_json::detail::kMaxConstevalOutputSize;
using yase_json::detail::kMaxDecompressedBytes;
using yase_json::detail::kMaxDecompressedNodes;
using yase_json::detail::kMaxDepth;
using yase_json::detail::make_schema_signature;
using yase_json::detail::number_decode_cost;
using yase_json::detail::reverse_string;
using yase_json::detail::s_to_int_str;
using yase_json::detail::string_from_view;
using yase_json::detail::to_base62;

/// @brief キー重複判定を線形探索からハッシュ索引へ切り替える要素数
inline constexpr auto kLinearKeyLimit = size_t{16};

/**
 * @brief consteval compress / decompress の失敗通知
 * @param message 診断メッセージ
 * @note 非 constexpr 関数の呼び出しなので、定数評価中はコンパイルエラーになる
 */
[[noreturn]] inline void consteval_compress_fail(char const* message) noexcept {
  (void)message;
  std::abort();
}

/// @brief 文字列ビュー内の文字位置を線形探索する（NTTP 配列上の constexpr find 互換用）
constexpr auto find_char(std::string_view const sv, char const ch, size_t const start = 0) noexcept -> size_t {
  for (size_t i = start; i < sv.size(); ++i) {
    if (sv[i] == ch) {
      return i;
    }
  }
  return std::string_view::npos;
}

/// @brief 文字列ビューの部分区間を安全に追記する（NTTP ポインタ上の constexpr append 互換用）
constexpr auto append_span(std::string& output, std::string_view const sv, size_t const offset,
                           size_t const len) -> void {
  if (len == 0) {
    return;
  }
  if consteval {
    output.reserve(output.size() + len);
    for (size_t i = 0; i < len; ++i) {
      output.push_back(sv[offset + i]);
    }
  } else {
    output.append(sv.data() + offset, len);
  }
}

/// @brief 文字列の FNV-1a 64-bit ハッシュを計算する
constexpr auto fnv1a_hash(std::string_view const key) noexcept -> uint64_t {
  auto value = uint64_t{14695981039346656037ull};
  for (auto const raw : key) {
    value ^= static_cast<unsigned char>(raw);
    value *= uint64_t{1099511628211ull};
  }
  return value;
}

/// @brief アロケーションなしで UTF-8 の妥当性を厳密検証する
constexpr auto validate_utf8(std::string_view const input) noexcept -> bool {
  auto const size = input.size();
  auto i = size_t{0};
  while (i < size) {
    auto const lead = static_cast<unsigned char>(input[i]);
    if (lead <= 0x7F) {
      ++i;
      continue;
    }
    if ((lead & 0xE0) == 0xC0) {
      if (lead < 0xC2 || i + 1 >= size) {
        return false;
      }
      auto const b1 = static_cast<unsigned char>(input[i + 1]);
      if ((b1 & 0xC0) != 0x80) {
        return false;
      }
      i += 2;
      continue;
    }
    if ((lead & 0xF0) == 0xE0) {
      if (i + 2 >= size) {
        return false;
      }
      auto const b1 = static_cast<unsigned char>(input[i + 1]);
      auto const b2 = static_cast<unsigned char>(input[i + 2]);
      if ((b1 & 0xC0) != 0x80 || (b2 & 0xC0) != 0x80) {
        return false;
      }
      if (lead == 0xE0 && b1 < 0xA0) {
        return false;
      }
      if (lead == 0xED && b1 >= 0xA0) {
        return false;
      }
      i += 3;
      continue;
    }
    if ((lead & 0xF8) == 0xF0) {
      if (lead > 0xF4 || i + 3 >= size) {
        return false;
      }
      auto const b1 = static_cast<unsigned char>(input[i + 1]);
      auto const b2 = static_cast<unsigned char>(input[i + 2]);
      auto const b3 = static_cast<unsigned char>(input[i + 3]);
      if ((b1 & 0xC0) != 0x80 || (b2 & 0xC0) != 0x80 || (b3 & 0xC0) != 0x80) {
        return false;
      }
      if (lead == 0xF0 && b1 < 0x90) {
        return false;
      }
      if (lead == 0xF4 && b1 >= 0x90) {
        return false;
      }
      i += 4;
      continue;
    }
    return false;
  }
  return true;
}

/// @brief 多数のオブジェクトキーを O(1) で重複判定するための遅延ハッシュ索引
struct ObjectKeyIndex {
  std::vector<size_t> slots{};
  std::vector<uint64_t> hashes{};

  /**
   * @brief キー一覧からハッシュ索引を構築する
   * @param keys 登録するキー一覧
   */
  constexpr auto build(std::vector<std::string> const& keys) -> void {
    auto capacity = size_t{64};
    while (capacity < keys.size() * 2) {
      capacity *= 2;
    }
    slots.assign(capacity, 0);
    hashes.resize(keys.size());
    auto const mask = capacity - 1;
    for (size_t i = 0; i < keys.size(); ++i) {
      auto const h = fnv1a_hash(keys[i]);
      hashes[i] = h;
      auto idx = static_cast<size_t>(h) & mask;
      while (slots[idx] != 0) {
        idx = (idx + 1) & mask;
      }
      slots[idx] = i + 1;
    }
  }

  /**
   * @brief ハッシュ索引のスロット表を再構築する
   * @param new_capacity 新しいスロット数
   */
  constexpr auto rehash(size_t const new_capacity) -> void {
    slots.assign(new_capacity, 0);
    auto const mask = new_capacity - 1;
    for (size_t i = 0; i < hashes.size(); ++i) {
      auto idx = static_cast<size_t>(hashes[i]) & mask;
      while (slots[idx] != 0) {
        idx = (idx + 1) & mask;
      }
      slots[idx] = i + 1;
    }
  }

  /// @brief 既存キーのインデックスを返す（未登録なら keys.size()）
  constexpr auto find_or_prepare(std::vector<std::string> const& keys, std::string_view const key,
                                 uint64_t& out_hash) -> size_t {
    if (slots.empty()) {
      if (keys.size() < kLinearKeyLimit) {
        for (size_t i = 0; i < keys.size(); ++i) {
          if (keys[i] == key) {
            return i;
          }
        }
        return keys.size();
      }
      build(keys);
    }
    out_hash = fnv1a_hash(key);
    auto const mask = slots.size() - 1;
    auto idx = static_cast<size_t>(out_hash) & mask;
    while (slots[idx] != 0) {
      auto const existing = slots[idx] - 1;
      if (hashes[existing] == out_hash && keys[existing] == key) {
        return existing;
      }
      idx = (idx + 1) & mask;
    }
    return keys.size();
  }

  /// @brief 末尾に追加された新キーをハッシュ索引へ登録する
  constexpr auto record_inserted(size_t const new_index, uint64_t const h) -> void {
    if (slots.empty()) {
      return;
    }
    hashes.push_back(h);
    if ((hashes.size() + 1) * 2 > slots.size()) {
      rehash(slots.size() * 2);
      return;
    }
    auto const mask = slots.size() - 1;
    auto idx = static_cast<size_t>(h) & mask;
    while (slots[idx] != 0) {
      idx = (idx + 1) & mask;
    }
    slots[idx] = new_index + 1;
  }
};

/// @brief consteval 用の簡易 JSON 値
struct JsonValue {
  /// @brief JSON 値の種別
  enum class Kind {
    Null,
    Bool,
    Number,
    String,
    Array,
    Object,
  };

  Kind kind = Kind::Null;
  bool boolean = false;
  /// @brief 文字列値または数値リテラル
  std::string text;
  /// @brief 配列要素またはオブジェクト子ノードのインデックス
  std::vector<size_t> children;
  /// @brief オブジェクトのキー一覧
  std::vector<std::string> keys;
};

/// @brief consteval 用のインデックスベース JSON ドキュメント
struct JsonDocument {
  std::vector<JsonValue> nodes;
};

/// @brief パース結果のドキュメントとルートノード番号
struct ParsedJson {
  JsonDocument doc;
  size_t root = 0;
};

/**
 * @brief ドキュメントへノードを追加し、そのインデックスを返す
 * @param doc 追加先のドキュメント
 * @param value 追加するノード
 * @return 追加したノードのインデックス
 */
constexpr auto append_node(JsonDocument& doc, JsonValue&& value) -> size_t {
  doc.nodes.push_back(std::move(value));
  return doc.nodes.size() - 1;
}

/**
 * @brief 仮数部（整数部と小数部）を閾値と辞書順比較する
 * @param first 仮数の先頭部分
 * @param second 仮数の後続部分
 * @param threshold 比較対象の閾値
 * @return 負なら閾値未満、0 なら等しい、正なら閾値超え
 */
constexpr auto compare_significand_parts(std::string_view const first, std::string_view const second,
                                         std::string_view const threshold) noexcept -> int {
  auto const total = first.size() + second.size();
  auto const length = total > threshold.size() ? total : threshold.size();
  for (size_t i = 0; i < length; ++i) {
    auto const digit = i < first.size() ? first[i] : (i < total ? second[i - first.size()] : '0');
    auto const expected = i < threshold.size() ? threshold[i] : '0';
    if (digit < expected) {
      return -1;
    }
    if (digit > expected) {
      return 1;
    }
  }
  return 0;
}

/**
 * @brief 数値リテラルが double の表現範囲に収まるか検証する
 * @param number 数値リテラル
 * @return 範囲内なら true
 */
constexpr auto validate_double_range(std::string_view const number) noexcept -> bool {
  auto remaining = number;
  if (!remaining.empty() && remaining.front() == '-') {
    remaining.remove_prefix(1);
  }

  auto exp_pos = std::string_view::npos;
  for (size_t i = 0; i < remaining.size(); ++i) {
    if (remaining[i] == 'e' || remaining[i] == 'E') {
      exp_pos = i;
      break;
    }
  }
  auto const mantissa = exp_pos == std::string_view::npos ? remaining : remaining.substr(0, exp_pos);
  auto exponent = int64_t{0};
  if (exp_pos != std::string_view::npos) {
    auto exp = remaining.substr(exp_pos + 1);
    auto negative_exp = false;
    if (!exp.empty() && (exp.front() == '+' || exp.front() == '-')) {
      negative_exp = exp.front() == '-';
      exp.remove_prefix(1);
    }
    for (auto const c : exp) {
      if (c < '0' || c > '9') {
        return false;
      }
      if (exponent < 1'000'000) {
        exponent = exponent * 10 + (c - '0');
        if (exponent > 1'000'000) {
          exponent = 1'000'000;
        }
      }
    }
    if (negative_exp) {
      exponent = -exponent;
    }
  }

  auto const dot = find_char(mantissa, '.');
  auto const integer = dot == std::string_view::npos ? mantissa : mantissa.substr(0, dot);
  auto const fraction = dot == std::string_view::npos ? std::string_view{} : mantissa.substr(dot + 1);

  auto integer_pos = size_t{0};
  while (integer_pos < integer.size() && integer[integer_pos] == '0') {
    ++integer_pos;
  }

  auto first_part = std::string_view{};
  auto second_part = std::string_view{};
  auto base_exponent = int64_t{0};
  if (integer_pos < integer.size()) {
    base_exponent = static_cast<int64_t>(integer.size() - 1 - integer_pos);
    first_part = integer.substr(integer_pos);
    second_part = fraction;
  } else {
    auto fraction_pos = size_t{0};
    while (fraction_pos < fraction.size() && fraction[fraction_pos] == '0') {
      ++fraction_pos;
    }
    if (fraction_pos == fraction.size()) {
      return true;
    }
    base_exponent = -static_cast<int64_t>(fraction_pos + 1);
    first_part = fraction.substr(fraction_pos);
  }

  auto const total_exponent = base_exponent + exponent;
  if (total_exponent > 308) {
    return false;
  }
  if (total_exponent == 308) {
    return compare_significand_parts(first_part, second_part, "17976931348623158079") <= 0;
  }
  return true;
}

/// @brief consteval 用の再帰下降 JSON パーサー
struct JsonParser {
  std::string_view input;
  size_t pos = 0;
  JsonDocument doc;

  /// @brief 現在位置から続く空白文字を読み飛ばす
  constexpr auto skip_whitespace() noexcept -> void {
    while (pos < input.size()) {
      auto const c = input[pos];
      if (c != ' ' && c != '\t' && c != '\n' && c != '\r') {
        break;
      }
      ++pos;
    }
  }

  /**
   * @brief 4 桁の 16 進数エスケープを読み取る
   * @return 読み取った 16bit 値
   */
  constexpr auto parse_hex4() -> uint32_t {
    auto value = uint32_t{0};
    for (int i = 0; i < 4; ++i) {
      if (pos >= input.size()) {
        consteval_compress_fail("yase-json: consteval: invalid JSON unicode escape");
      }
      auto const c = input[pos++];
      auto digit = uint32_t{0};
      if (c >= '0' && c <= '9') {
        digit = static_cast<uint32_t>(c - '0');
      } else if (c >= 'a' && c <= 'f') {
        digit = static_cast<uint32_t>(c - 'a' + 10);
      } else if (c >= 'A' && c <= 'F') {
        digit = static_cast<uint32_t>(c - 'A' + 10);
      } else {
        consteval_compress_fail("yase-json: consteval: invalid JSON unicode escape");
      }
      value = value * 16 + digit;
    }
    return value;
  }

  /**
   * @brief JSON 文字列リテラルを読み取ってデコードする
   * @return デコードした文字列
   */
  constexpr auto parse_string() -> std::string {
    if (pos >= input.size() || input[pos] != '"') {
      consteval_compress_fail("yase-json: consteval: expected JSON string");
    }
    ++pos;
    auto output = std::string{};
    auto chunk_start = pos;
    while (pos < input.size()) {
      auto const c = static_cast<unsigned char>(input[pos]);
      if (c >= 0x20 && c != '"' && c != '\\') {
        ++pos;
        continue;
      }
      if (c == '"') {
        auto const chunk_len = pos - chunk_start;
        ++pos;
        if (output.empty()) {
          return string_from_view(input.substr(chunk_start, chunk_len));
        }
        if (chunk_len > 0) {
          append_span(output, input, chunk_start, chunk_len);
        }
        return output;
      }
      if (c == '\\') {
        if (pos > chunk_start) {
          append_span(output, input, chunk_start, pos - chunk_start);
        }
        ++pos;
        if (pos >= input.size()) {
          consteval_compress_fail("yase-json: consteval: unterminated JSON escape");
        }
        auto const escape = input[pos++];
        switch (escape) {
          case '"': output.push_back('"'); break;
          case '\\': output.push_back('\\'); break;
          case '/': output.push_back('/'); break;
          case 'b': output.push_back('\b'); break;
          case 'f': output.push_back('\f'); break;
          case 'n': output.push_back('\n'); break;
          case 'r': output.push_back('\r'); break;
          case 't': output.push_back('\t'); break;
          case 'u': {
            auto code_point = parse_hex4();
            if (code_point >= 0xD800 && code_point <= 0xDBFF) {
              if (pos + 1 >= input.size() || input[pos] != '\\' || input[pos + 1] != 'u') {
                consteval_compress_fail("yase-json: consteval: invalid JSON surrogate pair");
              }
              pos += 2;
              auto const low = parse_hex4();
              if (low < 0xDC00 || low > 0xDFFF) {
                consteval_compress_fail("yase-json: consteval: invalid JSON surrogate pair");
              }
              code_point = 0x10000 + ((code_point - 0xD800) << 10) + (low - 0xDC00);
            } else if (code_point >= 0xDC00 && code_point <= 0xDFFF) {
              consteval_compress_fail("yase-json: consteval: invalid JSON surrogate pair");
            }
            append_utf8(output, code_point);
            break;
          }
          default:
            consteval_compress_fail("yase-json: consteval: invalid JSON escape");
        }
        chunk_start = pos;
      } else {
        consteval_compress_fail("yase-json: consteval: unescaped JSON control character");
      }
    }
    consteval_compress_fail("yase-json: consteval: unterminated JSON string");
  }

  /**
   * @brief JSON 数値リテラルを読み取り、範囲を検証して返す
   * @return 数値リテラル文字列
   */
  constexpr auto parse_number_lexeme() -> std::string {
    auto const start = pos;
    if (pos < input.size() && input[pos] == '-') {
      ++pos;
    }
    if (pos >= input.size()) {
      consteval_compress_fail("yase-json: consteval: invalid JSON number");
    }
    if (input[pos] == '0') {
      ++pos;
      if (pos < input.size() && input[pos] >= '0' && input[pos] <= '9') {
        consteval_compress_fail("yase-json: consteval: invalid JSON number");
      }
    } else if (input[pos] >= '1' && input[pos] <= '9') {
      while (pos < input.size() && input[pos] >= '0' && input[pos] <= '9') {
        ++pos;
      }
    } else {
      consteval_compress_fail("yase-json: consteval: invalid JSON number");
    }

    if (pos < input.size() && input[pos] == '.') {
      ++pos;
      if (pos >= input.size() || input[pos] < '0' || input[pos] > '9') {
        consteval_compress_fail("yase-json: consteval: invalid JSON number");
      }
      while (pos < input.size() && input[pos] >= '0' && input[pos] <= '9') {
        ++pos;
      }
    }
    if (pos < input.size() && (input[pos] == 'e' || input[pos] == 'E')) {
      ++pos;
      if (pos < input.size() && (input[pos] == '+' || input[pos] == '-')) {
        ++pos;
      }
      if (pos >= input.size() || input[pos] < '0' || input[pos] > '9') {
        consteval_compress_fail("yase-json: consteval: invalid JSON number");
      }
      while (pos < input.size() && input[pos] >= '0' && input[pos] <= '9') {
        ++pos;
      }
    }
    auto const lexeme_view = input.substr(start, pos - start);
    if (!validate_double_range(lexeme_view)) {
      consteval_compress_fail("yase-json: consteval: JSON number out of range");
    }
    return string_from_view(lexeme_view);
  }

  /**
   * @brief 現在位置に指定リテラルが続くか確認して読み進める
   * @param literal 比較するリテラル
   * @return 一致したら true
   */
  constexpr auto match_literal(std::string_view const literal) noexcept -> bool {
    if (input.substr(pos, literal.size()) != literal) {
      return false;
    }
    pos += literal.size();
    return true;
  }

  /**
   * @brief JSON 値を 1 つ読み取ってノードを追加する
   * @param depth 現在の入れ子の深さ
   * @return 追加したノードのインデックス
   */
  constexpr auto parse_value(size_t const depth) -> size_t {
    if (depth >= kMaxDepth) {
      consteval_compress_fail("yase-json: consteval: JSON depth limit exceeded");
    }
    skip_whitespace();
    if (pos >= input.size()) {
      consteval_compress_fail("yase-json: consteval: unexpected end of JSON");
    }

    auto const c = input[pos];
    if (c == 'n') {
      if (!match_literal("null")) {
        consteval_compress_fail("yase-json: consteval: invalid JSON literal");
      }
      auto node = JsonValue{};
      return append_node(doc, std::move(node));
    }
    if (c == 't') {
      if (!match_literal("true")) {
        consteval_compress_fail("yase-json: consteval: invalid JSON literal");
      }
      auto node = JsonValue{};
      node.kind = JsonValue::Kind::Bool;
      node.boolean = true;
      return append_node(doc, std::move(node));
    }
    if (c == 'f') {
      if (!match_literal("false")) {
        consteval_compress_fail("yase-json: consteval: invalid JSON literal");
      }
      auto node = JsonValue{};
      node.kind = JsonValue::Kind::Bool;
      node.boolean = false;
      return append_node(doc, std::move(node));
    }
    if (c == '"') {
      auto node = JsonValue{};
      node.kind = JsonValue::Kind::String;
      node.text = parse_string();
      return append_node(doc, std::move(node));
    }
    if (c == '-' || (c >= '0' && c <= '9')) {
      auto node = JsonValue{};
      node.kind = JsonValue::Kind::Number;
      node.text = parse_number_lexeme();
      return append_node(doc, std::move(node));
    }
    if (c == '[') {
      ++pos;
      auto children = std::vector<size_t>{};
      skip_whitespace();
      if (pos < input.size() && input[pos] == ']') {
        ++pos;
      } else {
        while (true) {
          children.push_back(parse_value(depth + 1));
          skip_whitespace();
          if (pos >= input.size()) {
            consteval_compress_fail("yase-json: consteval: unterminated JSON array");
          }
          if (input[pos] == ']') {
            ++pos;
            break;
          }
          if (input[pos] != ',') {
            consteval_compress_fail("yase-json: consteval: invalid JSON array");
          }
          ++pos;
        }
      }
      auto node = JsonValue{};
      node.kind = JsonValue::Kind::Array;
      node.children = std::move(children);
      return append_node(doc, std::move(node));
    }
    if (c == '{') {
      ++pos;
      auto keys = std::vector<std::string>{};
      auto children = std::vector<size_t>{};
      auto key_index = ObjectKeyIndex{};
      skip_whitespace();
      if (pos < input.size() && input[pos] == '}') {
        ++pos;
      } else {
        while (true) {
          skip_whitespace();
          auto key = parse_string();
          skip_whitespace();
          if (pos >= input.size() || input[pos] != ':') {
            consteval_compress_fail("yase-json: consteval: invalid JSON object");
          }
          ++pos;
          auto const child = parse_value(depth + 1);
          auto key_hash = uint64_t{0};
          auto const existing = key_index.find_or_prepare(keys, key, key_hash);
          if (existing < keys.size()) {
            children[existing] = child;
          } else {
            auto const new_idx = keys.size();
            keys.push_back(std::move(key));
            children.push_back(child);
            key_index.record_inserted(new_idx, key_hash);
          }
          skip_whitespace();
          if (pos >= input.size()) {
            consteval_compress_fail("yase-json: consteval: unterminated JSON object");
          }
          if (input[pos] == '}') {
            ++pos;
            break;
          }
          if (input[pos] != ',') {
            consteval_compress_fail("yase-json: consteval: invalid JSON object");
          }
          ++pos;
        }
      }
      auto node = JsonValue{};
      node.kind = JsonValue::Kind::Object;
      node.keys = std::move(keys);
      node.children = std::move(children);
      return append_node(doc, std::move(node));
    }
    consteval_compress_fail("yase-json: consteval: invalid JSON value");
  }
};

/**
 * @brief UTF-8 検証付きで JSON 文字列をパースする
 * @param input 入力 JSON 文字列
 * @return パース結果
 */
inline constexpr auto parse_json(std::string_view const input) -> ParsedJson {
  if (!validate_utf8(input)) {
    consteval_compress_fail("yase-json: consteval: invalid UTF-8 input");
  }
  auto parser = JsonParser{};
  parser.input = input;
  parser.skip_whitespace();
  auto const root = parser.parse_value(0);
  parser.skip_whitespace();
  if (parser.pos != input.size()) {
    consteval_compress_fail("yase-json: consteval: trailing characters after JSON");
  }
  return {std::move(parser.doc), root};
}

/**
 * @brief 文字列を JSON 文字列リテラルとして追記する
 * @param output 追記先の文字列
 * @param value 出力する文字列
 */
constexpr auto append_json_string(std::string& output, std::string_view const value) -> void {
  constexpr auto hex = std::string_view{"0123456789abcdef"};
  output.push_back('"');
  auto chunk_start = size_t{0};
  for (size_t i = 0; i < value.size(); ++i) {
    auto const c = static_cast<unsigned char>(value[i]);
    if (c >= 0x20 && c != '"' && c != '\\') {
      continue;
    }
    if (i > chunk_start) {
      append_span(output, value, chunk_start, i - chunk_start);
    }
    switch (c) {
      case '"': output += "\\\""; break;
      case '\\': output += "\\\\"; break;
      case '\b': output += "\\b"; break;
      case '\f': output += "\\f"; break;
      case '\n': output += "\\n"; break;
      case '\r': output += "\\r"; break;
      case '\t': output += "\\t"; break;
      default:
        output += "\\u00";
        output.push_back(hex[c >> 4]);
        output.push_back(hex[c & 0x0F]);
        break;
    }
    chunk_start = i + 1;
  }
  if (value.size() > chunk_start) {
    append_span(output, value, chunk_start, value.size() - chunk_start);
  }
  output.push_back('"');
}

/// @brief 文字列キーと値をハッシュ値付きで保持する定数評価用マップ
struct ConstexprStringMap {
  /// @brief 文字列キーと値のキャッシュエントリ
  struct Entry {
    uint64_t hash = 0;
    std::string key{};
    std::string value{};
    bool occupied = false;
  };

  std::vector<Entry> table{};
  size_t count = 0;

  /**
   * @brief キーに対応する値を検索する
   * @param key 検索するキー
   * @param h キーのハッシュ値
   * @return 値へのポインタ（未登録なら nullptr）
   */
  constexpr auto find(std::string_view const key, uint64_t const h) const noexcept -> std::string const* {
    if (table.empty()) {
      return nullptr;
    }
    auto const mask = table.size() - 1;
    auto index = static_cast<size_t>(h) & mask;
    while (table[index].occupied) {
      if (table[index].hash == h && table[index].key == key) {
        return &table[index].value;
      }
      index = (index + 1) & mask;
    }
    return nullptr;
  }

  /**
   * @brief キーと値を登録する（既存キーなら値を上書きする）
   * @param key 登録するキー
   * @param value 登録する値
   * @param h キーのハッシュ値
   */
  constexpr auto insert(std::string key, std::string value, uint64_t const h) -> void {
    if (table.empty()) {
      table.resize(16);
    } else if ((count + 1) * 2 > table.size()) {
      rehash(table.size() * 2);
    }
    auto const mask = table.size() - 1;
    auto index = static_cast<size_t>(h) & mask;
    while (table[index].occupied) {
      if (table[index].hash == h && table[index].key == key) {
        table[index].value = std::move(value);
        return;
      }
      index = (index + 1) & mask;
    }
    table[index].occupied = true;
    table[index].hash = h;
    table[index].key = std::move(key);
    table[index].value = std::move(value);
    ++count;
  }

  /**
   * @brief テーブルを指定サイズへ再構築する
   * @param new_size 新しいスロット数
   */
  constexpr auto rehash(size_t const new_size) -> void {
    auto old = std::move(table);
    table = std::vector<Entry>(new_size);
    count = 0;
    auto const mask = table.size() - 1;
    for (auto& entry : old) {
      if (!entry.occupied) {
        continue;
      }
      auto index = static_cast<size_t>(entry.hash) & mask;
      while (table[index].occupied) {
        index = (index + 1) & mask;
      }
      table[index] = std::move(entry);
      ++count;
    }
  }
};

/// @brief CompressionMemory::values のインデックスとハッシュ値を保持し、重複文字列コピーを避ける索引
struct ConstexprValueIndex {
  /// @brief 値テーブル内のインデックスとキーを保持するエントリ
  struct Entry {
    uint64_t hash = 0;
    size_t value_index = 0;
    std::string key{};
    bool occupied = false;
  };

  std::vector<Entry> table{};
  size_t count = 0;

  /**
   * @brief テーブルを指定サイズへ再構築する
   * @param new_size 新しいスロット数
   */
  constexpr auto rehash(size_t const new_size) -> void {
    auto old = std::move(table);
    table = std::vector<Entry>(new_size);
    count = 0;
    auto const mask = table.size() - 1;
    for (auto& entry : old) {
      if (!entry.occupied) {
        continue;
      }
      auto index = static_cast<size_t>(entry.hash) & mask;
      while (table[index].occupied) {
        index = (index + 1) & mask;
      }
      table[index] = std::move(entry);
      ++count;
    }
  }

  /**
   * @brief 値を値テーブルへ登録し、重複しないキーを返す
   * @param values 登録先の値テーブル
   * @param value 登録する値
   * @return 値に対応する base62 キー
   */
  constexpr auto get_or_insert(std::vector<std::string>& values, std::string value) -> std::string {
    auto const h = fnv1a_hash(value);
    if (table.empty()) {
      table.resize(16);
    } else if ((count + 1) * 2 > table.size()) {
      rehash(table.size() * 2);
    }
    auto const mask = table.size() - 1;
    auto index = static_cast<size_t>(h) & mask;
    while (table[index].occupied) {
      if (table[index].hash == h && values[table[index].value_index] == value) {
        return table[index].key;
      }
      index = (index + 1) & mask;
    }
    auto const value_idx = values.size();
    auto key = to_base62(value_idx);
    values.push_back(std::move(value));
    table[index].occupied = true;
    table[index].hash = h;
    table[index].value_index = value_idx;
    table[index].key = key;
    ++count;
    return key;
  }
};

/// @brief consteval 圧縮用の値テーブルとスキーマキャッシュ
struct CompressionMemory {
  std::vector<std::string> values;
  ConstexprValueIndex value_cache;
  ConstexprStringMap schema_cache;

  /**
   * @brief 値を値テーブルへ登録し、そのキーを返す
   * @param value 登録する値
   * @return 値テーブルのキー
   */
  constexpr auto get_value_key(std::string value) -> std::string {
    return value_cache.get_or_insert(values, std::move(value));
  }

  /**
   * @brief キー一覧をスキーマとして登録し、そのキーを返す
   * @param keys オブジェクトのキー一覧
   * @return スキーマのキー
   */
  constexpr auto get_schema(std::vector<std::string> const& keys) -> std::string {
    auto signature = make_schema_signature(keys);
    auto const sig_hash = fnv1a_hash(signature);
    if (auto const* cached = schema_cache.find(signature, sig_hash)) {
      return *cached;
    }

    auto encoded = std::string{};
    encoded.reserve(keys.size() * 3 + 2);
    encoded.push_back('a');
    for (auto const& key : keys) {
      encoded.push_back('|');
      encoded += get_value_key(encode_string(key));
    }
    if (encoded.size() == 1) {
      encoded.push_back('|');
    }

    auto const schema_key = get_value_key(std::move(encoded));
    schema_cache.insert(std::move(signature), schema_key, sig_hash);
    return schema_key;
  }
};

/**
 * @brief 10 進数字列の有効桁数（先頭ゼロを除く長さ）を返す
 * @param digits 対象の数字列
 * @return 有効桁数
 */
constexpr auto decimal_significant_digits(std::string_view digits) noexcept -> size_t {
  while (!digits.empty() && digits.front() == '0') {
    digits.remove_prefix(1);
  }
  return digits.size();
}

/**
 * @brief base62 エンコード文字列の実桁数を返す
 * @param encoded エンコード文字列
 * @return ':' 接頭辞を除いた長さ
 */
constexpr auto base62_digits_length(std::string_view encoded) noexcept -> size_t {
  if (!encoded.empty() && encoded.front() == ':') {
    encoded.remove_prefix(1);
  }
  return encoded.size();
}

/**
 * @brief 10 進成分の有効桁数が上限以内か検証する
 * @param digits 対象の数字列
 */
constexpr auto check_decimal_component_length(std::string_view digits) -> void {
  if (decimal_significant_digits(digits) > kMaxBase62DecimalDigits) {
    consteval_compress_fail("yase-json: ct::compress: number encoding too long");
  }
}

/**
 * @brief base62 成分の桁数が上限以内か検証する
 * @param encoded 対象のエンコード文字列
 */
constexpr auto check_encoded_component_length(std::string_view encoded) -> void {
  if (base62_digits_length(encoded) > kMaxBase62Digits) {
    consteval_compress_fail("yase-json: ct::compress: number encoding too long");
  }
}

/**
 * @brief 数値リテラルを compress-json の数値エンコードへ変換する
 * @param lexeme 数値リテラル
 * @param already_validated 範囲検証済みかどうか
 * @return "n|" 付きの数値エンコード
 */
constexpr auto encode_number_lexeme(std::string_view const lexeme, bool const already_validated = false)
  -> std::string {
  if (!already_validated && !validate_double_range(lexeme)) {
    consteval_compress_fail("yase-json: ct::compress: number out of range");
  }
  auto remaining = lexeme;
  auto negative = false;
  if (!remaining.empty() && remaining.front() == '-') {
    negative = true;
    remaining.remove_prefix(1);
  }

  auto exp_pos = find_char(remaining, 'e');
  if (exp_pos == std::string_view::npos) {
    exp_pos = find_char(remaining, 'E');
  }
  auto const mantissa = exp_pos == std::string_view::npos ? remaining : remaining.substr(0, exp_pos);
  auto const exp = exp_pos == std::string_view::npos ? std::string_view{} : remaining.substr(exp_pos + 1);

  auto const dot_pos = find_char(mantissa, '.');
  auto const integer = dot_pos == std::string_view::npos ? mantissa : mantissa.substr(0, dot_pos);
  auto frac = dot_pos == std::string_view::npos ? std::string_view{} : mantissa.substr(dot_pos + 1);
  if (frac.empty() && !exp.empty()) {
    frac = "0";
  }

  auto is_zero_digits = [](std::string_view const digits) noexcept {
    for (auto const c : digits) {
      if (c != '0') {
        return false;
      }
    }
    return true;
  };
  if (is_zero_digits(integer) && is_zero_digits(frac)) {
    return "n|0";
  }

  check_decimal_component_length(integer);
  auto encoded = int_str_to_s(integer);
  check_encoded_component_length(encoded);
  if (!frac.empty() || !exp.empty()) {
    auto reversed_frac = reverse_string(frac);
    check_decimal_component_length(reversed_frac);
    auto frac_encoded = int_str_to_s(reversed_frac);
    check_encoded_component_length(frac_encoded);
    encoded.push_back('.');
    encoded += frac_encoded;
  }
  if (!exp.empty()) {
    auto exponent = exp;
    encoded.push_back('.');
    if (exponent.front() == '-') {
      encoded.push_back('-');
      exponent.remove_prefix(1);
    } else if (exponent.front() == '+') {
      exponent.remove_prefix(1);
    }
    check_decimal_component_length(exponent);
    auto exponent_encoded = int_str_to_s(exponent);
    check_encoded_component_length(exponent_encoded);
    encoded += exponent_encoded;
  }

  auto result = std::string{};
  result.reserve(encoded.size() + (negative ? 3 : 2));
  result += "n|";
  if (negative) {
    result.push_back('-');
  }
  result += encoded;
  return result;
}

/**
 * @brief ドキュメント内のノードを圧縮してキー文字列を返す
 * @param doc 対象の JSON ドキュメント
 * @param index 圧縮対象ノードのインデックス
 * @param array_element 配列要素として null を "null" 扱いするか
 * @param depth 現在の入れ子の深さ
 * @param memory 圧縮先の値テーブルとキャッシュ
 * @return 圧縮後のキー
 */
constexpr auto add_value(JsonDocument const& doc, size_t const index, bool const array_element,
                         size_t const depth, CompressionMemory& memory) -> std::string {
  if (depth >= kMaxDepth) {
    consteval_compress_fail("yase-json: ct::compress: compression depth limit exceeded");
  }
  auto const& value = doc.nodes[index];
  switch (value.kind) {
    case JsonValue::Kind::Null:
      return array_element ? std::string{"_"} : std::string{};
    case JsonValue::Kind::Bool:
      return memory.get_value_key(value.boolean ? "b|T" : "b|F");
    case JsonValue::Kind::Number:
      return memory.get_value_key(encode_number_lexeme(value.text, true));
    case JsonValue::Kind::String:
      return memory.get_value_key(encode_string(value.text));
    case JsonValue::Kind::Array: {
      auto encoded = std::string{};
      encoded.reserve(value.children.size() * 3 + 2);
      encoded.push_back('a');
      for (auto const child : value.children) {
        encoded.push_back('|');
        encoded += add_value(doc, child, true, depth + 1, memory);
      }
      if (encoded.size() == 1) {
        encoded.push_back('|');
      }
      return memory.get_value_key(std::move(encoded));
    }
    case JsonValue::Kind::Object: {
      if (value.children.empty()) {
        return memory.get_value_key("o|");
      }
      auto encoded = std::string{};
      encoded.reserve(value.children.size() * 3 + 6);
      encoded += "o|";
      encoded += memory.get_schema(value.keys);
      for (auto const child : value.children) {
        encoded.push_back('|');
        encoded += add_value(doc, child, false, depth + 1, memory);
      }
      return memory.get_value_key(std::move(encoded));
    }
  }
  consteval_compress_fail("yase-json: ct::compress: unsupported JSON value");
}

/**
 * @brief 値テーブルとルートキーを圧縮 JSON 配列へシリアライズする
 * @param values 値テーブル
 * @param root_key ルートキー
 * @return 圧縮 JSON 文字列
 */
constexpr auto serialize_compressed(std::vector<std::string> const& values, std::string const& root_key)
  -> std::string {
  auto estimated = size_t{6} + root_key.size();
  for (auto const& val : values) {
    estimated += val.size() + 3;
  }
  auto output = std::string{};
  output.reserve(estimated);
  output += "[[";
  for (size_t i = 0; i < values.size(); ++i) {
    if (i != 0) {
      output.push_back(',');
    }
    append_json_string(output, values[i]);
  }
  output += "],";
  append_json_string(output, root_key);
  output.push_back(']');
  return output;
}

/**
 * @brief JSON 文字列をコンパイル時に構造圧縮して文字列で返す
 * @param input 入力 JSON 文字列
 * @return 圧縮結果文字列
 */
inline constexpr auto compress_to_string(std::string_view const input) -> std::string {
  auto const parsed = parse_json(input);
  auto memory = CompressionMemory{};
  auto const root_key = add_value(parsed.doc, parsed.root, false, 0, memory);
  return serialize_compressed(memory.values, root_key);
}

/// @brief 入力サイズに応じた最小上界の consteval 出力バッファ
template <size_t Capacity>
struct SizedConstevalOutputBuffer {
  std::array<char, Capacity> data{};
  size_t length = 0;
};

/// @brief ct::compress の出力サイズ上界を計算する
inline constexpr auto compress_output_buffer_capacity(size_t const input_size) noexcept -> size_t {
  if (input_size >= kMaxConstevalOutputSize / 8) {
    return kMaxConstevalOutputSize;
  }
  auto const bound = input_size * 8 + 128;
  return bound < kMaxConstevalOutputSize ? bound : kMaxConstevalOutputSize;
}

/**
 * @brief JSON 文字列をコンパイル時に構造圧縮して固定長バッファへ格納する
 * @tparam Input 入力 JSON の FixedString
 * @return 圧縮結果と長さ
 */
template <FixedString Input>
[[nodiscard]] consteval auto compress_to_buffer()
  -> SizedConstevalOutputBuffer<compress_output_buffer_capacity(Input.sv().size())> {
  auto const result = compress_to_string(Input.sv());
  auto out = SizedConstevalOutputBuffer<compress_output_buffer_capacity(Input.sv().size())>{};
  if (result.size() > out.data.size()) {
    consteval_compress_fail("yase-json: ct::compress: output exceeds internal buffer");
  }
  out.length = result.size();
  for (size_t i = 0; i < result.size(); ++i) {
    out.data[i] = result[i];
  }
  return out;
}

/**
 * @brief 圧縮数値表現を JSON 数値リテラルとして出力へ追記する
 * @param encoded "n|" 以降の数値エンコード
 * @param output 追記先（null の場合は検証のみ）
 */
constexpr auto decode_compressed_number_into(std::string_view const encoded, std::string* output) -> void {
  auto remaining = encoded;
  auto negative = false;
  if (!remaining.empty() && remaining.front() == '-') {
    negative = true;
    remaining.remove_prefix(1);
  }
  if (remaining.empty()) {
    consteval_compress_fail("yase-json: ct::decompress: invalid number");
  }

  auto const first_dot = find_char(remaining, '.');
  auto number = std::string{};
  if (first_dot == std::string_view::npos) {
    auto integer = s_to_int_str(remaining);
    if (!integer) {
      consteval_compress_fail("yase-json: ct::decompress: invalid number");
    }
    if (negative && *integer != "0") {
      number.push_back('-');
    }
    number += *integer;
  } else {
    auto integer = s_to_int_str(remaining.substr(0, first_dot));
    if (!integer) {
      consteval_compress_fail("yase-json: ct::decompress: invalid number");
    }
    auto const remainder = remaining.substr(first_dot + 1);
    auto const second_dot = find_char(remainder, '.');
    auto fraction = s_to_int_str(remainder.substr(0, second_dot));
    if (!fraction) {
      consteval_compress_fail("yase-json: ct::decompress: invalid number");
    }
    auto const is_zero = *integer == "0" && *fraction == "0";
    if (!is_zero) {
      if (negative) {
        number.push_back('-');
      }
      number += *integer;
      number.push_back('.');
      number += reverse_string(*fraction);
    }

    if (second_dot != std::string_view::npos) {
      auto exponent_part = remainder.substr(second_dot + 1);
      if (exponent_part.empty() || exponent_part == "-") {
        consteval_compress_fail("yase-json: ct::decompress: invalid number exponent");
      }
      auto const exponent_negative = exponent_part.front() == '-';
      auto exponent = s_to_int_str(exponent_negative ? exponent_part.substr(1) : exponent_part);
      if (!exponent) {
        consteval_compress_fail("yase-json: ct::decompress: invalid number exponent");
      }
      if (!is_zero) {
        number.push_back('e');
        if (exponent_negative) {
          number.push_back('-');
        }
        number += *exponent;
      }
    }
    if (is_zero) {
      if (output != nullptr) {
        output->push_back('0');
      }
      return;
    }
  }

  if (!validate_double_range(number)) {
    consteval_compress_fail("yase-json: ct::decompress: number out of range");
  }
  if (output != nullptr) {
    *output += number;
  }
}

/// @brief デコード済みオブジェクトスキーマのキャッシュエントリ
struct DecodedSchema {
  std::vector<std::string> json_key_prefixes{};
  std::vector<uint8_t> is_duplicate{};
  size_t extra_nodes = 0;
  size_t extra_bytes = 0;
};

/// @brief ct::decompress のストリーミング展開コンテキスト
struct DecompressContext {
  JsonDocument const& source;
  size_t values_index = 0;
  std::vector<size_t> schema_cache_slots{};
  std::vector<DecodedSchema> schemas{};
  size_t node_count = 0;
  size_t byte_count = 0;
};

/**
 * @brief 圧縮値キーを JSON 文字列として出力へ復元する
 * @param ctx ストリーミング展開コンテキスト
 * @param key 圧縮された値キー
 * @param depth 現在の入れ子の深さ
 * @param count_node この呼び出しでノード数を加算するか
 * @param output 出力先（null の場合は検証のみ）
 */
constexpr auto decode_node(DecompressContext& ctx, std::string_view const key, size_t const depth,
                           bool const count_node, std::string* output) -> void;

/**
 * @brief 展開バイト数に上限チェック付きで加算する
 * @param byte_count 現在の展開バイト数
 * @param amount 加算するバイト数
 */
constexpr auto add_decoded_bytes(size_t& byte_count, size_t const amount) -> void {
  if (amount > kMaxDecompressedBytes - byte_count) {
    consteval_compress_fail("yase-json: ct::decompress: byte limit exceeded");
  }
  byte_count += amount;
}

/**
 * @brief 展開ノード数に上限チェック付きで加算する
 * @param node_count 現在のノード数
 * @param amount 加算するノード数
 */
constexpr auto add_decoded_nodes(size_t& node_count, size_t const amount) -> void {
  if (amount > kMaxDecompressedNodes - node_count) {
    consteval_compress_fail("yase-json: ct::decompress: node limit exceeded");
  }
  node_count += amount;
}

/**
 * @brief 圧縮された配列表現を JSON 文字列へ復元する
 * @param ctx ストリーミング展開コンテキスト
 * @param encoded "a|" 形式の配列エンコード
 * @param depth 現在の入れ子の深さ
 * @param output 出力先（null の場合は検証のみ）
 */
constexpr auto decode_array(DecompressContext& ctx, std::string_view const encoded, size_t const depth,
                            std::string* output) -> void {
  if (output != nullptr) {
    output->push_back('[');
  }
  if (encoded == "a|") {
    if (output != nullptr) {
      output->push_back(']');
    }
    return;
  }

  auto const child_count = count_delimiters(encoded);
  add_decoded_nodes(ctx.node_count, child_count);

  auto pos = size_t{2};
  auto first = true;
  while (pos <= encoded.size()) {
    auto const next = find_char(encoded, '|', pos);
    auto const token = next == std::string_view::npos ? encoded.substr(pos) : encoded.substr(pos, next - pos);
    if (!first && output != nullptr) {
      output->push_back(',');
    }
    first = false;
    decode_node(ctx, token, depth + 1, false, output);
    if (next == std::string_view::npos) {
      break;
    }
    pos = next + 1;
  }

  if (output != nullptr) {
    output->push_back(']');
  }
}

/**
 * @brief base62 キーから値テーブル内のエンコード文字列を取得する
 * @param source 展開対象のドキュメント
 * @param key base62 形式の値キー
 * @param values_index 値テーブルノードのインデックス
 * @return 値インデックスとエンコード文字列のビュー
 */
constexpr auto lookup_schema_entry(JsonDocument const& source, std::string_view const key,
                                   size_t const values_index) -> std::pair<size_t, std::string_view> {
  auto const index = from_base62(key);
  if (!index) {
    consteval_compress_fail("yase-json: ct::decompress: invalid value key");
  }
  auto const& values_node = source.nodes[values_index];
  if (*index >= values_node.children.size()) {
    consteval_compress_fail("yase-json: ct::decompress: value key out of range");
  }
  auto const& encoded_node = source.nodes[values_node.children[*index]];
  if (encoded_node.kind != JsonValue::Kind::String) {
    consteval_compress_fail("yase-json: ct::decompress: encoded value must be a string");
  }
  return {static_cast<size_t>(*index), encoded_node.text};
}

/**
 * @brief スキーマ内の文字列キー表現を復元する
 * @param encoded キーエンコード
 * @param byte_count 展開バイト数
 * @return 復元したキーのビュー
 */
constexpr auto decode_schema_plain_string(std::string_view const encoded, size_t& byte_count)
  -> std::string_view {
  if (encoded.size() > 1 && encoded[1] == '|') {
    switch (encoded[0]) {
      case 's':
        add_decoded_bytes(byte_count, encoded.size() - 2);
        return encoded.substr(2);
      case 'a':
      case 'b':
      case 'n':
      case 'N':
      case 'o':
        consteval_compress_fail("yase-json: ct::decompress: object key schema must be string or array");
      default:
        break;
    }
  }
  add_decoded_bytes(byte_count, encoded.size());
  return encoded;
}

/**
 * @brief スキーマ配列内の 1 キーを復元する
 * @param source 展開対象のドキュメント
 * @param key 値テーブルを指すキー
 * @param values_index 値テーブルノードのインデックス
 * @param byte_count 展開バイト数
 * @return 復元したキーのビュー
 */
constexpr auto decode_schema_key(JsonDocument const& source, std::string_view const key,
                                 size_t const values_index, size_t& byte_count) -> std::string_view {
  auto const [idx, encoded] = lookup_schema_entry(source, key, values_index);
  (void)idx;
  if (encoded.size() > 1 && encoded[1] == '|') {
    switch (encoded[0]) {
      case 'a':
      case 'b':
      case 'n':
      case 'N':
      case 'o':
        consteval_compress_fail("yase-json: ct::decompress: object key must be a string");
      default:
        break;
    }
  }
  return decode_schema_plain_string(encoded, byte_count);
}

/**
 * @brief オブジェクトのキースキーマを復元・キャッシュする
 * @param ctx ストリーミング展開コンテキスト
 * @param key スキーマを指す値キー
 * @return キャッシュ済みスキーマのインデックス
 */
constexpr auto decode_schema(DecompressContext& ctx, std::string_view const key) -> size_t {
  auto const [schema_value_idx, encoded] = lookup_schema_entry(ctx.source, key, ctx.values_index);
  auto const cached_slot = ctx.schema_cache_slots[schema_value_idx];
  if (cached_slot != 0) {
    auto const schema_idx = cached_slot - 1;
    auto const& schema = ctx.schemas[schema_idx];
    add_decoded_nodes(ctx.node_count, schema.extra_nodes);
    add_decoded_bytes(ctx.byte_count, schema.extra_bytes);
    return schema_idx;
  }

  auto const start_nodes = ctx.node_count;
  auto const start_bytes = ctx.byte_count;
  auto schema = DecodedSchema{};

  if (encoded.size() > 1 && encoded[1] == '|' && encoded[0] == 'a') {
    add_decoded_bytes(ctx.byte_count, encoded.size());
    if (encoded != "a|") {
      auto const key_count = count_delimiters(encoded);
      add_decoded_nodes(ctx.node_count, key_count);
      schema.json_key_prefixes.reserve(key_count);
      schema.is_duplicate.reserve(key_count);

      auto seen_keys = std::vector<std::string>{};
      seen_keys.reserve(key_count);
      auto key_index = ObjectKeyIndex{};

      auto pos = size_t{2};
      while (pos <= encoded.size()) {
        auto const next = find_char(encoded, '|', pos);
        auto const part =
          next == std::string_view::npos ? encoded.substr(pos) : encoded.substr(pos, next - pos);
        auto const decoded_key = decode_schema_key(ctx.source, part, ctx.values_index, ctx.byte_count);

        auto key_hash = uint64_t{0};
        auto const existing = key_index.find_or_prepare(seen_keys, decoded_key, key_hash);
        if (existing < seen_keys.size()) {
          schema.is_duplicate.push_back(1);
          schema.json_key_prefixes.emplace_back();
        } else {
          auto const new_idx = seen_keys.size();
          seen_keys.push_back(string_from_view(decoded_key));
          key_index.record_inserted(new_idx, key_hash);
          schema.is_duplicate.push_back(0);
          auto prefix = std::string{};
          prefix.reserve(decoded_key.size() + 3);
          append_json_string(prefix, decoded_key);
          prefix.push_back(':');
          schema.json_key_prefixes.push_back(std::move(prefix));
        }

        if (next == std::string_view::npos) {
          break;
        }
        pos = next + 1;
      }
    }
  } else {
    if (encoded.size() > 1 && encoded[1] == '|') {
      switch (encoded[0]) {
        case 'b':
        case 'n':
        case 'N':
        case 'o':
          consteval_compress_fail("yase-json: ct::decompress: object key schema must be string or array");
        default:
          break;
      }
    }
    auto const decoded_key = decode_schema_plain_string(encoded, ctx.byte_count);
    schema.is_duplicate.push_back(0);
    auto prefix = std::string{};
    prefix.reserve(decoded_key.size() + 3);
    append_json_string(prefix, decoded_key);
    prefix.push_back(':');
    schema.json_key_prefixes.push_back(std::move(prefix));
  }

  schema.extra_nodes = ctx.node_count - start_nodes;
  schema.extra_bytes = ctx.byte_count - start_bytes;
  auto const schema_idx = ctx.schemas.size();
  ctx.schemas.push_back(std::move(schema));
  ctx.schema_cache_slots[schema_value_idx] = schema_idx + 1;
  return schema_idx;
}

/**
 * @brief 圧縮されたオブジェクト表現を JSON 文字列へ復元する
 * @param ctx ストリーミング展開コンテキスト
 * @param encoded "o|" 形式のオブジェクトエンコード
 * @param depth 現在の入れ子の深さ
 * @param output 出力先（null の場合は検証のみ）
 */
constexpr auto decode_object(DecompressContext& ctx, std::string_view const encoded, size_t const depth,
                             std::string* output) -> void {
  if (encoded == "o|") {
    if (output != nullptr) {
      *output += "{}";
    }
    return;
  }

  auto const child_count = count_delimiters(encoded);
  add_decoded_nodes(ctx.node_count, child_count);
  if (child_count < 1) {
    consteval_compress_fail("yase-json: ct::decompress: malformed object encoding");
  }

  auto const schema_end = find_char(encoded, '|', 2);
  auto const schema_key =
    schema_end == std::string_view::npos ? encoded.substr(2) : encoded.substr(2, schema_end - 2);
  auto const schema_idx = decode_schema(ctx, schema_key);

  auto const value_count = child_count - 1;
  auto const key_count = ctx.schemas[schema_idx].is_duplicate.size();
  if (value_count != key_count) {
    consteval_compress_fail("yase-json: ct::decompress: object key/value count mismatch");
  }

  if (output != nullptr) {
    output->push_back('{');
  }
  auto emitted_any = false;
  if (key_count > 0) {
    auto pos = schema_end + 1;
    for (size_t i = 0; i < key_count; ++i) {
      auto const next = find_char(encoded, '|', pos);
      auto const val_key =
        next == std::string_view::npos ? encoded.substr(pos) : encoded.substr(pos, next - pos);
      auto const is_dup = ctx.schemas[schema_idx].is_duplicate[i] != 0;
      if (!is_dup && output != nullptr) {
        if (emitted_any) {
          output->push_back(',');
        }
        *output += ctx.schemas[schema_idx].json_key_prefixes[i];
        decode_node(ctx, val_key, depth + 1, false, output);
        emitted_any = true;
      } else {
        decode_node(ctx, val_key, depth + 1, false, nullptr);
      }
      if (next != std::string_view::npos) {
        pos = next + 1;
      }
    }
  }
  if (output != nullptr) {
    output->push_back('}');
  }
}

/**
 * @brief 圧縮値キーを JSON 文字列として出力へ復元する
 * @param ctx ストリーミング展開コンテキスト
 * @param key 圧縮された値キー
 * @param depth 現在の入れ子の深さ
 * @param count_node この呼び出しでノード数を加算するか
 * @param output 出力先（null の場合は検証のみ）
 */
constexpr auto decode_node(DecompressContext& ctx, std::string_view const key, size_t const depth,
                           bool const count_node, std::string* output) -> void {
  if (depth >= kMaxDepth) {
    consteval_compress_fail("yase-json: ct::decompress: depth limit exceeded");
  }
  if (count_node) {
    add_decoded_nodes(ctx.node_count, 1);
  }
  if (key.empty() || key == "_") {
    if (output != nullptr) {
      *output += "null";
    }
    return;
  }

  auto const index = from_base62(key);
  if (!index) {
    consteval_compress_fail("yase-json: ct::decompress: invalid value key");
  }
  auto const& values_node = ctx.source.nodes[ctx.values_index];
  if (*index >= values_node.children.size()) {
    consteval_compress_fail("yase-json: ct::decompress: value key out of range");
  }
  auto const& encoded_node = ctx.source.nodes[values_node.children[*index]];
  if (encoded_node.kind != JsonValue::Kind::String) {
    consteval_compress_fail("yase-json: ct::decompress: encoded value must be a string");
  }
  auto const& encoded = encoded_node.text;

  if (encoded.size() > 1 && encoded[1] == '|') {
    switch (encoded[0]) {
      case 'a':
        add_decoded_bytes(ctx.byte_count, encoded.size());
        decode_array(ctx, encoded, depth, output);
        return;
      case 'b': {
        if (encoded != "b|T" && encoded != "b|F") {
          consteval_compress_fail("yase-json: ct::decompress: unknown boolean encoding");
        }
        if (output != nullptr) {
          *output += encoded == "b|T" ? "true" : "false";
        }
        return;
      }
      case 'n': {
        auto const num_view = std::string_view{encoded}.substr(2);
        add_decoded_bytes(ctx.byte_count, number_decode_cost(num_view));
        decode_compressed_number_into(num_view, output);
        return;
      }
      case 'N':
        consteval_compress_fail("yase-json: ct::decompress: special number is not supported");
      case 'o':
        add_decoded_bytes(ctx.byte_count, encoded.size());
        decode_object(ctx, encoded, depth, output);
        return;
      case 's': {
        add_decoded_bytes(ctx.byte_count, encoded.size() - 2);
        if (output != nullptr) {
          append_json_string(*output, std::string_view{encoded}.substr(2));
        }
        return;
      }
      default:
        break;
    }
  }

  add_decoded_bytes(ctx.byte_count, encoded.size());
  if (output != nullptr) {
    append_json_string(*output, encoded);
  }
}

/**
 * @brief 圧縮 JSON 文字列をコンパイル時に展開して文字列で返す
 * @param input 圧縮済み JSON 文字列
 * @return 展開結果文字列
 */
inline constexpr auto decompress_to_string(std::string_view const input) -> std::string {
  auto const parsed = parse_json(input);
  auto const& root_node = parsed.doc.nodes[parsed.root];
  if (root_node.kind != JsonValue::Kind::Array || root_node.children.size() != 2) {
    consteval_compress_fail("yase-json: ct::decompress: root must be a 2-element array");
  }

  auto const values_index = root_node.children[0];
  auto const root_key_index = root_node.children[1];
  auto const& values_node = parsed.doc.nodes[values_index];
  auto const& root_key_node = parsed.doc.nodes[root_key_index];
  if (values_node.kind != JsonValue::Kind::Array) {
    consteval_compress_fail("yase-json: ct::decompress: values must be an array");
  }
  if (root_key_node.kind != JsonValue::Kind::String) {
    consteval_compress_fail("yase-json: ct::decompress: root key must be a string");
  }

  auto ctx = DecompressContext{
    .source = parsed.doc,
    .values_index = values_index,
    .schema_cache_slots = std::vector<size_t>(values_node.children.size(), 0),
    .schemas = {},
    .node_count = 0,
    .byte_count = 0,
  };
  auto result = std::string{};
  result.reserve(input.size());
  decode_node(ctx, root_key_node.text, 0, true, &result);
  return result;
}

/**
 * @brief 圧縮 JSON 文字列をコンパイル時に展開して固定長バッファへ格納する
 * @tparam Input 圧縮済み JSON の FixedString
 * @return 展開結果と長さ
 */
template <FixedString Input>
[[nodiscard]] consteval auto decompress_to_buffer() -> ConstevalOutputBuffer {
  auto const result = decompress_to_string(Input.sv());
  ConstevalOutputBuffer out{};
  if (result.size() > out.data.size()) {
    consteval_compress_fail("yase-json: ct::decompress: output exceeds internal buffer");
  }
  out.length = result.size();
  for (size_t i = 0; i < result.size(); ++i) {
    out.data[i] = result[i];
  }
  return out;
}

} // namespace detail

/**
 * @brief JSON をコンパイル時に構造圧縮する
 *
 * @tparam Input 圧縮対象の JSON 文字列（FixedString NTTP）
 * @return 実行時 try_decompress() で復元可能な compress-json 互換形式
 * @details 不正な UTF-8 / JSON はコンパイルエラーになる。
 */
template <FixedString Input>
[[nodiscard]] consteval auto compress() {
  constexpr auto raw = detail::compress_to_buffer<Input>();
  auto out = FixedString<raw.length + 1>{};
  for (size_t i = 0; i < raw.length; ++i) {
    out.buf[i] = raw.data[i];
  }
  out.buf[raw.length] = '\0';
  out.length = raw.length;
  return out;
}

/**
 * @brief 構造圧縮された JSON をコンパイル時に復元する
 *
 * @tparam Input 圧縮済み JSON 文字列（FixedString NTTP）
 * @return 復元した JSON 文字列の FixedString
 * @details 実行時 try_decompress() と同じ形式・検証仕様を使う。
 */
template <FixedString Input>
[[nodiscard]] consteval auto decompress() {
  constexpr auto raw = detail::decompress_to_buffer<Input>();
  auto out = FixedString<raw.length + 1>{};
  for (size_t i = 0; i < raw.length; ++i) {
    out.buf[i] = raw.data[i];
  }
  out.buf[raw.length] = '\0';
  out.length = raw.length;
  return out;
}

} // namespace yase_json::ct
