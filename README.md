# yase-json

`yase-json` は、[glaze](https://github.com/stephenberry/glaze)をベースにした、C++ 用の軽量なJSON圧縮・ミニファイライブラリです。
構造的な冗長性を排除するコンプレッサーと、文字列レベルでの圧縮を行うJSONCrushを提供します。
また、すべての公開APIは `std::expected` を返す完全例外フリー構成で、`-fno-exceptions` でもビルドできます。

## 特徴

- **構造的圧縮 (`try_compress` / `try_decompress`)**:
  - [`beenotung/compress-json`](https://github.com/beenotung/compress-json) と互換な values/root 形式で JSON を圧縮します。
  - object / array / string / number / boolean / null の符号化規則は compress-json に合わせています。
  - 配列内の重複オブジェクトなどが非常に多いデータセットで高い圧縮率を発揮します。
- **文字列圧縮 (JSONCrush / `try_crush` / `try_uncrush`)**:
  - [JSONCrush](https://github.com/KilledByAPixel/JSONCrush)にインスパイアされたアルゴリズムで、頻出する部分文字列を未使用の文字に置き換えることで、文字列全体のサイズを削減します。
- **高速な処理**:
  - `glaze` の `glz::generic` を活用し、効率的な JSON 操作を実現しています。
  - Base62のデコードには高速なルックアップテーブルを使用しています。
  - **選択的フィールド圧縮**: 特定のフィールドのみを対象にした高速な圧縮が可能です（静的・動的選択をサポート）。
  - `FastCompressor` / `FastCrusher` / `FastCompressCrusher` によるキャッシュ再利用に対応しています。

## 要件

- **C++23 以上** (C++26推奨)
- **依存ライブラリ**:
  - [glaze](https://github.com/stephenberry/glaze)
  - [Catch2](https://github.com/catchorg/Catch2) (テスト用)

## インストール

`vcpkg` を使用して依存関係を管理することを推奨します。

```bash
# vcpkg.json があるディレクトリで以下を実行してください
cmake -B build -S . -DCMAKE_TOOLCHAIN_FILE=[path/to/vcpkg]/scripts/buildsystems/vcpkg.cmake
cmake --build build
```

## WASI / 例外なし構成

本ライブラリはすべての処理を `std::expected` ベースの `try_*` API として提供しており、例外を送出しません。
そのため `-fno-exceptions` でのビルドが可能で、WASI を含む各環境で同じ API が動作します。
`wasm32-wasip1` / `wasm32-wasip2` は CI で検証済みです（`wasi-sdk` + `wasmtime`）。

エラーは戻り値の `std::expected` から取得します。

```cpp
auto result = yase_json::try_compress(json_str);
if (!result) {
  // result.error().message にエラー内容が入る
  return;
}
std::string compressed = *result;
```

## 使い方

### 構造的圧縮

`yase_json::try_compress` で JSON データを圧縮し、`yase_json::try_decompress` で元に戻します。
圧縮結果は [compress-json](https://github.com/beenotung/compress-json) の出力形式と互換です。

```cpp
#include <iostream>
#include <string>

#include "yase-json/compress.hpp"
#include "yase-json/decompress.hpp"

int main() {
  std::string json_str = R"([{"name":"item","val":1},{"name":"item","val":1}])";

  auto compressed = yase_json::try_compress(json_str);
  if (!compressed) {
    std::cerr << "compress failed: " << compressed.error().message << '\n';
    return 1;
  }
  std::cout << "Compressed: " << *compressed << '\n';

  auto decompressed = yase_json::try_decompress(*compressed);
  if (!decompressed) {
    std::cerr << "decompress failed: " << decompressed.error().message << '\n';
    return 1;
  }
  std::cout << "Decompressed: " << *decompressed << '\n';

  return 0;
}
```

### 高速な構造的圧縮 (FastCompressor)

`yase_json::FastCompressor` を使用して、特定のフィールドのみを対象にした高速な圧縮が可能です。

#### 動的選択 (実行時)

```cpp
#include "yase-json/fast_compress.hpp"

yase_json::FastCompressor compressor;
compressor.set_fields({"name", "age"}); // 圧縮対象フィールドを指定
auto compressed = compressor.try_compress(json_str);
if (!compressed) {
  // compressed.error().message にエラー内容が入る
}
```

#### 静的選択 (コンパイル時)

```cpp
#include "yase-json/fast_compress.hpp"

// コンパイル時にフィールドを固定して最適化
yase_json::StaticFastCompressor<"name", "age"> compressor;
auto compressed = compressor.try_compress(json_str);
if (!compressed) {
  // compressed.error().message にエラー内容が入る
}
```

### JSONCrush (文字列レベルの圧縮)

文字列としてJSONをさらに圧縮したい場合に有効です。

`yase_json::try_crush` / `yase_json::try_uncrush` は
[KilledByAPixel/JSONCrush](https://github.com/KilledByAPixel/JSONCrush)
の `JSONCrush.crush()` / `JSONCrush.uncrush()` が返す**生の文字列**と互換です。

圧縮結果は [JSONCrush](https://github.com/KilledByAPixel/JSONCrush) の出力形式と互換です。

URLクエリなどで利用する場合は、JavaScript版と同様に圧縮後の文字列を別途
`encodeURIComponent` 相当でエンコードしてください。

```cpp
#include <iostream>
#include <string>
#include "yase-json/crush.hpp"

int main() {
  std::string input = R"({"a":"value", "b":"value", "c":"value"})";

  auto crushed = yase_json::try_crush(input);
  if (!crushed) {
    std::cerr << "crush failed: " << crushed.error().message << '\n';
    return 1;
  }
  std::cout << "Crushed: " << *crushed << '\n';

  auto uncrushed = yase_json::try_uncrush(*crushed);
  if (!uncrushed) {
    std::cerr << "uncrush failed: " << uncrushed.error().message << '\n';
    return 1;
  }
  std::cout << "Uncrushed: " << *uncrushed << '\n';

  return 0;
}
```

### コンパイル時 JSONCrush (NTTP)

JSON 文字列リテラルを NTTP として渡し、コンパイル時に `crush` / `uncrush` できます。
出力は実行時版 `try_crush()` とバイト一致し、`uncrush` は実行時版と同じ検証を行います。

```cpp
#include "yase-json/consteval/crush.hpp"

constexpr auto crushed = yase_json::ct::crush<R"({"a":"value","b":"value"})">();
static_assert(crushed.sv().back() == '_');

constexpr auto restored = yase_json::ct::uncrush<crushed>();
static_assert(restored.sv() == R"({"a":"value","b":"value"})");
```

不正な UTF-8 入力や `uncrush` の不正入力はコンパイルエラーになります。`uncrush` の出力が内部バッファ上限 (64 KiB) を超える場合もコンパイルエラーになります。`consteval` 評価は
コンパイラの constexpr 上限（ループ回数・演算数）の影響を受け、大きな JSON では
コンパイルに失敗したり時間がかかったりすることがあります。必要に応じて以下のような
フラグを利用側で指定してください。

- GCC: `-fconstexpr-ops-limit=2147483647 -fconstexpr-loop-limit=100000000`
- Clang: `-fconstexpr-steps=100000000`
- MSVC: `/constexpr:steps10000000`

実行時ヘッダとは別ファイルなので、NTTP 版を使うファイルだけが include してください。

利用側で `frozenchars` のヘッダを include している場合、
`frozenchars::FrozenString` を NTTP として直接渡すこともできます。
`frozenchars::literals` の `_fs` リテラルも同様に利用可能です。
yase-json 自体は `frozenchars` を自動検出・include しません
（実行時ヘッダ利用 TU との ODR 差異を避けるため）。

```cpp
#include <frozenchars/literals.hpp>

using namespace frozenchars::literals;
constexpr auto crushed = yase_json::ct::crush<R"({"a":"value"})"_fs>();
```

frozenchars がない環境でも従来どおり `yase_json::FixedString` または文字列リテラルで利用できます。

### コンパイル時 構造圧縮 (NTTP)

`yase-json/consteval/compress.hpp` を include すると、JSON の構造圧縮をコンパイル時に
実行できます（NTTP 版を使うファイルだけが include してください）。

```cpp
#include "yase-json/consteval/compress.hpp"

constexpr auto compressed =
  yase_json::ct::compress<R"({"a":1,"b":[2,3]})">();
static_assert(compressed.sv() == R"([["a","b","a|0|1","n|1","n|2","n|3","a|4|5","o|2|3|6"],"7"])");

constexpr auto restored = yase_json::ct::decompress<compressed>();
static_assert(restored.sv() == R"({"a":1,"b":[2,3]})");
```

- `ct::compress()` の出力は実行時 `try_decompress()` で復元できる compress-json 互換形式です。
  数値の文字列表現やオブジェクトキーの順序は実行時版と完全一致しないことがありますが、復元後は意味的に等価です。
  実行時版はキーをソートするため出現順を保存しません（下記の制約を参照）。
- `ct::decompress()` は実行時 `try_compress()` の出力と `ct::compress()` の出力の両方を受け付けます。
  検証仕様は実行時 `try_decompress()` と同じです（Base62 検証、深さ上限、ノード数・累計バイト上限、
  特殊数値の拒否など）。
- 不正な UTF-8、不正な JSON、不正な圧縮形式はコンパイルエラーになります。
- `compress` / `decompress` の出力が内部バッファ上限 (64 KiB) を超える場合もコンパイルエラーになります。
- 入力には `yase_json::FixedString` または文字列リテラルを渡します。利用側で `frozenchars` を
  include している場合は `frozenchars::FrozenString` / `_fs` リテラルも NTTP として直接指定できます。
- `consteval` 評価はコンパイラの constexpr 上限の影響を受けるため、上の JSONCrush 節に記載した
  GCC / Clang / MSVC のフラグを必要に応じて利用してください。深いネスト（最大512）を扱う場合は
  `-fconstexpr-depth` の引き上げが必要になることもあります。

### パイプライン

構造的圧縮と JSONCrush をまとめて行う場合は `yase-json/pipeline.hpp` の
`try_compress_and_crush` / `try_uncrush_and_decompress` を利用できます。

```cpp
#include "yase-json/pipeline.hpp"

auto compressed = yase_json::pipeline::try_compress_and_crush(json_str);
if (!compressed) {
  std::cerr << "compress failed: " << compressed.error().message << '\n';
  return 1;
}
auto restored = yase_json::pipeline::try_uncrush_and_decompress(*compressed);
if (!restored) {
  std::cerr << "decompress failed: " << restored.error().message << '\n';
  return 1;
}
```

## 上流JavaScriptライブラリとの互換性と差異

圧縮形式は上流ライブラリと相互に展開できることを目標にしていますが、次の点で挙動や出力が異なります。

### 構造的圧縮 (compress-json)

- 通常のJSON値（オブジェクト・配列・文字列・浮動小数・真偽値・null）は、上流の `compress-json` と相互に圧縮・展開できます。上流が出力した圧縮データも `try_decompress()` で展開できます（上流で丸められた数値はその double 値として復元されます）。
- 実行時版 `try_compress()` はオブジェクトキーを辞書順にソートするため、キー順を保持する上流とは圧縮結果のバイト列が一致しません（consteval版は出現順を保持します）。
- 実行時版 `try_decompress()` はストリーミング出力により、スキーマの出現順でオブジェクトキーを出力します。上流 `compress-json` 等が生成した未ソートスキーマでは、辞書順ではなくスキーマの出現順で復元されます。重複キーを含むスキーマは先勝ちで出力し、2件目以降の値は検証のみ行って出力しません。
- JS の安全整数範囲（`±(2^53 - 1)`）を超える `int64_t` / `uint64_t` の整数は精度を保つため `n|:...`（負数は `n|-:...`）形式で符号化します。上流JSはこの `:` 付きの数値を解釈できず、`null` / `NaN` になります（範囲内の整数は通常形式で互換です）。
- `a|` / `b|` / `n|` / `o|` / `s|` / `N|` で始まる文字列は `s|` を付けて格納します。上流は `N|` をエスケープしないため文字列 `"N|+"` などを往復できません。また上流形式の `N|+` / `N|-` / `N|0`（Infinity / -Infinity / NaN）は `try_decompress()` / `ct::decompress()` がエラーにします。
- 制御文字 (U+0000–U+001F) を含む文字列では、実行時版の圧縮結果に制御文字が生のまま含まれることがあり、上流JSの `JSON.parse` や `ct::decompress()` では読めません（`ct::compress()` は `\u00xx` にエスケープします）。

### JSONCrush

- 出力形式と `uncrush` は互換ですが、削減量が僅少な候補の扱いが上流と異なるため、一部入力で圧縮文字列が上流と一致しません（例: `abcdefgabcdefg` は上流が `!!!abcdefg\u0001!_`、yase-json が `abcdefgabcdefg_`）。どちらの出力も相互に `uncrush` できます。
- 入力に予約区切り文字 `U+0001` が含まれる場合、上流は無言で削除しますが、yase-json はデータ欠落を防ぐためエラーにします。
- `try_crush()` / `ct::crush()` / `FastCrusher` は入力サイズを 1 MiB に制限します。上流に上限はありませんが、高エントロピーな大入力では処理時間・メモリが急増します。展開結果の上限は `try_uncrush()` が 64 MiB、`ct::uncrush()` が 64 KiB です。
- 入力は正しいUTF-8である必要があります。

## 制約と注意

- **自由関数API**: 状態を持たない基本操作は `yase_json::try_compress()` / `try_decompress()` / `try_crush()` / `try_uncrush()` などの自由関数で提供されます。失敗時は例外を送出せず `std::expected` のエラーを返します。
- **深さ上限**: 圧縮・展開ともにネスト深さ512で打ち切ります。敵意ある入力によるスタック溢れを防ぐためです。超過時は `std::expected` のエラーが返ります。
- **U+0001の扱い**: JSONCrush の予約区切り文字 `U+0001` を含む入力は、データ欠落を防ぐため `try_crush()` / `ct::crush()` でエラーになります。
- **-0の正規化**: `-0.0` は `0` に正規化されます(意味的には等価)。
- **アンダーフロー**: IEEE 754 で `0` にアンダーフローする数値（例: `1e-400`）は、実行時版では `0` として扱われます。consteval 版は数値リテラルの字面を保持するため、実行時版とは復元結果が異なる場合があります。
- **整数精度**: 実行時版は `int64_t` の範囲の負の整数リテラルと `uint64_t` の範囲の正の整数リテラルを正確に保持します。指数表記の整数やその範囲外の整数は `double` 精度に丸められます。
- **オブジェクトキー順**: 実行時版 `try_compress()` はオブジェクトキーを辞書順にソートするため出現順を保存しません（consteval 版は出現順を保持するため、同一入力でも圧縮結果のバイト列が一致しないことがあります）。一方、`try_decompress()` はストリーミング出力によりスキーマの出現順でキーを出力し、スキーマ内に重複キーがある場合は先勝ちで出力します（2件目以降の値は検証のみ行い出力しません）。
- **スレッド安全性**: `FastCompressor` / `FastCrusher` / `FastCompressCrusher` は内部キャッシュを持つためスレッドセーフではありません。スレッドごとにインスタンスを分けてください。
- **FastCrusherの辞書衝突**: 辞書の置換文字が後続入力に自然に含まれる場合、該当エントリの適用をスキップして復元を保証します(圧縮率はわずかに低下)。
- **選択的フィールド圧縮**: `set_fields` / `StaticFastCompressor` はトップレベルオブジェクトのフィールドのみを対象とし、指定外のフィールドは出力から除外されます(情報の損失を伴います)。

## ベンチマーク

圧縮率・パフォーマンスの詳細は [BENCHMARK.md](BENCHMARK.md) を参照してください。

## ライセンス

[MIT License](LICENSE)
