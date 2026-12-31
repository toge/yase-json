#include <catch2/catch_all.hpp>
#include <glaze/glaze.hpp>
#include <limits>
#include <type_traits>
#include <vector>

#include "yase-json/compress.hpp"
#include "yase-json/decompress.hpp"
#include "yase-json/crush.hpp"
#include "yase-json/fast_compress.hpp"

static_assert(std::is_same_v<yase_json::Error, yase_json::detail::error>);
static_assert(std::is_same_v<yase_json::Result<std::string>, yase_json::detail::result<std::string>>);

TEST_CASE("Decompressor rejects malformed inputs", "[error][decompress]") {
  SECTION("invalid JSON") {
    auto result = yase_json::try_decompress("not json");
    REQUIRE_FALSE(result);
    REQUIRE(result.error().message.find("Failed to parse") != std::string::npos);
  }

  SECTION("root not array") {
    auto result = yase_json::try_decompress(R"({"a":1})");
    REQUIRE_FALSE(result);
    REQUIRE(result.error().message == "Root must be array");
  }

  SECTION("root array wrong size") {
    REQUIRE_FALSE(yase_json::try_decompress(R"([[]])"));
    REQUIRE_FALSE(yase_json::try_decompress(R"([[],"a","extra"])"));
  }

  SECTION("values not array") {
    auto result = yase_json::try_decompress(R"(["not_array","0"])");
    REQUIRE_FALSE(result);
    REQUIRE(result.error().message == "Values must be an array");
  }

  SECTION("root key not string") {
    auto result = yase_json::try_decompress(R"([[],123])");
    REQUIRE_FALSE(result);
    REQUIRE(result.error().message == "Root key must be a string");
  }

  SECTION("DAG expansion bomb is rejected by node limit") {
    auto const make_dag = [](int const depth) {
      auto values = std::vector<std::string>{"b|T"};
      for (int i = 1; i <= depth; ++i) {
        auto const prev = yase_json::detail::to_base62(static_cast<uint64_t>(i - 1));
        values.push_back("a|" + prev + "|" + prev);
      }
      auto compressed = std::string{"[["};
      for (size_t i = 0; i < values.size(); ++i) {
        if (i != 0) compressed.push_back(',');
        compressed.push_back('"');
        compressed += values[i];
        compressed.push_back('"');
      }
      compressed += "],\"";
      compressed += yase_json::detail::to_base62(static_cast<uint64_t>(depth));
      compressed += "\"]";
      return compressed;
    };

    auto const small_result = yase_json::try_decompress(make_dag(5));
    REQUIRE(small_result);

    auto const bomb_result = yase_json::try_decompress(make_dag(19));
    REQUIRE_FALSE(bomb_result);
    REQUIRE(bomb_result.error().message == "Decompression node limit exceeded");
  }

  SECTION("out-of-range key") {
    auto result = yase_json::try_decompress(R"([["a|"],"1"])");
    REQUIRE_FALSE(result);
    REQUIRE(result.error().message.find("out of range") != std::string::npos);
  }

  SECTION("unknown boolean encoding") {
    auto compressed = std::string(R"([["b|X"],"0"])");
    auto result = yase_json::try_decompress(compressed);
    REQUIRE_FALSE(result);
    REQUIRE(result.error().message.find("Unknown boolean") != std::string::npos);
  }

  SECTION("self-referential and nested object schemas are rejected without recursion") {
    for (auto const* compressed : {
           R"([["o|0"],"0"])",
           R"([["o|1","a|0"],"0"])",
           R"([["o|1","a|1"],"0"])",
           R"([["o|1|3","a|2","a|3","s|k"],"0"])",
         }) {
      auto result = yase_json::try_decompress(compressed);
      REQUIRE_FALSE(result);
    }
  }

  SECTION("unknown special number encoding") {
    auto compressed = std::string(R"([["N|x"],"0"])");
    auto result = yase_json::try_decompress(compressed);
    REQUIRE_FALSE(result);
    REQUIRE(result.error().message.find("Unknown special number") != std::string::npos);
  }

  SECTION("malformed number encodings are rejected") {
    for (auto const* bad : {
           R"([["n|--1"],"0"])",
           R"([["n|"],"0"])",
           R"([["n|-"],"0"])",
           R"([["n|1."],"0"])",
           R"([["n|.1"],"0"])",
           R"([["n|1.2.3."],"0"])",
         }) {
      auto result = yase_json::try_decompress(bad);
      REQUIRE_FALSE(result);
    }
  }

  SECTION("deeply repeated minus signs are rejected without recursion") {
    auto encoded = std::string{"n|"} + std::string(4096, '-') + "1";
    auto compressed = std::string{"[[\""} + encoded + R"("],"0"])";
    auto result = yase_json::try_decompress(compressed);
    REQUIRE_FALSE(result);
  }

  SECTION("invalid base62 characters in numbers are rejected") {
    auto result = yase_json::try_decompress(R"([["n|!!!"],"0"])");
    REQUIRE_FALSE(result);
    REQUIRE(result.error().message.find("Invalid base62") != std::string::npos);
  }

  SECTION("empty and overflowing base62 keys are rejected") {
    auto const empty = yase_json::detail::from_base62("");
    REQUIRE_FALSE(empty);

    auto const long_key = std::string(100, 'z');
    auto const overflow = yase_json::detail::from_base62(long_key);
    REQUIRE_FALSE(overflow);
    REQUIRE(overflow.error().message.find("overflow") != std::string::npos);

    auto const compressed = std::string{R"([["s|ok"],")"} + long_key + R"("])";
    auto result = yase_json::try_decompress(compressed);
    REQUIRE_FALSE(result);
  }

}

TEST_CASE("base62_to_decimal enforces length limit and fast path", "[base62]") {
  SECTION("too many significant digits are rejected") {
    auto const too_long = std::string(513, 'z');
    auto const result = yase_json::detail::base62_to_decimal(too_long);
    REQUIRE_FALSE(result);
    REQUIRE(result.error().message.find("too long") != std::string::npos);
  }

  SECTION("leading zeroes are ignored for the length limit") {
    auto const padded = std::string(1000, '0') + "z";
    auto const result = yase_json::detail::base62_to_decimal(padded);
    REQUIRE(result);
    REQUIRE(*result == "61");
  }

  SECTION("short values match the uint64 conversion") {
    auto const ten_digits = std::string("zzzzzzzzzz");
    auto const decoded = yase_json::detail::base62_to_decimal(ten_digits);
    auto const raw = yase_json::detail::from_base62(ten_digits);
    REQUIRE(decoded);
    REQUIRE(raw);
    REQUIRE(*decoded == std::to_string(*raw));
  }

  SECTION("11 digit boundaries use fast path or fall back to arbitrary precision") {
    auto const max_encoded = yase_json::detail::to_base62(std::numeric_limits<uint64_t>::max());
    REQUIRE(max_encoded.size() == 11);
    auto const max_decoded = yase_json::detail::base62_to_decimal(max_encoded);
    REQUIRE(max_decoded);
    REQUIRE(*max_decoded == std::to_string(std::numeric_limits<uint64_t>::max()));

    auto const overflow_decimal = std::string{"18446744073709551616"};
    auto const overflow_encoded = yase_json::detail::decimal_to_base62(overflow_decimal);
    REQUIRE(overflow_encoded.size() == 11);
    auto const overflow_decoded = yase_json::detail::base62_to_decimal(overflow_encoded);
    REQUIRE(overflow_decoded);
    REQUIRE(*overflow_decoded == overflow_decimal);
  }

  SECTION("length limit applies exactly at 512 digits and rejects leading zeros in from_base62") {
    auto const at_limit = std::string(512, '1');
    auto const accepted = yase_json::detail::base62_to_decimal(at_limit);
    REQUIRE(accepted);

    auto const over_limit = std::string(513, '1');
    auto const rejected = yase_json::detail::base62_to_decimal(over_limit);
    REQUIRE_FALSE(rejected);
    REQUIRE(rejected.error().message.find("too long") != std::string::npos);

    auto const leading_zero = yase_json::detail::from_base62("01");
    REQUIRE_FALSE(leading_zero);
    REQUIRE(leading_zero.error().message.find("leading zero") != std::string::npos);
  }
}

TEST_CASE("parse_number rejects non-finite results", "[decompress]") {
  REQUIRE_FALSE(yase_json::detail::parse_number("1e400"));
  REQUIRE_FALSE(yase_json::detail::parse_number("-1e400"));
  REQUIRE_FALSE(yase_json::detail::parse_number("1e309"));
  REQUIRE_FALSE(yase_json::detail::validate_finite_number(
    std::numeric_limits<double>::infinity(), "inf"));
  REQUIRE_FALSE(yase_json::detail::validate_finite_number(
    std::numeric_limits<double>::quiet_NaN(), "nan"));
  REQUIRE(yase_json::detail::validate_finite_number(1.5, "1.5"));
}

TEST_CASE("decode_number counts decoded bytes", "[error][decompress]") {
  auto root = glz::generic{};
  REQUIRE(glz::read_json(root, R"([["n|1"],"0"])") == 0);
  auto const& array = root.get<glz::generic::array_t>();
  auto const& values = array[0].get<glz::generic::array_t>();
  auto node_count = size_t{0};
  auto byte_count = yase_json::detail::kMaxDecompressedBytes - 1;

  auto const result = yase_json::detail::decode(
    array[1].get<std::string>(), values, 0, node_count, byte_count);
  REQUIRE_FALSE(result);
  REQUIRE(result.error().message.find("byte limit") != std::string::npos);

  auto const huge = std::string{"[[\"n|"} + std::string(9000, 'z') + "\"],\"0\"]";
  auto const huge_result = yase_json::try_decompress(huge);
  REQUIRE_FALSE(huge_result);
  REQUIRE(huge_result.error().message.find("byte limit") != std::string::npos);
}

TEST_CASE("decode counts bytes for array and object values", "[error][decompress]") {
  auto decode_with_byte_count = [](char const* compressed, size_t byte_count) {
    auto root = glz::generic{};
    REQUIRE(glz::read_json(root, compressed) == 0);
    auto const& array = root.get<glz::generic::array_t>();
    auto const& values = array[0].get<glz::generic::array_t>();
    auto node_count = size_t{0};
    return yase_json::detail::decode(
      array[1].get<std::string>(), values, 0, node_count, byte_count);
  };

  auto const array_compressed = R"([["a|1","b|T"],"0"])";
  auto const array_ok = decode_with_byte_count(array_compressed, 0);
  REQUIRE(array_ok);
  auto const array_limit = decode_with_byte_count(
    array_compressed, yase_json::detail::kMaxDecompressedBytes - 1);
  REQUIRE_FALSE(array_limit);
  REQUIRE(array_limit.error().message.find("byte limit") != std::string::npos);

  auto const object_compressed = R"([["k","a|0","n|1","o|1|2"],"3"])";
  auto const object_ok = decode_with_byte_count(object_compressed, 0);
  REQUIRE(object_ok);
  auto const object_limit = decode_with_byte_count(
    object_compressed, yase_json::detail::kMaxDecompressedBytes - 1);
  REQUIRE_FALSE(object_limit);
  REQUIRE(object_limit.error().message.find("byte limit") != std::string::npos);
}

TEST_CASE("streaming decompress counts escaped strings null and bool bytes", "[error][decompress]") {
  auto run_decode = [](std::vector<std::string> const& values, std::string_view key, size_t const byte_count,
                       bool const emit) {
    auto ctx = yase_json::detail::StreamDecompressContext{
      .values = values,
      .schema_cache_slots = std::vector<size_t>(values.size(), 0),
      .schemas = {},
      .scratch = {},
      .node_count = 0,
      .byte_count = byte_count,
    };
    auto out = std::string{};
    return yase_json::detail::decode_stream(ctx, key, 0, true, emit ? &out : nullptr);
  };
  auto const max = yase_json::detail::kMaxDecompressedBytes;

  auto const escaped = std::vector<std::string>{"s|\n"};
  REQUIRE_FALSE(run_decode(escaped, "0", max - 1, true));
  REQUIRE_FALSE(run_decode(escaped, "0", max - 1, false));

  auto const plain_escaped = std::vector<std::string>{"\n"};
  REQUIRE_FALSE(run_decode(plain_escaped, "0", max - 1, true));
  REQUIRE_FALSE(run_decode(plain_escaped, "0", max - 1, false));

  auto const no_values = std::vector<std::string>{};
  REQUIRE_FALSE(run_decode(no_values, "_", max - 3, true));

  auto const bool_true = std::vector<std::string>{"b|T"};
  REQUIRE_FALSE(run_decode(bool_true, "0", max - 3, true));

  auto const bool_false = std::vector<std::string>{"b|F"};
  REQUIRE_FALSE(run_decode(bool_false, "0", max - 4, true));

  SECTION("escaped string precheck rejects before writing scratch") {
    auto const values = std::vector<std::string>{};
    auto ctx = yase_json::detail::StreamDecompressContext{
      .values = values,
      .schema_cache_slots = {},
      .schemas = {},
      .scratch = "sentinel",
      .node_count = 0,
      .byte_count = max,
    };
    auto const res = yase_json::detail::append_json_string_stream(ctx, "\n", nullptr);
    REQUIRE_FALSE(res);
    REQUIRE(ctx.scratch == "sentinel");
  }

  SECTION("escaped object key schema counts JSON escape expansion") {
    auto const values = std::vector<std::string>{"s|\n"};
    auto ctx = yase_json::detail::StreamDecompressContext{
      .values = values,
      .schema_cache_slots = std::vector<size_t>(values.size(), 0),
      .schemas = {},
      .scratch = {},
      .node_count = 0,
      .byte_count = max - 4,
    };
    auto const res = yase_json::detail::decode_schema_stream(ctx, "0");
    REQUIRE_FALSE(res);
    REQUIRE(res.error().message == "Decompression byte limit exceeded");
  }
}

TEST_CASE("decode_special_number strict matching and JSON compatibility", "[error][decompress]") {
  SECTION("trailing garbage after special number prefix is rejected") {
    for (auto const* encoded : {
           R"([["N|+garbage"],"0"])",
           R"([["N|-extra"],"0"])",
           R"([["N|0x"],"0"])",
         }) {
      auto result = yase_json::try_decompress(encoded);
      REQUIRE_FALSE(result);
      REQUIRE(result.error().message.find("Unknown special number") != std::string::npos);
    }
  }

  SECTION("non-finite special numbers are rejected as unsupported") {
    for (auto const* encoded : {
           R"([["N|+"],"0"])",
           R"([["N|-"],"0"])",
           R"([["N|0"],"0"])",
         }) {
      auto result = yase_json::try_decompress(encoded);
      REQUIRE_FALSE(result);
      REQUIRE(result.error().message.find("not supported") != std::string::npos);
    }
  }

  SECTION("encoding non-finite numbers is rejected") {
    auto positive_inf = yase_json::detail::encode_number(std::numeric_limits<double>::infinity());
    REQUIRE_FALSE(positive_inf);
    REQUIRE(positive_inf.error().message.find("Non-finite") != std::string::npos);

    auto negative_inf = yase_json::detail::encode_number(-std::numeric_limits<double>::infinity());
    REQUIRE_FALSE(negative_inf);

    auto nan = yase_json::detail::encode_number(std::numeric_limits<double>::quiet_NaN());
    REQUIRE_FALSE(nan);
  }
}

TEST_CASE("FastCompressor accepts underflow numbers", "[fast_compress]") {
  auto const json = std::string{R"({"x":1e-400})"};
  auto const expected = yase_json::try_compress(json);
  REQUIRE(expected);

  yase_json::FastCompressor compressor;
  auto const first = compressor.try_compress(json);
  REQUIRE(first);
  REQUIRE(*first == *expected);

  auto const decompressed = yase_json::try_decompress(*first);
  REQUIRE(decompressed);
  REQUIRE(*decompressed == R"({"x":0})");

  auto const second = compressor.try_compress(json);
  REQUIRE(second);
  REQUIRE(*second == *expected);
}

TEST_CASE("underflow numbers work inside arrays and objects", "[compress]") {
  auto const roundtrip = [](std::string_view json, std::string_view expected) {
    auto const compressed = yase_json::try_compress(json);
    REQUIRE(compressed);
    auto const decompressed = yase_json::try_decompress(*compressed);
    REQUIRE(decompressed);
    REQUIRE(*decompressed == expected);
  };
  roundtrip(R"([1e-400,-1e-400])", "[0,0]");
  roundtrip(R"({"a":1e-400,"b":[-1e-400,2.4703282292062327e-324]})",
            R"({"a":0,"b":[0,0]})");
  roundtrip(R"({"big":9007199254740992,"small":1e-400})",
            R"({"big":9007199254740992,"small":0})");

  auto const mixed = yase_json::try_compress(R"([1e-400,1e400])");
  REQUIRE_FALSE(mixed);
}

TEST_CASE("Compressor rejects invalid input", "[error][compress]") {
  SECTION("invalid JSON returns error") {
    auto result1 = yase_json::try_compress("not json");
    REQUIRE_FALSE(result1);
    REQUIRE(result1.error().message.find("Failed to parse") != std::string::npos);

    auto result2 = yase_json::try_compress("{bad}");
    REQUIRE_FALSE(result2);
    REQUIRE(result2.error().message.find("Failed to parse") != std::string::npos);
  }
}

TEST_CASE("crush/uncrush edge cases", "[error][crush]") {
  SECTION("empty string crush round-trip") {
    auto crushed = yase_json::try_crush("");
    REQUIRE(crushed);
    auto uncrushed = yase_json::try_uncrush(*crushed);
    REQUIRE(uncrushed);
    REQUIRE(*uncrushed == "");
  }

  SECTION("U+0001 reserved delimiter is rejected") {
    std::string with_delim = std::string("a") + char(0x01) + "b";
    auto crushed = yase_json::try_crush(with_delim);
    REQUIRE_FALSE(crushed);
    REQUIRE(crushed.error().message == "Input contains reserved delimiter U+0001");
  }

  SECTION("invalid UTF-8 is rejected") {
    auto const invalid_inputs = std::vector<std::string>{
        std::string{"\xC0\x80", 2},       // overlong U+0000
        std::string{"\xC1\xBF", 2},       // overlong U+007F
        std::string{"\xE0\x80\x80", 3},   // overlong 3-byte
        std::string{"\xE0\x9F\xBF", 3},   // overlong U+07FF
        std::string{"\xF0\x80\x80\x80", 4}, // overlong 4-byte
        std::string{"\xF0\x8F\xBF\xBF", 4}, // overlong U+FFFF
        std::string{"\xED\xA0\x80", 3},   // UTF-16 surrogate in UTF-8
        std::string{"\xED\xBF\xBF", 3},   // UTF-16 surrogate in UTF-8
        std::string{"\xF4\x90\x80\x80", 4}, // > U+10FFFF
    };
    for (auto const& input : invalid_inputs) {
      auto crushed = yase_json::try_crush(input);
      REQUIRE_FALSE(crushed);
      REQUIRE(crushed.error().message == "Invalid UTF-8");

      auto uncrushed = yase_json::try_uncrush(input);
      REQUIRE_FALSE(uncrushed);
      REQUIRE(uncrushed.error().message == "Invalid UTF-8");
    }
  }

  SECTION("isolated UTF-16 surrogates are rejected") {
    auto const lone_low = std::u16string{char16_t{0xDC00}};
    auto low_result = yase_json::detail::utf16_to_utf8(lone_low);
    REQUIRE_FALSE(low_result);
    REQUIRE(low_result.error().message == "Invalid UTF-16");

    auto const lone_high = std::u16string{char16_t{0xD800}};
    auto high_result = yase_json::detail::utf16_to_utf8(lone_high);
    REQUIRE_FALSE(high_result);
    REQUIRE(high_result.error().message == "Invalid UTF-16");

    auto const invalid_pair = std::u16string{char16_t{0xD800}, char16_t{0xD800}};
    auto pair_result = yase_json::detail::utf16_to_utf8(invalid_pair);
    REQUIRE_FALSE(pair_result);
    REQUIRE(pair_result.error().message == "Invalid UTF-16");
  }
}

TEST_CASE("crush rejects input beyond size limit", "[error][crush]") {
  auto const big = std::string(yase_json::detail::kMaxCrushInputSize + 1, 'a');

  auto const crushed = yase_json::try_crush(big);
  REQUIRE_FALSE(crushed);
  REQUIRE(crushed.error().message == "Crush input size limit exceeded");

  yase_json::FastCrusher crusher;
  REQUIRE(crusher.warm_up(R"({"a":"value","b":"value"})"));

  auto const fast_crushed = crusher.try_crush(big);
  REQUIRE_FALSE(fast_crushed);
  REQUIRE(fast_crushed.error().message == "Crush input size limit exceeded");

  auto const failed_warm_up = crusher.warm_up(big);
  REQUIRE_FALSE(failed_warm_up);
  REQUIRE(failed_warm_up.error().message == "Crush input size limit exceeded");

  auto const normal = R"({"a":"value2","b":"value2"})";
  auto const normal_crushed = crusher.try_crush(normal);
  REQUIRE(normal_crushed);
  auto const uncrushed = yase_json::try_uncrush(*normal_crushed);
  REQUIRE(uncrushed);
  REQUIRE(*uncrushed == normal);
}

TEST_CASE("try_uncrush rejects malformed input and expansion bombs", "[error][crush]") {
  SECTION("empty input and missing trailing underscore are rejected") {
    auto empty = yase_json::try_uncrush("");
    REQUIRE_FALSE(empty);
    REQUIRE(empty.error().message.find("trailing") != std::string::npos);

    auto missing = yase_json::try_uncrush("abc");
    REQUIRE_FALSE(missing);
    REQUIRE(missing.error().message.find("trailing") != std::string::npos);
  }

  SECTION("multiple delimiters are rejected") {
    auto input = std::string{"a"};
    input.push_back('\x01');
    input += "b";
    input.push_back('\x01');
    input += "c_";
    auto result = yase_json::try_uncrush(input);
    REQUIRE_FALSE(result);
    REQUIRE(result.error().message.find("delimiter") != std::string::npos);
  }

  SECTION("replacement token missing from body is rejected") {
    auto input = std::string{"body"};
    input.push_back('\x01');
    input += "x_";
    auto result = yase_json::try_uncrush(input);
    REQUIRE_FALSE(result);
    REQUIRE(result.error().message.find("replacement token") != std::string::npos);
  }

  SECTION("expansion beyond output size limit is rejected") {
    auto input = std::string(2000, 'a') + std::string(70000, 'X');
    input.push_back('\x01');
    input += "a_";
    auto result = yase_json::try_uncrush(input);
    REQUIRE_FALSE(result);
    REQUIRE(result.error().message.find("size limit") != std::string::npos);
  }

  SECTION("oversized input without delimiter is rejected") {
    auto input = std::string(65, 'a');
    input.push_back('_');
    auto result = yase_json::detail::uncrush_with_limit(input, 64);
    REQUIRE_FALSE(result);
    REQUIRE(result.error().message.find("size limit") != std::string::npos);
  }

  SECTION("final swap expansion beyond output size limit is rejected") {
    auto input = std::string(33, '~');
    input.push_back('_');
    auto result = yase_json::detail::uncrush_with_limit(input, 64);
    REQUIRE_FALSE(result);
    REQUIRE(result.error().message.find("output size limit") != std::string::npos);
  }

  SECTION("too many replacement tokens are rejected") {
    auto input = std::string{"a"};
    input.push_back('\x01');
    input.append(yase_json::detail::kMaxUncrushSplitTokens + 1, 'b');
    input.push_back('_');
    auto result = yase_json::detail::uncrush_with_limit(input, 4096);
    REQUIRE_FALSE(result);
    REQUIRE(result.error().message.find("too many replacement tokens") != std::string::npos);
  }

  SECTION("work limit is enforced before scan and before write") {
    auto input = std::string(20, 'b');
    input.push_back('\x01');
    input.push_back('b');
    input.push_back('_');
    auto result = yase_json::detail::uncrush_with_limit(input, 64, 10);
    REQUIRE_FALSE(result);
    REQUIRE(result.error().message.find("work limit") != std::string::npos);

    auto expanding = std::string{"aaaaXYZ"};
    expanding.push_back('\x01');
    expanding.push_back('a');
    expanding.push_back('_');
    auto write_result = yase_json::detail::uncrush_with_limit(expanding, 64, 20);
    REQUIRE_FALSE(write_result);
    REQUIRE(write_result.error().message.find("work limit") != std::string::npos);
  }

  SECTION("raw input and UTF-16 input limits are enforced") {
    auto too_many_bytes = std::string(1019, 'a');
    auto byte_result = yase_json::detail::uncrush_with_limit(too_many_bytes, 64);
    REQUIRE_FALSE(byte_result);
    REQUIRE(byte_result.error().message.find("input size limit") != std::string::npos);

    auto too_many_units = std::string(353, 'a');
    auto unit_result = yase_json::detail::uncrush_with_limit(too_many_units, 64);
    REQUIRE_FALSE(unit_result);
    REQUIRE(unit_result.error().message.find("input size limit") != std::string::npos);
  }

  SECTION("intermediate uncrushed size is bounded") {
    auto input = std::string(129, 'a');
    input.push_back('\x01');
    input.push_back('a');
    input.push_back('_');
    auto result = yase_json::detail::uncrush_with_limit(input, 64);
    REQUIRE_FALSE(result);
    REQUIRE(result.error().message.find("output size limit") != std::string::npos);
  }

  SECTION("multibyte output beyond max_size is rejected") {
    auto input = std::string{};
    for (int i = 0; i < 22; ++i) {
      input += "\xE3\x81\x82";
    }
    input.push_back('_');
    auto result = yase_json::detail::uncrush_with_limit(input, 64);
    REQUIRE_FALSE(result);
    REQUIRE(result.error().message.find("size limit") != std::string::npos);
  }
}

TEST_CASE("bounded reverse swap matches full swap", "[crush]") {
  auto check = [](std::u16string_view input) {
    auto limited = yase_json::detail::json_crush_swap_reverse_limited(std::u16string{input}, 1024);
    auto full = yase_json::detail::json_crush_swap(input, false);
    REQUIRE(limited);
    REQUIRE(*limited == full);
  };
  check(u"");
  check(u"plain");
  check(u"~:!':,\"{}()");
  check(u"~~!!''::~~");
  check(u"a~b'c:d!e,f\"g~:h");
  check(u"\U0001F600~\U0001F600:\U0001F600!");

  auto const exact_input = std::u16string(32, u'~');
  auto const exact = yase_json::detail::json_crush_swap_reverse_limited(exact_input, 64);
  REQUIRE(exact);
  REQUIRE(exact->size() == 64);
  REQUIRE(*exact == yase_json::detail::json_crush_swap(exact_input, false));

  auto const too_small = yase_json::detail::json_crush_swap_reverse_limited(exact_input, 63);
  REQUIRE_FALSE(too_small);

  auto shrinking_actual = std::u16string{};
  for (int i = 0; i < 40; ++i) {
    shrinking_actual += u",'";
  }
  auto const shrinking = yase_json::detail::json_crush_swap_reverse_limited(shrinking_actual, 64);
  REQUIRE(shrinking);
  REQUIRE(shrinking->size() == 40);
  REQUIRE(*shrinking == yase_json::detail::json_crush_swap(shrinking_actual, false));

  auto intermediate_input = std::u16string{};
  for (int i = 0; i < 32; ++i) {
    intermediate_input += u"~:";
  }
  auto const intermediate = yase_json::detail::json_crush_swap_reverse_limited(intermediate_input, 64);
  REQUIRE(intermediate);
  REQUIRE(*intermediate == yase_json::detail::json_crush_swap(intermediate_input, false));

  auto const unlimited = yase_json::detail::json_crush_swap_reverse_limited(
    std::u16string{u"~:a!"}, std::numeric_limits<size_t>::max());
  REQUIRE(unlimited);
  REQUIRE(*unlimited == yase_json::detail::json_crush_swap(u"~:a!", false));
}

TEST_CASE("decompression depth limit boundary is consistent", "[error][decompress]") {
  auto decode_at = [](char const* compressed, size_t const depth) {
    glz::generic root{};
    REQUIRE(glz::read_json(root, compressed) == 0);
    auto const& root_array = root.get<glz::generic::array_t>();
    auto const& values = root_array[0].get<glz::generic::array_t>();
    auto node_count = size_t{0};
    auto byte_count = size_t{0};
    return yase_json::detail::decode(root_array[1].get<std::string>(), values, depth,
                                     node_count, byte_count);
  };

  SECTION("scalar boundary") {
    REQUIRE(decode_at(R"([["b|T"],"0"])", 511));
    auto const result = decode_at(R"([["b|T"],"0"])", 512);
    REQUIRE_FALSE(result);
    REQUIRE(result.error().message == "Decompression depth limit exceeded");
  }

  SECTION("empty array boundary") {
    REQUIRE(decode_at(R"([["a|"],"0"])", 511));
    auto const result = decode_at(R"([["a|"],"0"])", 512);
    REQUIRE_FALSE(result);
    REQUIRE(result.error().message == "Decompression depth limit exceeded");
  }

  SECTION("array child boundary") {
    REQUIRE(decode_at(R"([["a|1","b|T"],"0"])", 510));
    auto const result = decode_at(R"([["a|1","b|T"],"0"])", 511);
    REQUIRE_FALSE(result);
    REQUIRE(result.error().message == "Decompression depth limit exceeded");
  }

  SECTION("empty object boundary") {
    REQUIRE(decode_at(R"([["o|"],"0"])", 511));
    auto const result = decode_at(R"([["o|"],"0"])", 512);
    REQUIRE_FALSE(result);
    REQUIRE(result.error().message == "Decompression depth limit exceeded");
  }

  SECTION("object with schema and child boundary") {
    auto const obj = R"([["a","a|0","n|1","o|1|2"],"3"])";
    REQUIRE(decode_at(obj, 510));
    auto const result = decode_at(obj, 511);
    REQUIRE_FALSE(result);
    REQUIRE(result.error().message == "Decompression depth limit exceeded");
  }
}

TEST_CASE("decode_array rejects excessive delimiters before allocating", "[error][decompress]") {
  auto make_compressed = [](std::string const& encoded) {
    return std::string{"[[\""} + encoded + R"("],"0"])";
  };

  SECTION("array with too many children is rejected") {
    auto const children = yase_json::detail::kMaxDecompressedNodes;
    auto const encoded = std::string{"a|"} + std::string(children - 1, '|');
    auto const result = yase_json::try_decompress(make_compressed(encoded));
    REQUIRE_FALSE(result);
    REQUIRE(result.error().message == "Decompression node limit exceeded");
  }

  SECTION("object with too many delimiters is rejected") {
    auto const encoded = std::string{"o|"} + std::string(yase_json::detail::kMaxDecompressedNodes, '|');
    auto const result = yase_json::try_decompress(make_compressed(encoded));
    REQUIRE_FALSE(result);
    REQUIRE(result.error().message == "Decompression node limit exceeded");
  }

  SECTION("nested self-referential array is rejected by committed node budget") {
    auto const encoded = std::string{"a|0"} + std::string(499'999, '|');
    auto const result = yase_json::try_decompress(make_compressed(encoded));
    REQUIRE_FALSE(result);
    REQUIRE(result.error().message == "Decompression node limit exceeded");
  }

  SECTION("nested self-referential object schema is rejected") {
    auto const encoded = std::string{"o|0"} + std::string(499'999, '|');
    auto const result = yase_json::try_decompress(make_compressed(encoded));
    REQUIRE_FALSE(result);
    REQUIRE(result.error().message == "Decoded object key schema must be a string or string array");
  }

  SECTION("array at the exact node limit succeeds") {
    auto const children = yase_json::detail::kMaxDecompressedNodes - 1;
    auto const encoded = std::string{"a|"} + std::string(children - 1, '|');
    auto const result = yase_json::try_decompress(make_compressed(encoded));
    REQUIRE(result);
    REQUIRE(result->size() == 5 * children + 1);
  }
}

TEST_CASE("Decompression limits cumulative string bytes for shared DAG strings", "[error][decompress]") {
  SECTION("large string shared many times is rejected by byte limit") {
    auto const big = std::string(256 * 1024, 'X');
    auto const ref_count = 260;
    auto array_encoded = std::string{"a"};
    for (int i = 0; i < ref_count; ++i) {
      array_encoded += "|0";
    }
    auto compressed = std::string{"[[\"s|"};
    compressed += big;
    compressed += "\",\"";
    compressed += array_encoded;
    compressed += "\"],\"1\"]";

    auto result = yase_json::try_decompress(compressed);
    REQUIRE_FALSE(result);
    REQUIRE(result.error().message.find("byte limit") != std::string::npos);
  }
}

TEST_CASE("Decompression schema cache enforces node and byte limits on cache hits", "[error][decompress][regression]") {
  auto make_compressed = [](std::vector<std::string> const& values, std::string_view root_key) {
    auto out = std::string{"[["};
    for (size_t i = 0; i < values.size(); ++i) {
      if (i > 0) {
        out.push_back(',');
      }
      out.push_back('"');
      out += values[i];
      out.push_back('"');
    }
    out += "],\"";
    out += root_key;
    out += "\"]";
    return out;
  };

  SECTION("reused schema hits node limit across cached objects") {
    // 100 キーのスキーマを持つオブジェクトを 6,000 回参照する:
    // スキーマキャッシュヒット時の extra_nodes (100) 加算が無ければ
    // 6,000 + 6,000 * 101 = 612,000 <= kMaxDecompressedNodes で通過してしまうが、
    // 加算により 1,212,000 > kMaxDecompressedNodes となり確実に拒否される。
    auto values = std::vector<std::string>{};
    auto schema_enc = std::string{"a"};
    for (int i = 0; i < 100; ++i) {
      values.push_back("k" + std::to_string(i));
      schema_enc.push_back('|');
      schema_enc += yase_json::detail::to_base62(static_cast<size_t>(i));
    }
    auto const schema_idx = values.size();
    values.push_back(schema_enc);

    auto const obj_idx = values.size();
    values.push_back("o|" + yase_json::detail::to_base62(schema_idx) + std::string(100, '|'));

    auto const obj_key = yase_json::detail::to_base62(obj_idx);
    auto arr_enc = std::string{"a"};
    arr_enc.reserve(1 + 6000 * (obj_key.size() + 1));
    for (int i = 0; i < 6000; ++i) {
      arr_enc.push_back('|');
      arr_enc += obj_key;
    }
    auto const root_idx = values.size();
    values.push_back(arr_enc);

    auto const compressed = make_compressed(values, yase_json::detail::to_base62(root_idx));
    auto const result = yase_json::try_decompress(compressed);
    REQUIRE_FALSE(result);
    REQUIRE(result.error().message == "Decompression node limit exceeded");
  }

  SECTION("reused schema hits byte limit across cached objects") {
    // 128 KiB のキーを持つ 1 キー・スキーマのオブジェクトを 600 回参照する:
    // 子値は null（0 バイト）のため、キャッシュヒット時の extra_bytes 加算が無ければ
    // 上限 (64 MiB) を超えないが、加算により ~75 MiB となり確実に拒否される。
    auto const big_key = std::string(128 * 1024, 'K');
    auto arr_enc = std::string{"a"};
    arr_enc.reserve(1 + 600 * 2);
    for (int i = 0; i < 600; ++i) {
      arr_enc += "|2";
    }
    auto const compressed = make_compressed(
      {"s|" + big_key, "a|0", "o|1|", arr_enc},
      "3"
    );
    auto const result = yase_json::try_decompress(compressed);
    REQUIRE_FALSE(result);
    REQUIRE(result.error().message == "Decompression byte limit exceeded");
  }
}
