#pragma once

#include <expected>
#include <string>
#include <utility>

namespace yase_json {

struct Error {
  std::string message;
};

template <typename T>
using Result = std::expected<T, Error>;

} // namespace yase_json

namespace yase_json::detail {

using error = Error;

template <typename T>
using result = Result<T>;

constexpr auto err(std::string message) -> std::unexpected<error> {
  return std::unexpected{error{std::move(message)}};
}

} // namespace yase_json::detail
