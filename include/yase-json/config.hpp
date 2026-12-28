#pragma once

/**
 * @file yase-json/config.hpp
 * @brief Library configuration.
 *
 * This library is fully exception-free. All operations that can fail return
 * yase_json::Result<T> (std::expected<T, yase_json::Error>).
 * No throwing APIs are provided. The library can be built with -fno-exceptions.
 */
