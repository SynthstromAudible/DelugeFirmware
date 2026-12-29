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

#include "scenarios/drum_rebuild.h"
#include "model/edits/write_recorder.h"

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "memory/general_memory_allocator.h"
#include "model/clip/clip_array.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/instrument/drum_build.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/project_bridge/arp_bridge.h"
#include "model/song/song.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound_drum.h"
#include "project/capture_stores.h"
#include "project/doc_drum.h"
#include "project/topology/ids.h"
#include "util/synth_noise.h"

#include <cstdint>
#include <expected>
#include <vector>

namespace deluge::harness {

namespace {

/// A row that plays a drum: its clip and its index there.
struct RowRef {
	InstrumentClip* clip;
	int32_t index;
};

std::vector<RowRef> rows_playing(::Song& song, const Kit& kit, const Drum* drum) {
	std::vector<RowRef> rows;
	const auto visit = [&](Clip* clip) {
		if (clip->output != &kit || clip->type != ClipType::INSTRUMENT) {
			return;
		}
		auto* instrument_clip = static_cast<InstrumentClip*>(clip);
		for (int32_t i = 0; i < std::ssize(instrument_clip->noteRows); i++) {
			if (instrument_clip->noteRows[i].drum == drum) {
				rows.push_back({instrument_clip, i});
			}
		}
	};
	for (ClipArray* clips : {&song.live.clips.session_clips, &song.live.clips.arrangement_only_clips}) {
		for (int32_t c = 0; c < std::ssize(*clips); c++) {
			visit((*clips)[c]);
		}
	}
	return rows;
}

void set_row_drum(::Song& song, Kit& kit, const RowRef& ref, Drum* drum) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, &song, ref.clip);
	NoteRow& row = ref.clip->noteRows[ref.index];
	row.setDrum(drum, &kit, stack->addNoteRow(ref.index, &row), nullptr, nullptr, true);
}

/// Replaces @p old in @p kit with a drum built from its record; false when the build failed.
bool rebuild(::Song& song, Kit& kit, Drum* old) {
	const uint32_t id = *old->id();
	const std::vector<RowRef> rows = rows_playing(song, kit, old);
	for (const RowRef& ref : rows) {
		set_row_drum(song, kit, ref, nullptr); // its params backed up under the drum's id
	}
	// What its arp generated as it played reaches its record, as a removal takes it
	if (song.project.drum_structure.find(id)->arp) {
		song.project.drum_structure.write(id, deluge::edits::sink<deluge::project::DrumRecords>(song.project))
		    ->arp.write()
		    ->generated = bridge::generatedOf(old->arpSettings);
	}
	const project::DocDrum record = *song.project.drum_structure.find(id);
	const auto mappings = song.project.mappings;
	if (old->type == DrumType::SOUND) {
		kit.renderingDrums.remove(static_cast<SoundDrum*>(old));
	}
	kit.removeDrum(old);
	old->kit = nullptr;
	if (old->type == DrumType::SOUND) {
		AudioEngine::retire(static_cast<SoundDrum*>(old)); // the render may still hold it until two blocks pass
	}
	else {
		void* memory = dynamic_cast<void*>(old);
		old->~Drum();
		delugeDealloc(memory);
	}
	*song.project.drum_structure.write(id, deluge::edits::sink<deluge::project::DrumRecords>(song.project)) = record;
	song.project.mappings = mappings;

	const std::expected<Drum*, Error> built = model::build_drum(song, kit, project::KitRowId{id});
	if (!built) {
		return false;
	}
	kit.addDrum(*built, &song);
	kit.loadAllAudioFiles(true);
	for (const RowRef& ref : rows) {
		set_row_drum(song, kit, ref, *built);
	}
	return true;
}

} // namespace

DrumRebuildCounts rebuild_every_drum(::Song& song) {
	DrumRebuildCounts counts;
	// Building a drum draws from the synth's noise (a new arp's note pattern), as the load that built the drums drew
	// already: where the noise stands is not the song's, so what follows the rebuild starts from where the load left
	// it, and only what the drums hold can make it differ
	const auto noise = deluge::synth_noise;
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		if (output->type != OutputType::KIT) {
			continue;
		}
		auto& kit = static_cast<Kit&>(*output);
		std::vector<Drum*> drums;
		for (Drum* drum : kit.drums()) {
			if (drum->id()) {
				drums.push_back(drum);
			}
		}
		for (Drum* drum : drums) {
			if (rebuild(song, kit, drum)) {
				counts.rebuilt++;
			}
			else {
				counts.failed++;
			}
		}
		kit.resolve_selected_drum();
	}
	deluge::synth_noise = noise;
	return counts;
}

} // namespace deluge::harness
