#include <catch2/catch_all.hpp>
#include <glaze/glaze.hpp>

#include "yase-json/compress.hpp"
#include "yase-json/crush.hpp"
#include "yase-json/decompress.hpp"
#include "yase-json/fast_compress.hpp"
#include "yase-json/fast_compress_crusher.hpp"

namespace {

/// @brief 2 つの JSON 文字列が意味的に等しいか検証する
auto verify_json_equal(std::string_view original, std::string_view result) -> void {
  glz::generic original_parsed, result_parsed;
  REQUIRE(glz::read_json(original_parsed, original) == 0);
  REQUIRE(glz::read_json(result_parsed, result) == 0);

  auto original_out = std::string{};
  auto result_out = std::string{};
  REQUIRE(glz::write_json(original_parsed, original_out) == 0);
  REQUIRE(glz::write_json(result_parsed, result_out) == 0);
  REQUIRE(original_out == result_out);
}

} // namespace

TEST_CASE("FastCompressCrusher const try_uncrush_decompress", "[fast_compress_crusher]") {
  auto crusher = yase_json::FastCompressCrusher{1};
  auto const input = R"({"a":1.0,"b":2.0})";
  auto crushed = crusher.try_compress_crush(input);
  REQUIRE(crushed);

  auto const& const_crusher = crusher;
  auto restored = const_crusher.try_uncrush_decompress(*crushed);
  REQUIRE(restored);
  verify_json_equal(input, *restored);
}

TEST_CASE("FastCompressCrusher の基本動作", "[fast_compress_crusher]") {
  SECTION("warmup前のフォールバック出力が try_uncrush_decompress で復元できる") {
    auto crusher = yase_json::FastCompressCrusher{2};
    auto const input = R"({"key_0":1.0,"key_1":2.0,"key_2":3.0})";
    auto crushed_result = crusher.try_compress_crush(input);
    REQUIRE(crushed_result);
    auto result = crusher.try_uncrush_decompress(*crushed_result);
    REQUIRE(result);
    verify_json_equal(input, *result);
  }

  SECTION("warmup後の try_compress_crush が try_uncrush_decompress で復元できる") {
    auto crusher = yase_json::FastCompressCrusher{2};
    auto const input1 = R"({"key_0":10.0,"key_1":20.0,"key_2":30.0})";
    auto const input2 = R"({"key_0":100.0,"key_1":200.0,"key_2":300.0})";
    auto const input3 = R"({"key_0":1000.0,"key_1":2000.0,"key_2":3000.0})";

    auto crushed1_result = crusher.try_compress_crush(input1);
    auto crushed2_result = crusher.try_compress_crush(input2);
    auto crushed3_result = crusher.try_compress_crush(input3);
    REQUIRE(crushed1_result);
    REQUIRE(crushed2_result);
    REQUIRE(crushed3_result);

    verify_json_equal(input1, *crusher.try_uncrush_decompress(*crushed1_result));
    verify_json_equal(input2, *crusher.try_uncrush_decompress(*crushed2_result));
    verify_json_equal(input3, *crusher.try_uncrush_decompress(*crushed3_result));
  }

  SECTION("threshold=1 で初回から辞書が構築される") {
    auto crusher = yase_json::FastCompressCrusher{1};
    auto const input1 = R"({"a":1.0,"b":2.0})";
    auto const input2 = R"({"a":10.0,"b":20.0})";
    auto const input3 = R"({"a":100.0,"b":200.0})";

    // threshold=1: 1回目はフォールバック、2回目以降は辞書使用
    auto crushed1_result = crusher.try_compress_crush(input1);
    auto crushed2_result = crusher.try_compress_crush(input2);
    auto crushed3_result = crusher.try_compress_crush(input3);
    REQUIRE(crushed1_result);
    REQUIRE(crushed2_result);
    REQUIRE(crushed3_result);

    verify_json_equal(input1, *crusher.try_uncrush_decompress(*crushed1_result));
    verify_json_equal(input2, *crusher.try_uncrush_decompress(*crushed2_result));
    verify_json_equal(input3, *crusher.try_uncrush_decompress(*crushed3_result));
  }

  SECTION("reset() 後に再学習できる") {
    auto crusher = yase_json::FastCompressCrusher{2};
    auto const input1 = R"({"key_0":1.0,"key_1":2.0})";
    auto const input2 = R"({"key_0":10.0,"key_1":20.0})";
    auto const input3 = R"({"key_0":100.0,"key_1":200.0})";

    auto crushed1_result = crusher.try_compress_crush(input1);
    auto crushed2_result = crusher.try_compress_crush(input2);
    auto crushed3_result = crusher.try_compress_crush(input3);
    REQUIRE(crushed1_result);
    REQUIRE(crushed2_result);
    REQUIRE(crushed3_result);

    verify_json_equal(input1, *crusher.try_uncrush_decompress(*crushed1_result));
    verify_json_equal(input2, *crusher.try_uncrush_decompress(*crushed2_result));
    verify_json_equal(input3, *crusher.try_uncrush_decompress(*crushed3_result));

    crusher.reset();

    auto crushed4_result = crusher.try_compress_crush(input1);
    auto crushed5_result = crusher.try_compress_crush(input2);
    auto crushed6_result = crusher.try_compress_crush(input3);
    REQUIRE(crushed4_result);
    REQUIRE(crushed5_result);
    REQUIRE(crushed6_result);

    verify_json_equal(input1, *crusher.try_uncrush_decompress(*crushed4_result));
    verify_json_equal(input2, *crusher.try_uncrush_decompress(*crushed5_result));
    verify_json_equal(input3, *crusher.try_uncrush_decompress(*crushed6_result));
  }

  SECTION("キー集合変化後に reset() して動作する") {
    auto crusher = yase_json::FastCompressCrusher{2};
    auto const input_a1 = R"({"a":1.0})";
    auto const input_a2 = R"({"a":10.0})";
    auto const input_a3 = R"({"a":100.0})";

    auto crushed_a1_result = crusher.try_compress_crush(input_a1);
    auto crushed_a2_result = crusher.try_compress_crush(input_a2);
    auto crushed_a3_result = crusher.try_compress_crush(input_a3);
    REQUIRE(crushed_a1_result);
    REQUIRE(crushed_a2_result);
    REQUIRE(crushed_a3_result);

    verify_json_equal(input_a1, *crusher.try_uncrush_decompress(*crushed_a1_result));
    verify_json_equal(input_a2, *crusher.try_uncrush_decompress(*crushed_a2_result));
    verify_json_equal(input_a3, *crusher.try_uncrush_decompress(*crushed_a3_result));

    crusher.reset();

    auto const input_x1 = R"({"x":9.0,"y":8.0})";
    auto const input_x2 = R"({"x":90.0,"y":80.0})";
    auto const input_x3 = R"({"x":900.0,"y":800.0})";

    auto crushed_x1_result = crusher.try_compress_crush(input_x1);
    auto crushed_x2_result = crusher.try_compress_crush(input_x2);
    auto crushed_x3_result = crusher.try_compress_crush(input_x3);
    REQUIRE(crushed_x1_result);
    REQUIRE(crushed_x2_result);
    REQUIRE(crushed_x3_result);

    verify_json_equal(input_x1, *crusher.try_uncrush_decompress(*crushed_x1_result));
    verify_json_equal(input_x2, *crusher.try_uncrush_decompress(*crushed_x2_result));
    verify_json_equal(input_x3, *crusher.try_uncrush_decompress(*crushed_x3_result));
  }
}

TEST_CASE("FastCompressCrusher は辞書構築回で同じ入力を再圧縮しない", "[fast_compress_crusher]") {
  auto crusher = yase_json::FastCompressCrusher{1};
  auto const input1 = R"({"a":"value_1","b":"value_2","c":"value_3"})";
  auto const input2 = R"({"a":"ffffffff","b":"ffffffff","c":"ffffffff"})";

  auto const crushed1 = crusher.try_compress_crush(input1);
  REQUIRE(crushed1);
  auto const crushed2 = crusher.try_compress_crush(input2);
  REQUIRE(crushed2);
  REQUIRE(crusher.dictionary_ready());

  yase_json::FastCompressor compressor;
  auto const compressed2 = compressor.try_compress(input2);
  REQUIRE(compressed2);
  yase_json::FastCrusher direct_crusher;
  auto const expected = direct_crusher.try_crush(*compressed2);
  REQUIRE(expected);
  REQUIRE(*crushed2 == *expected);

  auto const restored = crusher.try_uncrush_decompress(*crushed2);
  REQUIRE(restored);
  verify_json_equal(input2, *restored);
}

TEST_CASE("FastCompressCrusher の同一スキーマ・異なる値での辞書構築", "[fast_compress_crusher]") {
  SECTION("warmup_threshold 回のスキーマヒット後に辞書が構築される") {
    auto crusher = yase_json::FastCompressCrusher{2};
    auto const inputs = std::vector<std::string>{
        R"({"a":"value_1","b":1.0})",
        R"({"a":"value_2","b":2.0})",
        R"({"a":"value_3","b":3.0})",
        R"({"a":"value_4","b":4.0})",
    };

    auto const crushed1 = crusher.try_compress_crush(inputs[0]);
    REQUIRE(crushed1);
    REQUIRE_FALSE(crusher.dictionary_ready());

    auto const crushed2 = crusher.try_compress_crush(inputs[1]);
    REQUIRE(crushed2);
    REQUIRE_FALSE(crusher.dictionary_ready());

    auto const crushed3 = crusher.try_compress_crush(inputs[2]);
    REQUIRE(crushed3);
    REQUIRE(crusher.dictionary_ready());

    auto const crushed4 = crusher.try_compress_crush(inputs[3]);
    REQUIRE(crushed4);

    auto const results = std::vector<std::string>{*crushed1, *crushed2, *crushed3, *crushed4};
    for (size_t i = 0; i < inputs.size(); ++i) {
      auto restored = crusher.try_uncrush_decompress(results[i]);
      REQUIRE(restored);
      verify_json_equal(inputs[i], *restored);
    }
  }

  SECTION("スキーマ変化時は辞書がリセットされ再構築される") {
    auto crusher = yase_json::FastCompressCrusher{1};

    auto const crushed1 = crusher.try_compress_crush(R"({"a":1.0,"b":2.0})");
    REQUIRE(crushed1);
    REQUIRE_FALSE(crusher.dictionary_ready());

    auto const crushed2 = crusher.try_compress_crush(R"({"a":10.0,"b":20.0})");
    REQUIRE(crushed2);
    REQUIRE(crusher.dictionary_ready());

    auto const crushed3 = crusher.try_compress_crush(R"({"x":1.0,"y":2.0})");
    REQUIRE(crushed3);
    REQUIRE_FALSE(crusher.dictionary_ready());

    auto const crushed4 = crusher.try_compress_crush(R"({"x":10.0,"y":20.0})");
    REQUIRE(crushed4);
    REQUIRE(crusher.dictionary_ready());

    auto const inputs = std::vector<std::string>{
        R"({"a":1.0,"b":2.0})",
        R"({"a":10.0,"b":20.0})",
        R"({"x":1.0,"y":2.0})",
        R"({"x":10.0,"y":20.0})",
    };
    auto const results = std::vector<std::string>{*crushed1, *crushed2, *crushed3, *crushed4};
    for (size_t i = 0; i < inputs.size(); ++i) {
      auto restored = crusher.try_uncrush_decompress(results[i]);
      REQUIRE(restored);
      verify_json_equal(inputs[i], *restored);
    }
  }

  SECTION("FastCompressor がスキーマキャッシュヒットと世代を報告する") {
    yase_json::FastCompressor compressor;

    auto const result1 = compressor.try_compress(R"({"a":1.0,"b":2.0})");
    REQUIRE(result1);
    REQUIRE_FALSE(compressor.last_schema_hit());
    auto const generation1 = compressor.schema_generation();

    auto const result2 = compressor.try_compress(R"({"a":3.0,"b":4.0})");
    REQUIRE(result2);
    REQUIRE(compressor.last_schema_hit());
    REQUIRE(compressor.schema_generation() == generation1);

    auto const result3 = compressor.try_compress(R"({"x":5.0,"y":6.0})");
    REQUIRE(result3);
    REQUIRE_FALSE(compressor.last_schema_hit());
    REQUIRE(compressor.schema_generation() != generation1);
  }
}

TEST_CASE("FastCompressCrusher の出力の意味的等価性", "[fast_compress_crusher]") {
  SECTION("try_compress_crush の出力が通常パスと意味的に等価") {
    auto compressor = yase_json::FastCompressor{};
    auto crusher = yase_json::FastCrusher{};
    auto fast = yase_json::FastCompressCrusher{2};

    auto const inputs = {
      R"({"key_0":1.0,"key_1":2.0,"key_2":3.0})",
      R"({"key_0":10.0,"key_1":20.0,"key_2":30.0})",
      R"({"key_0":100.0,"key_1":200.0,"key_2":300.0})",
      R"({"key_0":1000.0,"key_1":2000.0,"key_2":3000.0})",
    };

    auto input_vec = std::vector<std::string>{inputs.begin(), inputs.end()};
    for (auto const& input : input_vec) {
      // 通常パス: try_compress → try_crush → try_uncrush → try_decompress
      auto compressed_result = compressor.try_compress(input);
      REQUIRE(compressed_result);
      auto crushed_result = yase_json::try_crush(*compressed_result);
      REQUIRE(crushed_result);
      auto uncrushed_result = yase_json::try_uncrush(*crushed_result);
      REQUIRE(uncrushed_result);
      auto normal_result = yase_json::try_decompress(*uncrushed_result);
      REQUIRE(normal_result);

      // Fast パス
      auto fast_crushed_result = fast.try_compress_crush(input);
      REQUIRE(fast_crushed_result);
      auto fast_result = fast.try_uncrush_decompress(*fast_crushed_result);
      REQUIRE(fast_result);

      // 意味的に等価であること
      verify_json_equal(*normal_result, *fast_result);
    }
  }
}
