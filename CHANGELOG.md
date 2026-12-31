# Changelog

このプロジェクトの主要な変更点を記録します。
形式は [Keep a Changelog](https://keepachangelog.com/ja/1.1.0/) に準拠し、
バージョニングは [Semantic Versioning](https://semver.org/lang/ja/) に従います。

## [0.0.2] - 2026-12-31

### Changed

- ストリーミング展開のホットパスを整理し、`null` ルートの高速パス利用時の二重パースを回避。
- `run_greedy_loop` の出現管理を 256 文字分に縮小し、スタック使用量を削減。
- `FastCrusher::try_crush` の初回経路で重複していた検証を削除。
- ヘッダー・サンプル・テストの日本語 Doxygen コメントを整備。

### Fixed

- ストリーミング展開の展開バイト上限に、文字列やキーの JSON エスケープ膨張、`null`、真偽値を計上するよう修正。
- `FastCompressor` / `FastCrusher` がエラー時に内部スキーマキャッシュや既存辞書を破壊・残留しないよう修正。
- `ct::decompress` で負ゼロが `-0` として出力される非対称性を修正し、実行時版と同じく `0` に正規化。
- CMake パッケージのバージョンファイルに `ARCH_INDEPENDENT` を追加し、サブプロジェクト利用時のグローバル設定汚染と `CMAKE_SOURCE_DIR` 誤用を修正。
- CI の wasi-sdk キャッシュ判定を `-x` に修正し、キャッシュヒット時の再ダウンロードを回避。
- `FastCompressor` の初回エラーでスキーマ世代番号が二重に増加する問題を修正。

## [0.0.1] - 2026-12-30

### Added

- 構造的圧縮: `try_compress` / `try_decompress`（`compress-json` 互換の values/root 形式）。
- 文字列圧縮: `try_crush` / `try_uncrush`（JSONCrush 互換の出力形式）。
- 高速 API: `FastCompressor` / `FastCrusher` / `FastCompressCrusher` と、コンパイル時フィールド固定の `StaticFastCompressor` / `StaticFastCompressCrusher`。
- 選択的フィールド圧縮: トップレベルオブジェクトの指定フィールドのみを圧縮（動的・静的選択）。
- パイプライン: `pipeline::try_compress_and_crush` / `pipeline::try_uncrush_and_decompress`。
- コンパイル時 API: `consteval/compress.hpp` の `ct::compress` / `ct::decompress`、`consteval/crush.hpp` の `ct::crush` / `ct::uncrush`。
- すべての公開 API を `std::expected` ベースの `try_*` とし、例外なし（`-fno-exceptions`）構成に対応。
- `wasm32-wasip1` / `wasm32-wasip2` を含む CI マトリクスと、CMake パッケージ設定・インストール対応。

### Security

- 圧縮・展開のネスト深さ上限（512）、展開ノード数・累計バイト上限、JSONCrush の入力サイズ上限（1 MiB）・展開サイズ上限を追加。
- 不正な UTF-8、Base62 数値、特殊数値（Infinity / -Infinity / NaN）、予約区切り文字 U+0001 を拒否。
