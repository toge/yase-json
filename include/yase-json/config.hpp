#pragma once

/**
 * @file yase-json/config.hpp
 * @brief ライブラリ設定。
 *
 * このライブラリは完全に例外を使わない。失敗しうる操作はすべて
 * yase_json::Result<T>（std::expected<T, yase_json::Error>）を返す。
 * 例外を投げる API は提供せず、-fno-exceptions でもビルドできる。
 */
