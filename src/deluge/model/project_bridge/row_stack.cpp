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

#include "model/project_bridge/row_stack.h"
#include "base/function_ref.h"
#include "definitions_cxx.hpp"
#include "model/note/note.h"
#include "model/project_bridge/param_held.h"

#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/drum/non_audio_drum.h"
#include "model/instrument/kit.h"
#include "model/lane_owner.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/song/clip_iterators.h"
#include "model/song/song.h"
#include "project/note_address.h"
#include "project/topology/ids.h"

import std.compat;

namespace deluge::bridge {

::InstrumentClip* instrument_clip_at(::Song& song, project::ClipId id) {
	for (::Clip* clip : AllClips::everywhere(&song)) {
		if (clip->id() == std::to_underlying(id) && clip->type == ClipType::INSTRUMENT) {
			return static_cast<::InstrumentClip*>(clip);
		}
	}
	return nullptr;
}

std::optional<project::NoteRowAddress> address_of(const ::InstrumentClip& clip, const ::NoteRow& row) {
	const std::optional<project::NoteRowId> id = row.row_id();
	if (!id) {
		return std::nullopt;
	}
	return project::NoteRowAddress{.clip = project::ClipId{clip.id()}, .row = *id};
}

::NoteRow* row_at(::Song& song, project::NoteRowAddress address, int32_t* index) {
	::InstrumentClip* clip = instrument_clip_at(song, address.clip);
	return clip != nullptr ? clip->find_row(address.row, index) : nullptr;
}

::ModelStackWithNoteRow* row_stack_of(void* memory, ::Song& song, ::InstrumentClip& clip, ::NoteRow& row) {
	const std::ptrdiff_t place = &row - clip.noteRows.data();
	if (place < 0 || place >= std::ssize(clip.noteRows)) {
		return nullptr;
	}
	return setupModelStackWithTimelineCounter(memory, &song, &clip)
	    ->addNoteRow(clip.getNoteRowId(&row, static_cast<int32_t>(place)), &row);
}

::ModelStackWithNoteRow* row_stack_at(void* memory, ::Song& song, project::NoteRowAddress address) {
	::InstrumentClip* clip = instrument_clip_at(song, address.clip);
	int32_t index = 0;
	::NoteRow* row = clip != nullptr ? clip->find_row(address.row, &index) : nullptr;
	if (row == nullptr) {
		return nullptr;
	}
	return setupModelStackWithTimelineCounter(memory, &song, clip)->addNoteRow(clip->getNoteRowId(row, index), row);
}

::ModelStackWithNoteRow* row_stack_on_screen(void* memory, ::Song& song, ::InstrumentClip& clip, int32_t y) {
	return clip.getNoteRowOnScreen(y, setupModelStackWithTimelineCounter(memory, &song, &clip));
}

::InstrumentClip* lane_clip(::Song& song, ::Kit& kit) {
	::Clip* current = song.getCurrentClip();
	if (current != nullptr && current->output == &kit && current->type == ClipType::INSTRUMENT) {
		return static_cast<::InstrumentClip*>(current);
	}
	return static_cast<::InstrumentClip*>(kit.getActiveClip());
}

::ModelStackWithThreeMainThings* drum_stack_at(void* memory, ::Song& song, ::Kit& kit, ::InstrumentClip* clip,
                                               project::KitRowId lane) {
	return drum_stack_on(*setupModelStackWithTimelineCounter(memory, &song, clip), kit, clip, lane);
}

::ModelStackWithThreeMainThings* drum_stack_on(::ModelStackWithTimelineCounter& stack, ::Kit& kit,
                                               ::InstrumentClip* clip, project::KitRowId lane) {
	::Drum* drum = kit.drum(lane);
	if (drum == nullptr) {
		return nullptr;
	}
	int32_t index = 0;
	::NoteRow* row = clip != nullptr ? clip->getNoteRowForDrum(drum, &index) : nullptr;
	::ParamManager* params = nullptr;
	if (row != nullptr) {
		params = &row->params();
	}
	else if (drum->type == DrumType::SOUND) {
		params = deluge::bridge::held_params(*drum, nullptr);
	}
	return stack.addNoteRow(row != nullptr ? clip->getNoteRowId(row, index) : 0, row)
	    ->addOtherTwoThings(model::owner_of(*drum), params);
}

bool turn_drum_knob(::Song& song, ::Kit& kit, ::NonAudioDrum& drum, int32_t which, int32_t offset) {
	::Clip* const active = kit.getActiveClip();
	if (active == nullptr || !drum.lane().has_value()) {
		return false;
	}
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	::ModelStackWithThreeMainThings* const stack =
	    drum_stack_at(memory, song, kit, static_cast<::InstrumentClip*>(active), *drum.lane());
	return stack != nullptr && drum.modEncoderAction(stack, static_cast<int8_t>(offset), which);
}

bool row_draws_tails(::Song& song, ::InstrumentClip& clip, ::NoteRow* row) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	::ModelStackWithNoteRow* stack = row != nullptr ? row_stack_of(memory, song, clip, *row) : nullptr;
	if (stack == nullptr) {
		stack = setupModelStackWithTimelineCounter(memory, &song, &clip)->addNoteRow(0, nullptr);
	}
	return clip.allowNoteTails(stack);
}

std::optional<int32_t> independent_play_pos(::Song& song, project::NoteRowAddress address) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	::ModelStackWithNoteRow* stack = row_stack_at(memory, song, address);
	::NoteRow* row = stack != nullptr ? stack->getNoteRowAllowNull() : nullptr;
	if (row == nullptr || !row->hasIndependentPlayPos()) {
		return std::nullopt;
	}
	return static_cast<int32_t>(
	    static_cast<::InstrumentClip*>(stack->getTimelineCounter())->player().live_pos(*stack, *row));
}

int32_t distance_to_next_note(::Song& song, ::InstrumentClip& clip, ::NoteRow& row, ::Note& note) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	return clip.getDistanceToNextNote(&note, row_stack_of(memory, song, clip, row));
}

void reread_after_note_move(::Song& song, ::InstrumentClip& clip) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	clip.expectEvent();
	clip.reGetParameterAutomation(setupModelStackWithTimelineCounter(memory, &song, &clip));
}

void set_row_drum(::Song& song, ::InstrumentClip& clip, ::NoteRow& row, ::Drum* drum) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	if (::ModelStackWithNoteRow* stack = row_stack_of(memory, song, clip, row); stack != nullptr) {
		row.setDrum(drum, static_cast<::Kit*>(clip.output), stack);
	}
}

void stop_row_note(::Song& song, ::InstrumentClip& clip, ::NoteRow& row) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	if (::ModelStackWithNoteRow* stack = row_stack_of(memory, song, clip, row); stack != nullptr) {
		clip.player().stop_row(*stack, row);
	}
}

void resume_row_note(::Song& song, ::InstrumentClip& clip, ::NoteRow& row) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	if (::ModelStackWithNoteRow* stack = row_stack_of(memory, song, clip, row); stack != nullptr) {
		clip.player().resume_row(*stack, row, true);
	}
}

void with_clip_stack(::Song& song, ::InstrumentClip& clip,
                     base::function_ref<void(::ModelStackWithTimelineCounter*)> use) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	use(setupModelStackWithTimelineCounter(memory, &song, &clip));
}

void with_row_stack(::Song& song, ::InstrumentClip& clip, ::NoteRow& row,
                    base::function_ref<void(::ModelStackWithNoteRow*)> use) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	if (::ModelStackWithNoteRow* stack = row_stack_of(memory, song, clip, row); stack != nullptr) {
		use(stack);
	}
}

} // namespace deluge::bridge
