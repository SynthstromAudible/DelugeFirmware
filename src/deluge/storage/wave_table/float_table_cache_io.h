/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#pragma once

/// @file
/// @brief Reading and writing a FloatTable's record on the card (float_table_cache.h's format).

#include "base/error.h"
#include "storage/wave_table/float_table.h"
#include "storage/wave_table/float_table_cache.h"

#include <expected>
#include <string_view>

namespace deluge::storage {

/// @brief Adopts @p source_path's record of @p want's kind into @p table when it is @p want's: the header checked,
/// the samples read straight into the table's own block. On a miss @p table gets no new table: a miss before the
/// samples are read leaves it as it was, and one while reading them leaves it empty.
[[nodiscard]] std::expected<void, CacheMiss> load_cached(std::string_view source_path, const CacheKey& want,
                                                         FloatTable& table);

/// @brief Writes @p table's record for @p source_path under @p key: kCacheDir made when absent, the record written to
/// its .TMP name, the old record removed, and the .TMP renamed over it, so a failure leaves the old record or none,
/// never a torn one.
/// @return NONE, or WRITE_FAIL with no .TMP left behind.
[[nodiscard]] Error store_cached(std::string_view source_path, const CacheKey& key, const FloatTable& table);

} // namespace deluge::storage
