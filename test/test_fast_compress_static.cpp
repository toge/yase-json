
#include <catch2/catch_all.hpp>
#include <string>
#include <type_traits>

#include "yase-json/fast_compress.hpp"

#ifdef YASE_JSON_HAS_FROZENCHARS
#error "runtime headers must not auto-detect frozenchars"
#endif

static_assert(!std::is_convertible_v<yase_json::StaticFastCompressor<"name">*,
                                      yase_json::FastCompressor*>);

TEST_CASE("StaticFastCompressor のフィールド選択", "[fast_compress]") {
  yase_json::StaticFastCompressor<"name", "age"> compressor;

  std::string json = R"({"name": "toge", "age": 25, "gender": "male"})";
  auto compressed_result = compressor.try_compress(json);
  REQUIRE(compressed_result);
  auto const& compressed = *compressed_result;

  // The compressed output should only contain "name" and "age"

  REQUIRE(compressed.find("gender") == std::string::npos);
  REQUIRE(compressed.find("name") != std::string::npos);
  REQUIRE(compressed.find("age") != std::string::npos);
}
