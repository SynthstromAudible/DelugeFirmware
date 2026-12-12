/*
 * Copyright © 2017-2023 Synthstrom Audible Limited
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
#include "model/model_stack.h"
#include "modulation/automation/auto_param.h"
#include <array>
#include <cstdint>

enum class Polarity : uint8_t;

class ConsequenceParamChange final : public Consequence {
public:
	ConsequenceParamChange(ModelStackWithAutoParam const* modelStack, bool stealData);
	Error revert(TimeType time, ModelStack* modelStackWithSong) override;
	// Restoring a patch route which has gone, e.g. one a reset deleted, creates it, rebuilding its set's patching.
	Error reservePatching(TimeType time, ModelStack* modelStackWithSong, PatchingReservation& reservation) override;

	union {
		char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithParamId modelStack; // TODO: yikes, is this safe? What about NoteRow pointers etc?
	};
	AutoParamState state;
	// NoteRows are stored by value and move when rows are added or removed. Point a copied stack whose
	// collection belongs to a NoteRow at that row again; false if the row is gone, with its parameters.
	static bool refreshNoteRowPointers(ModelStackWithParamId& modelStack);
	// Whether a collection is in one of the song's backed-up managers, e.g. a deleted clip's row's, which redoing the
	// clip's creation gives back to its row before the action's later records revert.
	static bool isBackedUp(Song* song, ParamCollection const* collection);

private:
	// True if the param lives in the ParamManager of modelStack's NoteRow (kit row params, note expression)
	bool paramsBelongToNoteRow;
};

// A change to a parameter's clip value alone, as a reset or a control's edit of the clip value makes. A curve is
// relative to its clip value, so it is left as it is, and only the value is recorded, whatever automation the
// parameter has: no copy of its nodes. Reverting exchanges the recorded value with the parameter's current one,
// recreating a patch route or MIDI CC the change deleted, a route with the polarity it had.
class ConsequenceClipValueChange final : public Consequence {
public:
	ConsequenceClipValueChange(ModelStackWithAutoParam const* model_stack, bool silent_for_inactive_midi_clips);
	Error revert(TimeType time, ModelStack* model_stack) override;
	Error reservePatching(TimeType time, ModelStack* model_stack, PatchingReservation& reservation) override;
	[[nodiscard]] bool records(ParamCollection const* collection, int32_t param_id) const;
	// A preset save moved the baseline under a clip which keeps its offset, so the recorded value moves with it.
	void shift(int64_t difference) { clip_value_ += difference; }

private:
	// NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
	ModelStackWithParamId& recorded() { return *reinterpret_cast<ModelStackWithParamId*>(model_stack_memory_.data()); }
	alignas(ModelStackWithParamId) std::array<char, sizeof(ModelStackWithParamId)> model_stack_memory_{};
	int64_t clip_value_;
	bool belongs_to_note_row_;
	bool silent_for_inactive_midi_clips_;
	// The route's polarity when it last existed. It fits in the padding, so costs nothing.
	Polarity polarity_{};
};
