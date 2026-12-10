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

#include "model/consequence/consequence.h"
#include "project/setting_group.h"

#include <cstdint>

/// @brief The undo record of a MIDI track's knob moved to another CC (edits::MoveModKnobCC): reverting puts the knob's
/// assignment, in the engine and the record, as the move had it. The clips' lanes move back through their own
/// records (ConsequenceCcDelta), in the same step.
class ConsequenceModKnobCc final : public Consequence {
public:
	/// @param track The MIDI track.
	/// @param knob  Which knob.
	/// @param from  The knob's CC before the move (an engine CC word).
	/// @param to    Its CC after.
	ConsequenceModKnobCc(deluge::project::TrackAddress track, uint8_t knob, int8_t from, int8_t to)
	    : track_(track), knob_(knob), from_(from), to_(to) {}
	Error revert(TimeType time, ModelStack* modelStack) override;
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	deluge::project::TrackAddress track_;
	uint8_t knob_;
	int8_t from_;
	int8_t to_;
};
