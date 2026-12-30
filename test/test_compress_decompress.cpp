#include <catch2/catch_all.hpp>
#include <glaze/glaze.hpp>

#include "yase-json/compress.hpp"
#include "yase-json/decompress.hpp"

TEST_CASE("Base62 encoding/decoding", "[base62]") {
  SECTION("Encode/Decode symmetry") {
    for (uint64_t i = 0; i < 1000; ++i) {
      auto encoded = yase_json::detail::to_base62(i);
      auto decoded_result = yase_json::detail::from_base62(encoded);
      REQUIRE(decoded_result);
      REQUIRE(i == *decoded_result);
    }
  }
}

TEST_CASE("Compressor and Decompressor symmetry", "[compression]") {
  auto test_symmetry = [&](std::string_view json_str) {
    auto compressed_result = yase_json::try_compress(json_str);
    REQUIRE(compressed_result);
    auto const& compressed = *compressed_result;

    auto decompressed_result = yase_json::try_decompress(compressed);
    REQUIRE(decompressed_result);
    auto const& decompressed = *decompressed_result;

    glz::generic original_parsed, decompressed_parsed;
    auto ec_read_orig = glz::read_json(original_parsed, json_str);
    REQUIRE(ec_read_orig == 0); // Assert success
    auto ec_read_decomp = glz::read_json(decompressed_parsed, decompressed);
    REQUIRE(ec_read_decomp == 0); // Assert success

    std::string original_out, decompressed_out;
    auto ec_write_orig = glz::write_json(original_parsed, original_out);
    REQUIRE(ec_write_orig == 0); // Assert success
    auto ec_write_decomp = glz::write_json(decompressed_parsed, decompressed_out);
    REQUIRE(ec_write_decomp == 0); // Assert success

    REQUIRE(original_out == decompressed_out);
  };

  SECTION("Simple string") {
    test_symmetry(R"("hello world")");
  }

  SECTION("Simple object") {
    test_symmetry(R"({"key1":"value1","key2":123.0})");
  }

  SECTION("Simple array") {
    test_symmetry(R"(["a","b","c",1.0,2.0])");
  }

  SECTION("Nested structure") {
    test_symmetry(R"({
      "obj": {"inner": "val"},
      "arr": [1.0, 2.0, {"x": "y"}],
      "str": "redundant",
      "str2": "redundant"
    })");
  }

  SECTION("Redundant data compression") {
    std::string redundant_str = R"([
      {"name": "item", "val": 1.0},
      {"name": "item", "val": 1.0},
      {"name": "item", "val": 1.0}
    ])";

    auto compressed_result = yase_json::try_compress(redundant_str);
    REQUIRE(compressed_result);
    auto const& compressed = *compressed_result;

    glz::generic compressed_parsed;
    auto ec_read_compressed = glz::read_json(compressed_parsed, compressed);
    REQUIRE(ec_read_compressed == 0);

    auto decompressed_result = yase_json::try_decompress(compressed);
    REQUIRE(decompressed_result);
    auto const& decompressed = *decompressed_result;

    glz::generic original_parsed, decompressed_parsed;
    auto ec_read_orig_redundant = glz::read_json(original_parsed, redundant_str);
    REQUIRE(ec_read_orig_redundant == 0);
    auto ec_read_decomp_redundant = glz::read_json(decompressed_parsed, decompressed);
    REQUIRE(ec_read_decomp_redundant == 0);
    std::string original_out, decompressed_out;
    REQUIRE(glz::write_json(original_parsed, original_out) == 0);
    REQUIRE(glz::write_json(decompressed_parsed, decompressed_out) == 0);
    REQUIRE(original_out == decompressed_out);
  }
}

TEST_CASE("prepare_json rewrites only wide integer tokens outside strings", "[compression][regression]") {
  auto const plain = std::string{R"({"s":"12345678901234567890","a":123456789012345})"};
  auto const plain_prepared = yase_json::detail::prepare_json(plain);
  REQUIRE(plain_prepared);
  REQUIRE_FALSE(plain_prepared->rewritten);
  REQUIRE(plain_prepared->marker_prefix.empty());
  REQUIRE(plain_prepared->view(plain) == plain);

  auto const wide_json = std::string{R"({"id":12345678901234567890})"};
  auto const wide_prepared = yase_json::detail::prepare_json(wide_json);
  REQUIRE(wide_prepared);
  REQUIRE(wide_prepared->rewritten);
  REQUIRE_FALSE(wide_prepared->marker_prefix.empty());
  REQUIRE(wide_prepared->view(wide_json).find("\\u00") != std::string_view::npos);

  auto const safe_json = std::string{R"({"id":9007199254740991})"};
  auto const safe_prepared = yase_json::detail::prepare_json(safe_json);
  REQUIRE(safe_prepared);
  REQUIRE_FALSE(safe_prepared->rewritten);

  auto const bad_json = std::string{R"([12345678901234567890, ])"};
  REQUIRE_FALSE(yase_json::try_compress(bad_json));

  auto const escaped = std::string{R"({"id":12345678901234567890,"s":"\u0000n|1"})"};
  auto const escaped_prepared = yase_json::detail::prepare_json(escaped);
  REQUIRE(escaped_prepared);
  REQUIRE(escaped_prepared->marker_prefix != std::string(1, '\0'));

  auto all_controls = std::string{R"({"id":12345678901234567890,"s":")"};
  for (int code = 0; code < 0x20; ++code) {
    if (code == '\b' || code == '\t' || code == '\n' || code == '\f' || code == '\r') {
      continue;
    }
    constexpr auto hex = std::string_view{"0123456789abcdef"};
    all_controls += "\\u00";
    all_controls.push_back(hex[code >> 4]);
    all_controls.push_back(hex[code & 0xF]);
  }
  all_controls += R"("})";
  auto const controls_prepared = yase_json::detail::prepare_json(all_controls);
  REQUIRE(controls_prepared);
  REQUIRE(controls_prepared->rewritten);
  REQUIRE(controls_prepared->marker_prefix.size() >= 2);

  for (auto const* invalid : {
         R"({"x":--1234567890123456})",
         R"({"x":12345678-90123456})",
         R"({"x":1234567890123456+1})",
         R"({"x":1234567890123456-})",
         R"({"id":01234567890123456})",
         R"({"id":-01234567890123456})",
         R"({1234567890123456:1})",
         R"({"a":1, 1234567890123456 : 2})",
       }) {
    REQUIRE_FALSE(yase_json::try_compress(invalid));
  }

  auto const huge = std::string{"{\"id\":1"} + std::string(309, '0') + "}";
  REQUIRE_FALSE(yase_json::try_compress(huge));
}

TEST_CASE("Runtime compression preserves 64-bit integer precision", "[compression][regression]") {
  auto roundtrip = [](std::string_view json_str) -> std::string {
    auto compressed = yase_json::try_compress(json_str);
    REQUIRE(compressed);
    auto decompressed = yase_json::try_decompress(*compressed);
    REQUIRE(decompressed);
    return *decompressed;
  };

  SECTION("uint64 beyond 2^53") {
    REQUIRE(roundtrip(R"({"id":9007199254740992})") == R"({"id":9007199254740992})");
    REQUIRE(roundtrip(R"({"id":9007199254740993})") == R"({"id":9007199254740993})");
    REQUIRE(roundtrip(R"({"id":12345678901234567890})") == R"({"id":12345678901234567890})");
    REQUIRE(roundtrip(R"({"id":18446744073709551615})") == R"({"id":18446744073709551615})");
  }

  SECTION("int64 beyond 2^53") {
    REQUIRE(roundtrip(R"({"id":-9007199254740993})") == R"({"id":-9007199254740993})");
    REQUIRE(roundtrip(R"({"id":-9223372036854775808})") == R"({"id":-9223372036854775808})");
    REQUIRE(roundtrip(R"({"id":9223372036854775807})") == R"({"id":9223372036854775807})");
  }

  SECTION("beyond 64-bit range falls back to double precision") {
    REQUIRE(roundtrip(R"({"id":18446744073709551616})") == R"({"id":18446744073709552000})");
    REQUIRE(roundtrip(R"({"id":-9223372036854775809})") == R"({"id":-9223372036854776000})");
  }

  SECTION("exponent notation avoids the glaze u64 atoi bugs") {
    REQUIRE(roundtrip(R"({"x":-10e18})") == R"({"x":-10000000000000000000})");
    REQUIRE(roundtrip(R"({"x":1e0001})") == R"({"x":10})");
    REQUIRE(roundtrip(R"({"x":1e0100})") == R"({"x":1E100})");
    REQUIRE(roundtrip(R"({"x":-12345678901234e4})") == R"({"x":-123456789012340000})");
  }

  SECTION("wide integer mixed with exponent notation keeps both values") {
    REQUIRE(roundtrip(R"({"id":12345678901234567890,"x":1e-3})") ==
            R"({"id":12345678901234567890,"x":0.001})");
    REQUIRE(roundtrip(R"({"id":-9007199254740993,"x":-10e18})") ==
            R"({"id":-9007199254740993,"x":-10000000000000000000})");
  }

  SECTION("deep nesting is rejected safely") {
    auto const deep = std::string(600, '[') + "12345678901234567890" + std::string(600, ']');
    auto const compressed = yase_json::try_compress(deep);
    REQUIRE_FALSE(compressed);

    auto const decompressed = yase_json::try_decompress(std::string(600, '[') + std::string(600, ']'));
    REQUIRE_FALSE(decompressed);
  }
}

TEST_CASE("Compressor matches compress-json format", "[compression][compatibility]") {
  auto constexpr sample_json = R"({
  "key_0": 83.65503238356673,
  "key_1": 89.95409841521338,
  "key_2": 47.44338696958149,
  "key_3": 94.43725005738578,
  "key_4": 0.36392421970924826,
  "key_5": 68.47659554361542,
  "key_6": 14.436310626403683,
  "key_7": 31.42182555594355,
  "key_8": 40.578482117782904,
  "key_9": 4.781149012078
})";

  auto constexpr expected_compressed = R"([["key_0","key_1","key_2","key_3","key_4","key_5","key_6","key_7","key_8","key_9","a|0|1|2|3|4|5|6|7|8|9","n|1L.Ah7S1YY0","n|1R.NelL46Sh","n|l.QkCCYIhk","n|1W.OrxaDYwo","n|0.:4doudMnW31","n|16.6xcghesU","n|E.1lh6nCSTS","n|V.FiSW6K6e","n|e.1sDjrK3D9","n|4.FJsCQPj","o|A|B|C|D|E|F|G|H|I|J|K"],"L"])";

  SECTION("compress uses the same encoded payload as compress-json") {
    auto result = yase_json::try_compress(sample_json);
    REQUIRE(result);
    REQUIRE(*result == expected_compressed);
  }

  SECTION("decompress accepts compress-json encoded payloads") {
    auto decompressed_result = yase_json::try_decompress(expected_compressed);
    REQUIRE(decompressed_result);
    auto const& decompressed = *decompressed_result;

    glz::generic original_parsed, decompressed_parsed;
    REQUIRE(glz::read_json(original_parsed, sample_json) == 0);
    REQUIRE(glz::read_json(decompressed_parsed, decompressed) == 0);

    auto original_out = std::string{};
    auto decompressed_out = std::string{};
    REQUIRE(glz::write_json(original_parsed, original_out) == 0);
    REQUIRE(glz::write_json(decompressed_parsed, decompressed_out) == 0);
    REQUIRE(original_out == decompressed_out);
  }
}

TEST_CASE("Schema cache is collision-free for keys containing commas", "[compression][regression]") {
  auto roundtrip_equal = [](std::string_view json_str) {
    auto compressed = yase_json::try_compress(json_str);
    REQUIRE(compressed);
    auto decompressed = yase_json::try_decompress(*compressed);
    REQUIRE(decompressed);

    glz::generic orig, dec;
    REQUIRE(glz::read_json(orig, json_str) == 0);
    REQUIRE(glz::read_json(dec, *decompressed) == 0);
    std::string os, ds;
    REQUIRE(glz::write_json(orig, os) == 0);
    REQUIRE(glz::write_json(dec, ds) == 0);
    REQUIRE(os == ds);
  };

  SECTION("same key count with comma-containing keys") {
    roundtrip_equal(R"([{"a,b":1,"c":2},{"a":1,"b,c":2}])");
  }

  SECTION("different key count with comma-containing keys") {
    roundtrip_equal(R"([{"a,b":1},{"a":1,"b":2}])");
  }
}

TEST_CASE("Strings with special prefix survive round-trip (Bug A regression)", "[compression][regression]") {
  auto test_string_value = [&](std::string_view payload) {
    // payload is a JSON string value that looks like internal encoding
    auto json = std::string{"\""} + std::string{payload} + "\"";
    auto compressed_result = yase_json::try_compress(json);
    REQUIRE(compressed_result);
    auto const& compressed = *compressed_result;

    auto decompressed_result = yase_json::try_decompress(compressed);
    REQUIRE(decompressed_result);
    auto const& decompressed = *decompressed_result;

    glz::generic orig, decomp;
    REQUIRE(glz::read_json(orig, json) == 0);
    REQUIRE(glz::read_json(decomp, decompressed) == 0);
    std::string o, d;
    REQUIRE(glz::write_json(orig, o) == 0);
    REQUIRE(glz::write_json(decomp, d) == 0);
    REQUIRE(o == d);
  };

  SECTION("N| prefix strings") {
    test_string_value("N|+");
    test_string_value("N|-");
    test_string_value("N|0");
    test_string_value("N|x");
    test_string_value("N|hello");
  }

  SECTION("other encoded-like prefixes") {
    test_string_value("a|foo");
    test_string_value("b|T");
    test_string_value("n|123");
    test_string_value("o|bar");
    test_string_value("s|baz");
  }

  SECTION("object containing N| string values") {
    auto json = R"({"k":"N|+","k2":"N|x"})";
    auto compressed_result = yase_json::try_compress(json);
    REQUIRE(compressed_result);
    auto const& compressed = *compressed_result;

    auto decompressed_result = yase_json::try_decompress(compressed);
    REQUIRE(decompressed_result);
    auto const& decompressed = *decompressed_result;

    glz::generic o, d;
    REQUIRE(glz::read_json(o, json) == 0);
    REQUIRE(glz::read_json(d, decompressed) == 0);
    std::string os, ds;
    REQUIRE(glz::write_json(o, os) == 0);
    REQUIRE(glz::write_json(d, ds) == 0);
    REQUIRE(os == ds);
  }

  SECTION("free function API round-trip") {
    auto json = R"({"x":"N|+"})";
    auto compressed_result = yase_json::try_compress(json);
    REQUIRE(compressed_result);
    auto const& compressed = *compressed_result;

    auto decompressed_result = yase_json::try_decompress(compressed);
    REQUIRE(decompressed_result);
    auto const& decompressed = *decompressed_result;

    glz::generic o, d;
    REQUIRE(glz::read_json(o, json) == 0);
    REQUIRE(glz::read_json(d, decompressed) == 0);
    std::string os, ds;
    REQUIRE(glz::write_json(o, os) == 0);
    REQUIRE(glz::write_json(d, ds) == 0);
    REQUIRE(os == ds);
  }
}

TEST_CASE("Streaming try_decompress key order, duplicates, and hash-path regression", "[decompress][regression]") {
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

  SECTION("unsorted schema preserves schema key order") {
    auto const compressed = make_compressed(
      {"z", "a", "m", "a|0|1|2", "n|1", "n|2", "n|3", "o|3|4|5|6"},
      "7"
    );
    auto const decompressed = yase_json::try_decompress(compressed);
    REQUIRE(decompressed);
    REQUIRE(*decompressed == R"({"z":1,"a":2,"m":3})");
  }

  SECTION("duplicate keys keep first value and validate subsequent values") {
    auto const compressed = make_compressed(
      {"k", "x", "a|0|1|0", "n|1", "n|2", "n|3", "o|2|3|4|5"},
      "6"
    );
    auto const decompressed = yase_json::try_decompress(compressed);
    REQUIRE(decompressed);
    REQUIRE(*decompressed == R"({"k":1,"x":2})");

    // 2件目以降の重複キーの値も検証され、不正値（Infinity）はエラーになる
    auto const invalid_dup = make_compressed(
      {"k", "a|0|0", "n|1", "N|+", "o|1|2|3"},
      "4"
    );
    auto const invalid_result = yase_json::try_decompress(invalid_dup);
    REQUIRE_FALSE(invalid_result);

    // 同一スキーマを再利用する複数オブジェクトでも先勝ち出力が維持される
    auto const array_dup = make_compressed(
      {"k", "x", "a|0|1|0", "n|1", "n|2", "n|3", "o|2|3|4|5", "o|2|5|4|3", "a|6|7"},
      "8"
    );
    auto const array_result = yase_json::try_decompress(array_dup);
    REQUIRE(array_result);
    REQUIRE(*array_result == R"([{"k":1,"x":2},{"k":3,"x":2}])");
  }

  SECTION("schema with 17+ keys exercises hash-based duplicate detection") {
    // 18 個の未ソートユニークキー（key_count > 16 のハッシュ経路）
    {
      auto values = std::vector<std::string>{};
      auto schema_enc = std::string{"a"};
      auto expected = std::string{"{"};
      for (int i = 0; i < 18; ++i) {
        auto const key = "k" + std::to_string(17 - i);
        values.push_back(key);
        schema_enc.push_back('|');
        schema_enc += yase_json::detail::to_base62(static_cast<size_t>(i));
        if (i > 0) {
          expected.push_back(',');
        }
        expected += "\"" + key + "\":" + std::to_string(i);
      }
      expected.push_back('}');
      auto const schema_idx = values.size();
      values.push_back(schema_enc);

      auto obj_enc = std::string{"o|"} + yase_json::detail::to_base62(schema_idx);
      for (int i = 0; i < 18; ++i) {
        auto const val_idx = values.size();
        values.push_back("n|" + yase_json::detail::to_base62(static_cast<size_t>(i)));
        obj_enc.push_back('|');
        obj_enc += yase_json::detail::to_base62(val_idx);
      }
      auto const root_idx = values.size();
      values.push_back(obj_enc);

      auto const compressed = make_compressed(values, yase_json::detail::to_base62(root_idx));
      auto const decompressed = yase_json::try_decompress(compressed);
      REQUIRE(decompressed);
      REQUIRE(*decompressed == expected);
    }

    // 18 キーで重複あり（index 0 と 17、index 5 と 12 が重複）
    {
      auto values = std::vector<std::string>{};
      for (int i = 0; i < 16; ++i) {
        values.push_back("u" + std::to_string(15 - i));
      }
      auto const key_indices = std::vector<size_t>{
        0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 5, 12, 13, 14, 15, 0
      };
      auto schema_enc = std::string{"a"};
      for (auto const idx : key_indices) {
        schema_enc.push_back('|');
        schema_enc += yase_json::detail::to_base62(idx);
      }
      auto const schema_idx = values.size();
      values.push_back(schema_enc);

      auto obj_enc = std::string{"o|"} + yase_json::detail::to_base62(schema_idx);
      for (int i = 0; i < 18; ++i) {
        auto const val_idx = values.size();
        values.push_back("n|" + yase_json::detail::to_base62(static_cast<size_t>(i + 1)));
        obj_enc.push_back('|');
        obj_enc += yase_json::detail::to_base62(val_idx);
      }
      auto const root_idx = values.size();
      values.push_back(obj_enc);

      auto expected = std::string{"{"};
      auto first = true;
      for (size_t pos = 0; pos < key_indices.size(); ++pos) {
        if (pos == 12 || pos == 17) {
          continue;
        }
        if (!first) {
          expected.push_back(',');
        }
        first = false;
        expected += "\"" + values[key_indices[pos]] + "\":" + std::to_string(pos + 1);
      }
      expected.push_back('}');

      auto const compressed = make_compressed(values, yase_json::detail::to_base62(root_idx));
      auto const decompressed = yase_json::try_decompress(compressed);
      REQUIRE(decompressed);
      REQUIRE(*decompressed == expected);

      // ハッシュ経路でも重複キー側の不正値はエラーになる
      auto invalid_values = values;
      invalid_values[schema_idx + 18] = "N|+";
      auto const invalid_compressed = make_compressed(invalid_values, yase_json::detail::to_base62(root_idx));
      auto const invalid_result = yase_json::try_decompress(invalid_compressed);
      REQUIRE_FALSE(invalid_result);
    }
  }
}
