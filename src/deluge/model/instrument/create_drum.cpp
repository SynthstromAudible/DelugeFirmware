/// @file
/// @brief A new sample drum for a kit row.

#include "model/instrument/create_drum.h"

#include "base/error.h"
#include "memory/general_memory_allocator.h"
#include "memory/heaps.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/kit_row_edits.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/setting_edit.h"
#include "model/edits/version_visit.h"
#include "model/instrument/kit.h"
#include "model/note/note_row.h"
#include "model/project_bridge/param_build.h"
#include "model/project_bridge/param_held.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"
#include "modulation/params/param_manager.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound_drum.h"
#include "project/topology/ids.h"

import std;

namespace deluge::model {

Error create_drum(Song& song, InstrumentClip& clip, NoteRow& row, bool for_recording,
                  const std::optional<edits::Landing>& step) {
	auto& kit = static_cast<Kit&>(*clip.output);
	// "TEM" is a take's until the recorder names it "REC…"
	std::string name{for_recording ? "TEM" : "U"};
	if (const Error error = kit.makeDrumNameUnique(&name, 1); error != Error::NONE) {
		return error;
	}

	void* memory = deluge::memory::alloc_fast(sizeof(SoundDrum));
	if (memory == nullptr) {
		return Error::INSUFFICIENT_RAM;
	}
	ParamManagerForTimeline params;
	if (const Error error = params.setupWithPatching(); error != Error::NONE) {
		delugeDealloc(memory);
		return error;
	}
	Sound::initParams(&params);
	auto* drum = new (memory) SoundDrum();
	drum->setupAsSample(&params);

	// Its default params, parked under (drum, clip) for the row's setDrum to take
	bridge::park_params(song, drum, clip, params, false);
	drum->nameIsDiscardable = true;
	if (step) {
		const std::optional<project::NoteRowId> row_id = row.row_id();
		if (!kit.id() || !row_id) {
			bridge::drop_held_params(drum);
			AudioEngine::retire(drum);
			return Error::BUG;
		}
		edits::Context ctx{song, song.project};
		edits::AdoptKitRowDrum adopt{project::TrackId{*kit.id()}, *drum, std::move(name)};
		Error error = edits::apply(ctx, adopt, *step);
		if (!adopt.id()) {
			bridge::drop_held_params(drum); // it never reached the kit
			AudioEngine::retire(drum);
			return error != Error::NONE ? error : Error::INSUFFICIENT_RAM;
		}
		if (error == Error::NONE) {
			edits::SetNoteRowKitRow link{project::ClipId{clip.id()}, *row_id, adopt.id()};
			error = edits::apply(ctx, link, *step);
		}
		kit.beenEdited();
		return error;
	}
	kit.addDrum(drum);
	// Named once addDrum binds its record: the name is the record's
	edits::laneSettingFor(*drum, "name", serialization::Value::make_text(std::move(name)));
	bridge::set_row_drum(song, clip, row, drum);
	kit.beenEdited();
	return Error::NONE;
}

} // namespace deluge::model
