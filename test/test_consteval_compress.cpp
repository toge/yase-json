#include <array>
#include <catch2/catch_all.hpp>
#include <cstddef>
#include <glaze/glaze.hpp>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

#include "yase-json/compress.hpp"
#include "yase-json/consteval/compress.hpp"
#include "yase-json/consteval/crush.hpp"
#include "yase-json/decompress.hpp"

#if __has_include(<frozenchars/literals.hpp>)
#include <frozenchars/literals.hpp>
#define YASE_JSON_TEST_HAS_FROZENCHARS_LITERALS 1
#endif

namespace {

/// @brief FixedString 互換のテスト用固定長文字列
template <size_t N>
struct MockFixedString {
  std::array<char, N> buffer{};
  size_t length = 0;

  /// @brief ゼロ初期化された空の固定長文字列を生成する
  constexpr MockFixedString() noexcept = default;

  /**
   * @brief 文字列リテラルから固定長文字列を構築する
   * @param s 終端 '\0' を含む文字列リテラル
   */
  constexpr MockFixedString(char const (&s)[N]) noexcept {
    for (size_t i = 0; i < N - 1; ++i) {
      buffer[i] = s[i];
    }
    buffer[N - 1] = '\0';
    length = N - 1;
  }

  /// @brief 保持している文字列のビューを返す
  [[nodiscard]] constexpr auto sv() const noexcept -> std::string_view {
    return {buffer.data(), length};
  }
};

/// @brief buffer が char 配列のテスト用型
struct CharArrayBuffer {
  char buffer[8]{};
  /// @brief 空の文字列ビューを返す
  [[nodiscard]] constexpr auto sv() const noexcept -> std::string_view { return {}; }
};
/// @brief buffer が std::string のテスト用型
struct StringBuffer {
  std::string buffer;
  /// @brief 空の文字列ビューを返す
  [[nodiscard]] constexpr auto sv() const noexcept -> std::string_view { return {}; }
};
/// @brief buffer が int 配列のテスト用型
struct IntArrayBuffer {
  std::array<int, 2> buffer{};
  /// @brief 空の文字列ビューを返す
  [[nodiscard]] constexpr auto sv() const noexcept -> std::string_view { return {}; }
};
/// @brief buffer が std::pair のテスト用型
struct PairBuffer {
  std::pair<char const*, size_t> buffer{};
  /// @brief 空の文字列ビューを返す
  [[nodiscard]] constexpr auto sv() const noexcept -> std::string_view { return {}; }
};
/// @brief buffer を持たないテスト用型
struct NoBufferType {
  /// @brief 空の文字列ビューを返す
  [[nodiscard]] constexpr auto sv() const noexcept -> std::string_view { return {}; }
};

static_assert(std::is_constructible_v<yase_json::FixedString<8>, MockFixedString<8>>);
static_assert(!std::is_constructible_v<yase_json::FixedString<4>, MockFixedString<8>>);
static_assert(!std::is_constructible_v<yase_json::FixedString<8>, CharArrayBuffer>);
static_assert(!std::is_constructible_v<yase_json::FixedString<8>, StringBuffer>);
static_assert(!std::is_constructible_v<yase_json::FixedString<8>, IntArrayBuffer>);
static_assert(!std::is_constructible_v<yase_json::FixedString<8>, PairBuffer>);
static_assert(!std::is_constructible_v<yase_json::FixedString<8>, NoBufferType>);

/**
 * @brief 2 つの JSON 文字列が意味的に等しいか検証する
 * @param a 比較する JSON 文字列
 * @param b 比較する JSON 文字列
 */
auto json_equal(std::string_view const a, std::string_view const b) -> void {
  glz::generic parsed_a;
  glz::generic parsed_b;
  REQUIRE(glz::read_json(parsed_a, a) == 0);
  REQUIRE(glz::read_json(parsed_b, b) == 0);
  auto out_a = std::string{};
  auto out_b = std::string{};
  REQUIRE(glz::write_json(parsed_a, out_a) == 0);
  REQUIRE(glz::write_json(parsed_b, out_b) == 0);
  REQUIRE(out_a == out_b);
}

/**
 * @brief consteval 圧縮と展開の往復が元の JSON と一致するか検証する
 * @tparam Input 検証対象の JSON 文字列
 */
template <yase_json::FixedString Input>
auto check_ct_roundtrip() {
  constexpr auto compressed = yase_json::ct::compress<Input>();
  auto const runtime_decompressed = yase_json::try_decompress(compressed.sv());
  REQUIRE(runtime_decompressed);
  json_equal(Input.sv(), *runtime_decompressed);

  constexpr auto ct_decompressed = yase_json::ct::decompress<compressed>();
  json_equal(Input.sv(), ct_decompressed.sv());
}

/**
 * @brief consteval 展開結果と実行時圧縮結果の一致を検証する
 * @tparam Compressed 検証対象の圧縮文字列
 * @tparam Expected 展開後に期待する JSON 文字列
 */
template <yase_json::FixedString Compressed, yase_json::FixedString Expected>
auto check_ct_decompress_runtime_output() {
  auto const runtime_compressed = yase_json::try_compress(Expected.sv());
  REQUIRE(runtime_compressed);
  REQUIRE(*runtime_compressed == Compressed.sv());

  constexpr auto decompressed = yase_json::ct::decompress<Compressed>();
  json_equal(Expected.sv(), decompressed.sv());
}

} // namespace

TEST_CASE("consteval compress and decompress roundtrip", "[consteval_compress]") {
  SECTION("primitives") {
    (void)check_ct_roundtrip<"null">();
    (void)check_ct_roundtrip<"true">();
    (void)check_ct_roundtrip<"false">();
    (void)check_ct_roundtrip<"0">();
    (void)check_ct_roundtrip<"123">();
    (void)check_ct_roundtrip<"-42">();
    (void)check_ct_roundtrip<"1.25">();
    (void)check_ct_roundtrip<"-1.5e-3">();
    (void)check_ct_roundtrip<"6.022e23">();
    (void)check_ct_roundtrip<"123456789012345678901234567890">();
    (void)check_ct_roundtrip<"1.7976931348623158e308">();
    (void)check_ct_roundtrip<"4.9e-324">();
    (void)check_ct_roundtrip<"2.4703282292062328e-324">();
    (void)check_ct_roundtrip<"0e500">();
    (void)check_ct_roundtrip<R"("hello")">();
    (void)check_ct_roundtrip<R"("")">();
  }

  SECTION("runtime decompress preserves 64-bit integers from consteval compress") {
    constexpr auto compressed = yase_json::ct::compress<R"({"id":12345678901234567890})">();
    auto const decompressed = yase_json::try_decompress(compressed.sv());
    REQUIRE(decompressed);
    REQUIRE(*decompressed == R"({"id":12345678901234567890})");
  }

  SECTION("containers and nesting") {
    (void)check_ct_roundtrip<"{}">();
    (void)check_ct_roundtrip<"[]">();
    (void)check_ct_roundtrip<"[null]">();
    (void)check_ct_roundtrip<"[1,null,2]">();
    (void)check_ct_roundtrip<"[1,2,3,1,2,3]">();
    (void)check_ct_roundtrip<R"({"a":1,"b":true,"c":null})">();
    (void)check_ct_roundtrip<R"({"empty":{},"arr":[],"nested":{"x":[1,2],"y":{"z":"v"}}})">();
    (void)check_ct_roundtrip<R"([{"name":"item","val":1},{"name":"item","val":1}])">();
  }

  SECTION("duplicate object keys use runtime last-wins semantics") {
    (void)check_ct_roundtrip<R"({"a":1,"a":2})">();
  }

  SECTION("comma-containing keys keep distinct schemas") {
    (void)check_ct_roundtrip<R"([{"a,b":1,"c":2},{"a":1,"b,c":2}])">();
  }

  SECTION("strings and escapes") {
    (void)check_ct_roundtrip<R"("quote: \" slash: \\ newline: \n")">();
    (void)check_ct_roundtrip<R"("escapes: \b\f\r\t\/")">();
    (void)check_ct_roundtrip<R"("unicode: \u3053\u3093\u306b\u3061\u306f \ud83d\ude00")">();
    (void)check_ct_roundtrip<R"({"emoji":"😀","accent":"é"})">();
    (void)check_ct_roundtrip<R"({"a":"s|value","b":"N|+","c":"a|foo"})">();
  }

  SECTION("control character escapes") {
    constexpr auto input = yase_json::FixedString{R"({"control":"\u0001"})"};
    constexpr auto compressed = yase_json::ct::compress<input>();
    auto const runtime_decompressed = yase_json::try_decompress(compressed.sv());
    REQUIRE(runtime_decompressed);
    // Runtime glaze write_json emits the control byte unescaped, so byte-check it instead of JSON parsing.
    REQUIRE(runtime_decompressed->size() == 15);
    REQUIRE((*runtime_decompressed)[12] == '\x01');
    REQUIRE(runtime_decompressed->back() == '}');

    constexpr auto ct_decompressed = yase_json::ct::decompress<compressed>();
    json_equal(input.sv(), ct_decompressed.sv());
  }

  SECTION("whitespace is accepted") {
    (void)check_ct_roundtrip<"  { \"a\" : [ 1 , 2 ] , \"b\" : null }  ">();
  }
}

TEST_CASE("consteval decompress accepts runtime compress output", "[consteval_compress]") {
  SECTION("simple object") {
    (void)check_ct_decompress_runtime_output<R"([["a","a|0","n|1","o|1|2"],"3"])", R"({"a":1})">();
  }

  SECTION("decimal and negative exponent") {
    (void)check_ct_decompress_runtime_output<R"([["a","b","a|0|1","n|1.5","n|-WG","o|2|3|4"],"5"])", R"({"a":1.5,"b":-2e3})">();
  }

  SECTION("numeric array") {
    (void)check_ct_decompress_runtime_output<R"([["n|1","n|2","n|3","a|0|1|2"],"3"])", "[1,2,3]">();
  }

  SECTION("empty containers") {
    (void)check_ct_decompress_runtime_output<R"([["arr","empty","a|0|1","a|","o|","o|2|3|4"],"5"])", R"({"empty":{},"arr":[]})">();
  }

  SECTION("boolean and null") {
    (void)check_ct_decompress_runtime_output<R"([["b|T"],"0"])", "true">();
    (void)check_ct_decompress_runtime_output<R"([["b|F"],"0"])", "false">();
    (void)check_ct_decompress_runtime_output<R"([[],""])", "null">();
  }

  SECTION("negative zero normalizes to zero like runtime decompress") {
    for (auto const compressed : {
           std::string_view{R"([["n|-0"],"0"])"},
           std::string_view{R"([["n|-0.0"],"0"])"},
         }) {
      auto const runtime = yase_json::try_decompress(compressed);
      REQUIRE(runtime);
      REQUIRE(*runtime == "0");
    }
    constexpr auto int_zero = yase_json::FixedString{R"([["n|-0"],"0"])"};
    constexpr auto int_zero_out = yase_json::ct::decompress<int_zero>();
    REQUIRE(int_zero_out.sv() == "0");
    constexpr auto decimal_zero = yase_json::FixedString{R"([["n|-0.0"],"0"])"};
    constexpr auto decimal_zero_out = yase_json::ct::decompress<decimal_zero>();
    REQUIRE(decimal_zero_out.sv() == "0");
    (void)check_ct_decompress_runtime_output<R"([["n|-1.5"],"0"])", "-1.5">();
  }

  SECTION("single string schema object") {
    constexpr auto compressed = yase_json::FixedString{R"([["k","v","o|0|1"],"2"])"};
    auto const runtime_decompressed = yase_json::try_decompress(compressed.sv());
    REQUIRE(runtime_decompressed);
    json_equal(*runtime_decompressed, R"({"k":"v"})");

    constexpr auto decompressed = yase_json::ct::decompress<compressed>();
    json_equal(decompressed.sv(), R"({"k":"v"})");
  }

  SECTION("duplicate object keys use runtime first-wins semantics") {
    constexpr auto compressed = yase_json::FixedString{R"([["a","a|0|0","n|1","n|2","o|1|2|3"],"4"])"};
    auto const runtime_decompressed = yase_json::try_decompress(compressed.sv());
    REQUIRE(runtime_decompressed);
    constexpr auto decompressed = yase_json::ct::decompress<compressed>();
    json_equal(decompressed.sv(), *runtime_decompressed);
    json_equal(decompressed.sv(), R"({"a":1})");
  }

  SECTION("large integer") {
    (void)check_ct_decompress_runtime_output<R"([["n","a|0","n|:fFgnDxSe8","o|1|2"],"3"])", R"({"n":9007199254740992})">();
  }

  SECTION("special prefix strings") {
    (void)check_ct_decompress_runtime_output<
      R"([["b","c","s","a|0|1|2","s|N|+","s|a|foo","s|s|value","o|3|4|5|6"],"7"])",
      R"({"s":"s|value","b":"N|+","c":"a|foo"})">();
  }

  SECTION("escaped strings") {
    (void)check_ct_decompress_runtime_output<
      R"([["a","a|0","line\nquote\"\\","o|1|2"],"3"])",
      R"({"a":"line\nquote\"\\"})">();
  }

  SECTION("unicode strings") {
    (void)check_ct_decompress_runtime_output<
      R"([["unicode","a|0","😀é","o|1|2"],"3"])",
      R"({"unicode":"😀é"})">();
  }
}

TEST_CASE("FixedString accepts frozenchars-compatible NTTP without auto-detection", "[consteval_compress]") {
  constexpr auto mock_crushed = yase_json::ct::crush<MockFixedString{"{\"a\":\"v\"}"}>();
  static_assert(mock_crushed.sv() == yase_json::ct::crush<R"({"a":"v"})">().sv());

  constexpr auto mock_compressed = yase_json::ct::compress<MockFixedString{R"({"a":1})"}>();
  static_assert(mock_compressed.sv() == yase_json::ct::compress<R"({"a":1})">().sv());

  constexpr auto mock_decompressed = yase_json::ct::decompress<mock_compressed>();
  static_assert(mock_decompressed.sv() == R"({"a":1})");

  constexpr auto mock_decompress_direct =
    yase_json::ct::decompress<MockFixedString{R"([["a","a|0","n|1","o|1|2"],"3"])"}>();
  static_assert(mock_decompress_direct.sv() == R"({"a":1})");

  REQUIRE(mock_compressed.sv() == yase_json::ct::compress<R"({"a":1})">().sv());
}

#ifdef YASE_JSON_TEST_HAS_FROZENCHARS_LITERALS
TEST_CASE("consteval compress accepts frozenchars::FrozenString NTTP", "[consteval_compress][frozenchars]") {
  using namespace frozenchars::literals;

  constexpr auto compressed = yase_json::ct::compress<R"({"a":1,"b":[2,3]})"_fs>();
  static_assert(compressed.sv() == yase_json::ct::compress<R"({"a":1,"b":[2,3]})">().sv());
  constexpr auto decompressed = yase_json::ct::decompress<compressed>();
  static_assert(decompressed.sv() == R"({"a":1,"b":[2,3]})");

  constexpr auto direct_decompressed =
    yase_json::ct::decompress<R"([["a","b","a|0|1","n|1","n|2","n|3","a|4|5","o|2|3|6"],"7"])"_fs>();
  static_assert(direct_decompressed.sv() == R"({"a":1,"b":[2,3]})");
}
#endif

TEST_CASE("consteval compress accepts IEEE 754 underflow numbers", "[consteval_compress]") {
  SECTION("underflow in consteval roundtrip and runtime compatibility") {
    constexpr auto compressed = yase_json::ct::compress<"1e-400">();

    auto const runtime_decompressed = yase_json::try_decompress(compressed.sv());
    REQUIRE(runtime_decompressed);
    REQUIRE(*runtime_decompressed == "0");

    constexpr auto ct_decompressed = yase_json::ct::decompress<compressed>();
    REQUIRE(ct_decompressed.sv() == "1.0e-400");

    auto const runtime_compressed = yase_json::try_compress("1e-400");
    REQUIRE(runtime_compressed);
    REQUIRE(*runtime_compressed == R"([["n|0"],"0"])");
  }

  SECTION("negative underflow normalizes to zero in runtime decompression") {
    constexpr auto compressed = yase_json::ct::compress<"-1e-400">();
    auto const decompressed = yase_json::try_decompress(compressed.sv());
    REQUIRE(decompressed);
    REQUIRE(*decompressed == "0");

    auto const runtime_compressed = yase_json::try_compress("-1e-400");
    REQUIRE(runtime_compressed);
    REQUIRE(*runtime_compressed == R"([["n|0"],"0"])");
  }

  SECTION("negative integer zero normalizes to zero in runtime decompression") {
    auto const decompressed = yase_json::try_decompress(R"([["n|-0"],"0"])");
    REQUIRE(decompressed);
    REQUIRE(*decompressed == "0");

    constexpr auto rounded_integer_zero = yase_json::ct::compress<"-0">();
    auto const runtime_decompressed = yase_json::try_decompress(rounded_integer_zero.sv());
    REQUIRE(runtime_decompressed);
    REQUIRE(*runtime_decompressed == "0");
    constexpr auto ct_decompressed = yase_json::ct::decompress<rounded_integer_zero>();
    REQUIRE((ct_decompressed.sv() == "-0" || ct_decompressed.sv() == "0"));
  }

  SECTION("underflow without exponent is accepted at runtime and consteval") {
    auto const json = std::string{"0."} + std::string(400, '0') + "1";
    auto const compressed = yase_json::try_compress(json);
    REQUIRE(compressed);
    auto const decompressed = yase_json::try_decompress(*compressed);
    REQUIRE(decompressed);
    REQUIRE(*decompressed == "0");

    constexpr auto const_compressed = yase_json::ct::compress<R"(0.00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000001)">();
    auto const const_decompressed = yase_json::try_decompress(const_compressed.sv());
    REQUIRE(const_decompressed);
    REQUIRE(*const_decompressed == "0");
  }

  SECTION("positive subnormal boundary remains accepted") {
    (void)check_ct_roundtrip<"5e-324">();
  }

  SECTION("overflow is still rejected by consteval range validation") {
    static_assert(!yase_json::ct::detail::validate_double_range("1e400"));
    static_assert(yase_json::ct::detail::validate_double_range("2.4703282292062327e-324"));
    static_assert(yase_json::ct::detail::validate_double_range("2.4703282292062328e-324"));
  }
}

TEST_CASE("consteval compress normalizes zero-valued number lexemes", "[consteval_compress]") {
  SECTION("negative zero forms normalize to n|0") {
    constexpr auto negative_zero = yase_json::ct::compress<"-0">();
    REQUIRE(negative_zero.sv() == R"([["n|0"],"0"])");
    constexpr auto decompressed = yase_json::ct::decompress<negative_zero>();
    REQUIRE(decompressed.sv() == "0");
    auto const runtime_decompressed = yase_json::try_decompress(negative_zero.sv());
    REQUIRE(runtime_decompressed);
    REQUIRE(*runtime_decompressed == "0");

    constexpr auto negative_zero_decimal = yase_json::ct::compress<"-0.0">();
    REQUIRE(negative_zero_decimal.sv() == R"([["n|0"],"0"])");

    constexpr auto negative_zero_exponent = yase_json::ct::compress<"-0.00e10">();
    REQUIRE(negative_zero_exponent.sv() == R"([["n|0"],"0"])");

    constexpr auto positive_zero_exponent = yase_json::ct::compress<"0e5">();
    REQUIRE(positive_zero_exponent.sv() == R"([["n|0"],"0"])");
  }

  SECTION("non-zero negative numbers are preserved") {
    constexpr auto compressed = yase_json::ct::compress<"-0.5">();
    auto const runtime = yase_json::try_compress("-0.5");
    REQUIRE(runtime);
    REQUIRE(compressed.sv() == *runtime);
  }
}
