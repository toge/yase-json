#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

#include <glaze/glaze.hpp>

#include "yase-json/compress.hpp"
#include "yase-json/crush.hpp"
#include "yase-json/decompress.hpp"
#include "yase-json/fast_compress.hpp"

namespace {

using Clock = std::chrono::high_resolution_clock;

/// @brief 通常圧縮ベンチマークの計測結果
struct BenchResult {
  std::string label;
  size_t original_size{};
  size_t compressed_size{};
  double compress_ms{};
  double decompress_ms{};
  size_t iterations{};
};

/// @brief 高速版ベンチマークの計測結果
struct FastBenchResult {
  std::string label;
  size_t original_size{};
  size_t output_size{};
  double baseline_ms{};
  double fast_ms{};
  size_t iterations{};
};

/// @brief 小さな JSON サンプルを生成する
auto make_small_json() -> std::string {
  return R"({
    "id": 42,
    "name": "alice",
    "active": true,
    "score": 98.5,
    "tags": ["dev", "cpp", "json"],
    "meta": {
      "created": "2026-01-15T10:30:00Z",
      "updated": "2026-06-11T12:00:00Z",
      "version": 3,
      "checksum": "a1b2c3d4e5f6"
    },
    "config": {
      "theme": "dark",
      "locale": "ja-JP",
      "notifications": false,
      "timeout": 30000
    },
    "items": [
      {"id": 1, "val": "foo"},
      {"id": 2, "val": "bar"},
      {"id": 3, "val": "baz"}
    ]
  })";
}

/// @brief 中規模の JSON サンプルを生成する
auto make_medium_json() -> std::string {
  auto json = std::string{};
  json += R"([)";
  for (int i = 0; i < 500; ++i) {
    json += R"({"id":)" + std::to_string(i) +
            R"(,"type":"event")" +
            R"(,"action":"click")" +
            R"(,"label":"btn_)" + std::to_string(i % 20) + R"(")" +
            R"(,"value":)" + std::to_string(i * 1.5) +
            R"(,"meta":{"browser":"Chrome","os":"Linux","screen":"1920x1080","ts":")" +
            "2026-06-11T" +
            (i / 60 < 10 ? "0" : "") + std::to_string(i / 60) + ":" +
            (i % 60 < 10 ? "0" : "") + std::to_string(i % 60) + ":00Z" +
            R"("})" +
            R"(,"tags":[)" +
            R"("dev",)" +
            (i % 3 == 0 ? R"("critical")" : R"("normal")") +
            R"(]})";
    if (i < 499) {
      json += ",";
    }
  }
  json += R"(])";
  return json;
}

/// @brief 大規模の JSON サンプルを生成する
auto make_large_json() -> std::string {
  auto json = std::string{};
  json += R"({"records":[)";
  for (int i = 0; i < 3000; ++i) {
    auto group_id = i / 100;
    json += R"({"uid":")" + std::to_string(10000 + i) + R"(")"
            R"(,"gid":)" + std::to_string(group_id) +
            R"(,"type":"item")" +
            R"(,"status":)" + (i % 4 == 0 ? "true" : "false") +
            R"(,"priority":)" + std::to_string(i % 5) +
            R"(,"data":{"label":"item_)" + std::to_string(i % 50) + R"(")" +
            R"(,"count":)" + std::to_string(i * 10) +
            R"(,"ratio":)" + std::to_string(1.0 / (i + 1)) +
            R"(,"nested":{"a":)" + std::to_string(i) +
            R"(,"b":)" + std::to_string(i * 2) +
            R"(,"c":)" + std::to_string(i * 3) +
            R"(,"inner":[)" + std::to_string(i) + "," + std::to_string(i + 1) + "," + std::to_string(i + 2) +
            R"(]}}})";
    if (i < 2999) {
      json += ",";
    }
  }
  json += R"(],"total":)" + std::to_string(3000) +
          R"(,"page":1})";
  return json;
}

/// @brief 同一スキーマのフラット JSON オブジェクト（FastCompressor 向け）を生成する
auto make_flat_schema_object(int const field_count, int const variant) -> std::string {
  auto json = std::string{"{"};
  for (int i = 0; i < field_count; ++i) {
    if (i > 0) {
      json.push_back(',');
    }
    json += "\"field_" + std::to_string(i) + "\":";
    if (i % 3 == 0) {
      json += std::to_string(variant * 100 + i);
    } else if (i % 3 == 1) {
      json += "\"val_" + std::to_string((variant + i) % 16) + "\"";
    } else {
      json += ((variant + i) % 2 == 0) ? "true" : "false";
    }
  }
  json.push_back('}');
  return json;
}

/// @brief 繰り返し構造を持つ JSON（FastCrusher 向け）を生成する
auto make_crush_payload(int const item_count, int const offset) -> std::string {
  auto json = std::string{R"({"items":[)"};
  for (int i = 0; i < item_count; ++i) {
    if (i > 0) {
      json.push_back(',');
    }
    json += R"({"id":)" + std::to_string(offset + i) +
            R"(,"name":"user_)" + std::to_string((offset + i) % 50) +
            R"(","status":"active","category":"electronics","region":"ap-northeast-1","tier":"enterprise"})";
  }
  json += "]}";
  return json;
}

/**
 * @brief 2 つの JSON が意味的に等しいか検証する
 * @param original 元の JSON
 * @param decompressed 比較対象の JSON
 * @return 等しければ true
 */
auto roundtrip_verify(std::string_view original, std::string_view decompressed) -> bool {
  glz::generic orig_parsed, dec_parsed;
  if (glz::read_json(orig_parsed, original)) {
    return false;
  }
  if (glz::read_json(dec_parsed, decompressed)) {
    return false;
  }
  std::string orig_out, dec_out;
  if (glz::write_json(orig_parsed, orig_out)) {
    return false;
  }
  if (glz::write_json(dec_parsed, dec_out)) {
    return false;
  }
  return orig_out == dec_out;
}

/**
 * @brief 通常の圧縮・展開ベンチマークを実行する
 * @param label 結果に表示する識別名
 * @param json 対象の JSON
 * @param iterations 計測回数
 * @return 計測結果
 */
auto run_benchmark(std::string const& label, std::string const& json, int iterations) -> BenchResult {
  // warm-up: one compress + decompress to populate caches, verification
  auto warm_compressed_result = yase_json::try_compress(json);
  if (!warm_compressed_result) {
    std::cerr << "COMPRESS FAILED: " << label << " - " << warm_compressed_result.error().message << "\n";
    std::exit(EXIT_FAILURE);
  }
  auto const& warm_compressed = *warm_compressed_result;

  auto warm_decompressed_result = yase_json::try_decompress(warm_compressed);
  if (!warm_decompressed_result) {
    std::cerr << "DECOMPRESS FAILED: " << label << " - " << warm_decompressed_result.error().message << "\n";
    std::exit(EXIT_FAILURE);
  }
  auto const& warm_decompressed = *warm_decompressed_result;

  if (!roundtrip_verify(json, warm_decompressed)) {
    std::cerr << "VERIFICATION FAILED: " << label << "\n";
    std::exit(EXIT_FAILURE);
  }

  // measure compress
  auto const comp_start = Clock::now();
  std::string last_compressed;
  for (int i = 0; i < iterations; ++i) {
    auto result = yase_json::try_compress(json);
    if (!result) {
      std::cerr << "COMPRESS FAILED during benchmark\n";
      std::exit(EXIT_FAILURE);
    }
    last_compressed = std::move(*result);
  }
  auto const comp_end = Clock::now();

  // measure decompress
  auto const dec_start = Clock::now();
  std::string last_decompressed;
  for (int i = 0; i < iterations; ++i) {
    auto result = yase_json::try_decompress(last_compressed);
    if (!result) {
      std::cerr << "DECOMPRESS FAILED during benchmark\n";
      std::exit(EXIT_FAILURE);
    }
    last_decompressed = std::move(*result);
  }
  auto const dec_end = Clock::now();

  auto const comp_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(comp_end - comp_start).count();
  auto const dec_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(dec_end - dec_start).count();

  return {
    .label = label,
    .original_size = json.size(),
    .compressed_size = warm_compressed.size(),
    .compress_ms = comp_ns / 1.0e6 / iterations,
    .decompress_ms = dec_ns / 1.0e6 / iterations,
    .iterations = static_cast<size_t>(iterations),
  };
}

/// @brief 同一スキーマの連続圧縮で try_compress と FastCompressor を比較計測する
auto run_fast_compressor_benchmark(std::string const& label, std::array<std::string, 2> const& payloads,
                                   int const iterations) -> FastBenchResult {
  yase_json::FastCompressor fast;
  // 初回でスキーマ学習、2回目でスキーマヒットと復元を検証
  auto const warm0 = fast.try_compress(payloads[0]);
  if (!warm0) {
    std::cerr << "FAST COMPRESS WARMUP FAILED: " << label << " - " << warm0.error().message << "\n";
    std::exit(EXIT_FAILURE);
  }
  auto const warm1 = fast.try_compress(payloads[1]);
  if (!warm1 || !fast.last_schema_hit()) {
    std::cerr << "FAST COMPRESS SCHEMA HIT FAILED: " << label << "\n";
    std::exit(EXIT_FAILURE);
  }
  auto const dec1 = yase_json::try_decompress(*warm1);
  if (!dec1 || !roundtrip_verify(payloads[1], *dec1)) {
    std::cerr << "FAST COMPRESS VERIFICATION FAILED: " << label << "\n";
    std::exit(EXIT_FAILURE);
  }

  auto const base_start = Clock::now();
  std::string last_base;
  for (int i = 0; i < iterations; ++i) {
    auto res = yase_json::try_compress(payloads[static_cast<size_t>(i & 1)]);
    if (!res) {
      std::cerr << "BASELINE COMPRESS FAILED during FastCompressor benchmark\n";
      std::exit(EXIT_FAILURE);
    }
    last_base = std::move(*res);
  }
  auto const base_end = Clock::now();

  auto const fast_start = Clock::now();
  std::string last_fast;
  for (int i = 0; i < iterations; ++i) {
    auto res = fast.try_compress(payloads[static_cast<size_t>(i & 1)]);
    if (!res) {
      std::cerr << "FAST COMPRESS FAILED during benchmark\n";
      std::exit(EXIT_FAILURE);
    }
    last_fast = std::move(*res);
  }
  auto const fast_end = Clock::now();

  auto const base_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(base_end - base_start).count();
  auto const fast_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(fast_end - fast_start).count();

  return {
    .label = label,
    .original_size = payloads[0].size(),
    .output_size = last_fast.size(),
    .baseline_ms = base_ns / 1.0e6 / iterations,
    .fast_ms = fast_ns / 1.0e6 / iterations,
    .iterations = static_cast<size_t>(iterations),
  };
}

/// @brief 辞書再利用で try_crush と FastCrusher を比較計測する
auto run_fast_crusher_benchmark(std::string const& label, std::string const& template_input,
                                std::string const& payload, int const baseline_iters,
                                int const fast_iters) -> FastBenchResult {
  yase_json::FastCrusher crusher;
  if (auto const w = crusher.warm_up(template_input); !w) {
    std::cerr << "FAST CRUSHER WARMUP FAILED: " << label << " - " << w.error().message << "\n";
    std::exit(EXIT_FAILURE);
  }

  auto const warm_fast = crusher.try_crush(payload);
  if (!warm_fast) {
    std::cerr << "FAST CRUSHER FAILED: " << label << " - " << warm_fast.error().message << "\n";
    std::exit(EXIT_FAILURE);
  }
  auto const uncrushed = crusher.try_uncrush(*warm_fast);
  if (!uncrushed || *uncrushed != payload) {
    std::cerr << "FAST CRUSHER VERIFICATION FAILED: " << label << "\n";
    std::exit(EXIT_FAILURE);
  }

  auto const base_start = Clock::now();
  std::string last_base;
  for (int i = 0; i < baseline_iters; ++i) {
    auto res = yase_json::try_crush(payload);
    if (!res) {
      std::cerr << "BASELINE CRUSH FAILED during FastCrusher benchmark\n";
      std::exit(EXIT_FAILURE);
    }
    last_base = std::move(*res);
  }
  auto const base_end = Clock::now();

  auto const fast_start = Clock::now();
  std::string last_fast;
  for (int i = 0; i < fast_iters; ++i) {
    auto res = crusher.try_crush(payload);
    if (!res) {
      std::cerr << "FAST CRUSHER FAILED during benchmark\n";
      std::exit(EXIT_FAILURE);
    }
    last_fast = std::move(*res);
  }
  auto const fast_end = Clock::now();

  auto const base_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(base_end - base_start).count();
  auto const fast_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(fast_end - fast_start).count();

  return {
    .label = label,
    .original_size = payload.size(),
    .output_size = last_fast.size(),
    .baseline_ms = base_ns / 1.0e6 / baseline_iters,
    .fast_ms = fast_ns / 1.0e6 / fast_iters,
    .iterations = static_cast<size_t>(fast_iters),
  };
}

/// @brief バイト数を読みやすい単位の文字列へ変換する
auto format_bytes(size_t bytes) -> std::string {
  if (bytes >= 1024 * 1024) {
    return std::to_string(bytes / (1024.0 * 1024.0)).substr(0, 5) + " MB";
  }
  if (bytes >= 1024) {
    return std::to_string(bytes / 1024.0).substr(0, 5) + " KB";
  }
  return std::to_string(bytes) + " B";
}

/// @brief 通常計測用の区切り線を出力する
auto print_separator() { std::cout << "--------------------------------------------------------------\n"; }

/// @brief 通常計測用のヘッダー行を出力する
auto print_header() {
  print_separator();
  std::cout << "| Size       | Original   | Compressed | Ratio  | Compress  | Decompress | Iter |\n";
  print_separator();
}

/**
 * @brief 通常計測の結果行を出力する
 * @param r 計測結果
 */
auto print_result(BenchResult const& r) {
  auto ratio = static_cast<double>(r.compressed_size) / r.original_size * 100.0;
  std::printf("| %-10s | %-10s | %-10s | %5.1f%% | %8.3fms | %9.3fms | %4zu |\n",
              r.label.c_str(),
              format_bytes(r.original_size).c_str(),
              format_bytes(r.compressed_size).c_str(),
              ratio,
              r.compress_ms,
              r.decompress_ms,
              r.iterations);
}

/// @brief 高速版計測用の区切り線を出力する
auto print_fast_separator() { std::cout << "--------------------------------------------------------------------------\n"; }

/**
 * @brief 高速版計測用のヘッダー行を出力する
 * @param baseline_col 比較元の列名
 * @param fast_col 高速版の列名
 */
auto print_fast_header(char const* baseline_col, char const* fast_col) {
  print_fast_separator();
  std::printf("| %-12s | %-10s | %-10s | %-9s | %-9s | %-7s | %4s |\n",
              "Case", "Original", "Output", baseline_col, fast_col, "Speedup", "Iter");
  print_fast_separator();
}

/**
 * @brief 高速版計測の結果行を出力する
 * @param r 計測結果
 */
auto print_fast_result(FastBenchResult const& r) {
  auto const speedup = r.fast_ms > 0.0 ? (r.baseline_ms / r.fast_ms) : 0.0;
  std::printf("| %-12s | %-10s | %-10s | %7.3fms | %7.3fms | %6.2fx | %4zu |\n",
              r.label.c_str(),
              format_bytes(r.original_size).c_str(),
              format_bytes(r.output_size).c_str(),
              r.baseline_ms,
              r.fast_ms,
              speedup,
              r.iterations);
}

} // namespace

/**
 * @brief 各ベンチマークを実行して結果を出力する
 * @return 成功時は 0
 */
int main() {
  std::cout << "=== yase-json Benchmark ===\n\n";

  // generate test data
  std::cout << "Generating test data...\n";
  auto const small = make_small_json();
  auto const medium = make_medium_json();
  auto const large = make_large_json();

  std::cout << "  small:  " << format_bytes(small.size()) << "\n";
  std::cout << "  medium: " << format_bytes(medium.size()) << "\n";
  std::cout << "  large:  " << format_bytes(large.size()) << "\n\n";

  print_header();

  auto const r_small  = run_benchmark("small",  small,  1000);
  print_result(r_small);

  auto const r_medium = run_benchmark("medium", medium, 100);
  print_result(r_medium);

  auto const r_large  = run_benchmark("large",  large,  10);
  print_result(r_large);

  print_separator();

  std::cout << "\n=== FastCompressor Benchmark (same-schema stream) ===\n\n";
  auto const flat_20 = std::array<std::string, 2>{make_flat_schema_object(20, 1), make_flat_schema_object(20, 2)};
  auto const flat_100 = std::array<std::string, 2>{make_flat_schema_object(100, 1), make_flat_schema_object(100, 2)};
  auto const flat_500 = std::array<std::string, 2>{make_flat_schema_object(500, 1), make_flat_schema_object(500, 2)};

  print_fast_header("Compress", "FastComp");
  print_fast_result(run_fast_compressor_benchmark("20 fields", flat_20, 1000));
  print_fast_result(run_fast_compressor_benchmark("100 fields", flat_100, 500));
  print_fast_result(run_fast_compressor_benchmark("500 fields", flat_500, 200));
  print_fast_separator();

  std::cout << "\n=== FastCrusher Benchmark (warmed-up dictionary) ===\n\n";
  auto const crush_small_tmpl = make_crush_payload(5, 0);
  auto const crush_small_in = make_crush_payload(5, 1000);
  auto const crush_med_tmpl = make_crush_payload(60, 0);
  auto const crush_med_in = make_crush_payload(60, 1000);
  auto const crush_large_tmpl = make_crush_payload(300, 0);
  auto const crush_large_in = make_crush_payload(300, 1000);

  print_fast_header("Crush", "FastCrush");
  print_fast_result(run_fast_crusher_benchmark("5 items", crush_small_tmpl, crush_small_in, 100, 500));
  print_fast_result(run_fast_crusher_benchmark("60 items", crush_med_tmpl, crush_med_in, 20, 100));
  print_fast_result(run_fast_crusher_benchmark("300 items", crush_large_tmpl, crush_large_in, 5, 30));
  print_fast_separator();

  std::cout << "\nAll verifications passed. Benchmark complete.\n";
  return 0;
}
