#pragma once

/// @file
/// @brief The plain allocations the serialization specs' binary makes, counted by its replaced operator new.

#include <cstddef>

namespace deluge::serialization::test {

/// @brief How many plain allocations the binary has made so far.
[[nodiscard]] std::size_t allocations();

} // namespace deluge::serialization::test
