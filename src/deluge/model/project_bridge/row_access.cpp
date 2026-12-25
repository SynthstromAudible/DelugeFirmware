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
#include "model/project_bridge/row_access.h"

#include "definitions_cxx.hpp"
#include "model/clip/instrument_clip.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"
#include "model/topology/track_table.h"
#include "project/doc_clip.h"
#include "project/doc_note_row.h"
#include "project/note_address.h"
#include "project/row_access.h"
#include "project/song.h"
#include "project/topology/ids.h"

namespace deluge::bridge {

namespace {

::InstrumentClip* clip_of(void* context, project::ClipId id) {
	return instrument_clip_at(*static_cast<::Song*>(context), id);
}

bool holds_presence(const project::Song& /*song*/, project::ClipId id, void* context) {
	const ::InstrumentClip* clip = clip_of(context, id);
	return clip == nullptr || clip->output == nullptr || clip->output->type != OutputType::KIT;
}

bool recording(const project::Song& /*song*/, project::ClipId id, void* context) {
	::InstrumentClip* clip = clip_of(context, id);
	return clip != nullptr && clip->getCurrentlyRecordingLinearly();
}

project::DocNoteRow* make(project::Song& /*song*/, const project::NoteRowAddress& address,
                          const project::DocNoteRow& version, void* context) {
	::InstrumentClip* clip = clip_of(context, address.clip);
	if (clip == nullptr) {
		return nullptr;
	}
	NoteRow* row = nullptr;
	{
		// A row made is a structural write: the records and the render's table take it at once
		model::RecordOperation operation{*static_cast<::Song*>(context)};
		row = clip->make_row_at(version.y, address.row);
	}
	if (row == nullptr) {
		return nullptr;
	}
	clip->expectEvent();
	return clip->docClip_ != nullptr ? clip->docClip_->find_row(address.row) : nullptr;
}

bool drop(project::Song& /*song*/, const project::NoteRowAddress& address, void* context) {
	::InstrumentClip* clip = clip_of(context, address.clip);
	int32_t place = 0;
	if (clip == nullptr || clip->find_row(address.row, &place) == nullptr) {
		return false;
	}
	{
		model::RecordOperation operation{*static_cast<::Song*>(context)};
		(void)clip->detachNoteRowAtIndex(place);
	}
	clip->expectEvent();
	return true;
}

} // namespace

void install_row_access(::Song& song) {
	song.project.set_row_access(
	    {.holds_presence = &holds_presence, .recording = &recording, .make = &make, .drop = &drop, .context = &song});
}

} // namespace deluge::bridge
