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
/// @brief A clip's own fields as one record: what an undo step holds of a clip besides its rows, lanes and mode.

#include "project/clip_values.h"
#include "project/launch_style.h"
#include "project/parts.h"
#include "project/sequence_direction.h"
#include "project/shared.h"

import std.compat;

namespace deluge::project {

/// @brief A clip's own fields. Held in place in its DocClip (DocClip::fields), where the engine reads and writes it;
///        an undo step holds a copy (ClipFieldRecords), never the live record, so the render may write the live one
///        (a take lengthening its clip) without a copy. Each field is a part of its own (parts.h): an undo puts back
///        what its step changed, and a later change to another field stands.
struct DocClipFields {
	std::string name;                                                 ///< `clipName`; unique within its track
	SequenceDirection sequence_direction{SequenceDirection::FORWARD}; ///< the clip's own direction
	ClipValues values;                                                ///< the values the clip holds over its track's
	int32_t loop_length{0};                                           ///< its length, in ticks
	int16_t colour_offset{-60};                                       ///< matches the engine Clip default
	LaunchStyle launch_style{LaunchStyle::DEFAULT};                   ///< how a launch starts it
	uint8_t section{0};                                               ///< its section in the session
	bool operator==(const DocClipFields&) const = default;

	auto parts() {
		return std::tie(name, sequence_direction, values, loop_length, colour_offset, launch_style, section);
	}
	[[nodiscard]] auto parts() const {
		return std::tie(name, sequence_direction, values, loop_length, colour_offset, launch_style, section);
	}
};

static_assert(parts_cover<DocClipFields>(), "every member of DocClipFields is in its parts()");

/// @brief What runs before a clip's fields are written: a transaction (transaction.cppm) keeps the copy it is given,
///        by the clip's id.
struct ClipFieldsNoted {
	void (*note)(const uint32_t& clip, const Shared<DocClipFields>& before, void* context){nullptr};
	void* context{nullptr};
	/// @return Whether note() keeps @p clip's fields as they stand: a transaction that keeps what it notes, under a
	/// recorded
	///         write, with @p clip not noted yet. Null keeps every clip.
	bool (*wants)(const uint32_t& clip, void* context){nullptr};
};

} // namespace deluge::project
