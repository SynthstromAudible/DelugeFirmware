#pragma once

/// @file
/// @brief Making folders on the card where blocking is legal.

#include "base/error.h"
#include "definitions_cxx.hpp"

#include <string_view>

namespace deluge::storage {

/// @brief Make the folder @p path on the card, and every folder above it that is missing.
///
/// Blocking card I/O: legal only before boot finishes. After boot a folder is made on the byte channel
/// (`bytes::submitMkdirAll`), which makes the same folders.
/// @param path The folder, from the card's root.
/// @return `Error::NONE` when the folder is there afterwards, whether made now or already; else the card's error.
[[nodiscard]] Error makeFolders(std::string_view path);

} // namespace deluge::storage
