# ベンチマーク

`yase-json` の圧縮・伸長パフォーマンスを測定するベンチマークです。

## 実行方法

```bash
cmake -B build -S . -DYASE_JSON_BUILD_BENCH=ON
cmake --build build
./build/benchmark
```

`YASE_JSON_BUILD_BENCH=ON` を指定するとベンチマーク用実行ファイルがビルドされます。
（通常のテストには影響しません。）

## 測定項目

各サイズのJSONデータに対して以下を計測します:

| 項目 | 説明 |
|---|---|
| Original | 圧縮前のJSONサイズ |
| Compressed | `try_compress()` による圧縮後のサイズ |
| Ratio | 圧縮率 (Compressed / Original) |
| Compress | 圧縮にかかった時間 (平均) |
| Decompress | 伸長にかかった時間 (平均) |

高速 API については、同じスキーマ・辞書を使い回す条件で通常 API と比較します:

| ベンチマーク | 比較対象 | 説明 |
|---|---|---|
| FastCompressor | `try_compress()` vs `FastCompressor` | 同一スキーマの2つのオブジェクトを交互に圧縮 |
| FastCrusher | `try_crush()` vs `FastCrusher` | 辞書をウォームアップしたうえで同一ペイロードを圧縮 |

## 計測環境

- **CPU**: AMD Ryzen 7 7700 8-Core Processor
- **RAM**: 64GB
- **OS**: Fedora Linux 45 (Workstation Edition)
- **Compiler**: GCC 16.2.1
- **C++ Standard**: C++23
- **Build**: `-O3 -march=native`

## 計測結果 (2026-12-30)

### 通常の構造的圧縮

| Size  | Original   | Compressed | Ratio  | Compress  | Decompress | Iter |
|-------|------------|------------|--------|-----------|------------|------|
| small | 508 B      | 483 B      | 95.1%  | 0.009 ms  | 0.003 ms   | 1000 |
| medium| 94.14 KB   | 38.00 KB   | 40.4%  | 1.225 ms  | 0.350 ms   | 100  |
| large | 542.2 KB   | 345.1 KB   | 63.7%  | 11.078 ms | 3.333 ms   | 10   |

### FastCompressor (same-schema stream)

| Case       | Original | Output   | Compress | FastComp | Speedup | Iter |
|------------|----------|----------|----------|----------|---------|------|
| 20 fields  | 330 B    | 426 B    | 0.007 ms | 0.005 ms | 1.35x   | 1000 |
| 100 fields | 1.645 KB | 1.983 KB | 0.033 ms | 0.023 ms | 1.47x   | 500  |
| 500 fields | 8.662 KB | 9.923 KB | 0.183 ms | 0.121 ms | 1.52x   | 200  |

### FastCrusher (warmed-up dictionary)

| Case     | Original | Output   | Crush    | FastCrush | Speedup | Iter |
|----------|----------|----------|----------|-----------|---------|------|
| 5 items  | 596 B    | 166 B    | 1.924 ms | 0.004 ms  | 458.22x | 500  |
| 60 items | 6.905 KB | 604 B    | 15.960 ms | 0.050 ms | 322.34x | 100  |
| 300 items| 34.52 KB | 2.004 KB | 106.797 ms | 0.252 ms | 424.08x | 30   |

### テストデータの性質

| サイズ / ケース | データ構造 | 特徴 |
|----------------|-----------|------|
| small (508B) | 単一のネストされたオブジェクト | 混合型, 短い文字列, 小配列 |
| medium (94KB) | 500要素の配列 | 共通スキーマを持つオブジェクトの繰り返し, タイムスタンプ付き |
| large (542KB) | 3000要素の配列 (ネスト) | 深いネスト, 繰り返しの多い値, 浮動小数点数 |
| FastCompressor | フラットな単一オブジェクト (20 / 100 / 500 フィールド) | 同一キー集合の2オブジェクトを交互に圧縮, 初回スキーマ学習済み |
| FastCrusher | 繰り返し構造の配列 (5 / 60 / 300 items) | 別データで辞書をウォームアップ後に圧縮 |

## 補足

- `try_compress()` / `try_decompress()` はウォームアップ呼び出しを行ったうえで計測しています。
- `FastCompressor` は2回目の呼び出しでスキーマキャッシュヒットを確認してから計測しています。
- `FastCrusher` は事前に辞書をウォームアップし、`try_uncrush()` で復元できることを確認してから計測しています。
- カッコ内の Iter は計測に使用したイテレーション回数です。
- 1000回未満のデータはテーブル総時間が適切な範囲に収まるよう調整しています。
- `FastCompressor` の出力は値テーブルを含むため、フラットな単一オブジェクトでは入力より大きくなります。
