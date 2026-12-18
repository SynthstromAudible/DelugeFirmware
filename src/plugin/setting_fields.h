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
/// @brief Schema fields made from setting rows: a setting is written under the last part of its path, as its row
/// says (a choice as its word, an integer within the row's range, a bool as true or false).

#include "plugin/types/setting.h"
#include "serialization/schema/descriptor.h"
#include "serialization/schema/fields.h"

import std.compat;

namespace deluge::plugin {

/// @brief The key @p row's setting is written under: its path's last part.
/// @param row The setting's row.
/// @return The key, e.g. `numOctaves` for `arpeggiator/numOctaves`.
[[nodiscard]] constexpr std::string_view key_of(const SettingInfo& row) {
	const std::size_t slash = row.path.rfind('/');
	return slash == std::string_view::npos ? row.path : row.path.substr(slash + 1);
}

/// @brief The part of @p row's path before its key: the record its setting is a field of.
/// @param row The setting's row.
/// @return The prefix, e.g. `arpeggiator`; empty for a path with no `/`.
[[nodiscard]] constexpr std::string_view prefix_of(const SettingInfo& row) {
	const std::size_t slash = row.path.rfind('/');
	return slash == std::string_view::npos ? std::string_view{} : row.path.substr(0, slash);
}

/// @brief The rule @p row's setting is written and checked by.
/// @param row The setting's row.
/// @return A choice's words, an integer's range; nothing for any other kind.
[[nodiscard]] constexpr serialization::schema::ScalarRule rule_of(const SettingInfo& row) {
	switch (row.kind) {
	case SettingKind::Choice:
		return {.words = row.choices};
	case SettingKind::Integer:
		return {.min = row.min, .max = row.max};
	default:
		return {};
	}
}

/// @brief The field of the member @p Member, as @p row describes its setting.
/// @param row The setting's row.
/// @return The field.
template <auto Member>
[[nodiscard]] consteval serialization::schema::FieldDesc setting(const SettingInfo& row) {
	return serialization::schema::scalar<Member>(key_of(row), rule_of(row));
}

/// @brief The field of the member @p Member, as @p row describes its setting, written and read by @p codec.
/// @param row   The setting's row.
/// @param codec The member's codec.
/// @return The field.
template <auto Member>
[[nodiscard]] consteval serialization::schema::FieldDesc setting_with(const SettingInfo& row,
                                                                      const serialization::schema::ScalarCodec& codec) {
	return serialization::schema::scalar_with<Member>(key_of(row), codec, rule_of(row));
}

/// @brief The field of the member @p Project names on a record of type @p R, as @p row describes its setting.
/// @tparam R       The record.
/// @tparam Project The projection naming the member (serialization/schema/fields.h's note).
/// @param row The setting's row.
/// @return The field.
template <typename R, auto Project>
[[nodiscard]] consteval serialization::schema::FieldDesc setting_at(const SettingInfo& row) {
	return serialization::schema::scalar_at<R, R, Project>(key_of(row), rule_of(row));
}

/// @brief Whether every row of @p rows under @p prefix, but those whose path @p skip lists, has exactly one field of
/// @p fields under its key.
/// @param fields A record's fields.
/// @param rows   Setting rows.
/// @param prefix The record's prefix: the rows whose path is `prefix/<key>`, or that have no `/` when empty.
/// @param skip   The paths of rows the record does not hold (a derived setting).
/// @return True when each such row is bound once.
[[nodiscard]] consteval bool binds_each_row(std::span<const serialization::schema::FieldDesc> fields,
                                            std::span<const SettingInfo> rows, std::string_view prefix,
                                            std::span<const std::string_view> skip = {}) {
	for (const SettingInfo& row : rows) {
		if (prefix_of(row) != prefix || std::ranges::contains(skip, row.path)) {
			continue;
		}
		if (std::ranges::count(fields, key_of(row), &serialization::schema::FieldDesc::key) != 1) {
			return false;
		}
	}
	return true;
}

/// @brief Whether every row of @p rows under @p prefix, but those whose path @p skip lists, has a field under its key
/// in at least one of @p records: for rows whose settings several records hold (an oscillator's pitch, its playback,
/// its ranges).
/// @param records The records' fields.
/// @param rows    Setting rows.
/// @param prefix  The rows' prefix, as binds_each_row takes it.
/// @param skip    The paths of rows no record holds as a field (a setting derived from another).
/// @return True when each such row is bound.
[[nodiscard]] consteval bool
rows_are_bound(std::initializer_list<std::span<const serialization::schema::FieldDesc>> records,
               std::span<const SettingInfo> rows, std::string_view prefix,
               std::span<const std::string_view> skip = {}) {
	for (const SettingInfo& row : rows) {
		if (prefix_of(row) != prefix || std::ranges::contains(skip, row.path)) {
			continue;
		}
		const bool bound = std::ranges::any_of(records, [&](std::span<const serialization::schema::FieldDesc> fields) {
			return std::ranges::contains(fields, key_of(row), &serialization::schema::FieldDesc::key);
		});
		if (!bound) {
			return false;
		}
	}
	return true;
}

} // namespace deluge::plugin
