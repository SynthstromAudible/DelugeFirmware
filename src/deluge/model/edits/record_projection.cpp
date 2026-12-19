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

#include "model/edits/record_projection.h"
#include "model/drum/drum.h"

#include "model/baselines.h"
#include "model/edits/edit.h"
#include "model/fx/effects_owner.h"
#include "model/instrument/kit_reconciler.h"
#include "model/output.h"
#include "model/project_bridge/mapping_bridge.h"
#include "model/song/song.h"
#include "model/topology/track_table.h"
#include "processing/engines/audio_engine.h"
#include "project/capture_stores.h"
#include "project/doc_drum.h"
#include "project/shared.h"
#include "project/topology/ids.h"
#include "project/version_capture.h"

namespace deluge::edits {

void Follow<project::OutputRecords>::restored(Context& ctx, const project::PairsOf<project::OutputRecords>& restored) {
	for (const auto& pair : restored) {
		if (Output* output = ctx.song.outputForId(pair.key); output != nullptr && output->doc() != nullptr) {
			output->projectRecord(ctx.song);
		}
	}
}

void Follow<project::BaselineRecords>::restored(Context& ctx,
                                                const project::PairsOf<project::BaselineRecords>& restored) {
	for (const auto& pair : restored) {
		model::follow_baselines(ctx.song, pair.key);
	}
	if (!restored.empty()) {
		// The reverb's sidechain copies some of a sound's params and routes: they are read again before the next render
		AudioEngine::mustUpdateReverbParamsBeforeNextRender = true;
	}
}

void Follow<project::TrackRecords>::restore(Context& ctx, const project::PairsOf<project::TrackRecords>& pairs) {
	if (pairs.empty()) {
		return;
	}
	model::RecordOperation operation{ctx.song}; // at its end the kits follow their rows, and the table republishes
	FollowDefault<project::TrackRecords>::restore(ctx, pairs);
}

namespace {

/// @return Whether the drum @p id is there: in a kit of @p ctx's song, or kept by its hibernation.
[[nodiscard]] bool drum_there(const Context& ctx, uint32_t id) {
	return ctx.song.drumForId(id) != nullptr || ctx.song.live.drum_hibernation.holds(project::KitRowId{id});
}

} // namespace

bool Follow<project::DrumRecords>::admits(const Context& ctx, const uint32_t& key,
                                          const project::Shared<project::DocDrum>& back) {
	return !back || drum_there(ctx, key);
}

project::Shared<project::DocDrum>
Follow<project::DrumRecords>::settled(const Context& ctx, const uint32_t& key, project::Shared<project::DocDrum> back,
                                      const project::Shared<project::DocDrum>& current) {
	return back || !drum_there(ctx, key) ? back : current;
}

void Follow<project::DrumRecords>::restored(Context& ctx, const project::PairsOf<project::DrumRecords>& restored) {
	for (const auto& pair : restored) {
		if (Drum* drum = ctx.song.drumForId(pair.key); drum != nullptr) {
			drum->projectRecord();
		}
	}
}

void Follow<project::MasterChainRecord>::restored(Context& ctx,
                                                  const project::PairsOf<project::MasterChainRecord>& restored) {
	if (!restored.empty()) {
		model::followRecord(*ctx.song.live.master_channel.effectsOwner());
	}
}

void Follow<project::MappingRecords>::restored(Context& ctx,
                                               const project::PairsOf<project::MappingRecords>& restored) {
	for (const auto& pair : restored) {
		bridge::followRestoredTable(ctx.song, *pair.before, *pair.after);
	}
}

void restore_and_follow(Context& ctx, const project::CapturedVersions& restored) {
	project::for_each_store(project::CapturedStores{},
	                        [&]<class S>(S /*store*/) { Follow<S>::restore(ctx, restored.template of<S>()); });
	project_restored(ctx, restored);
}

void project_restored(Context& ctx, const project::CapturedVersions& restored) {
	project::for_each_store(project::CapturedStores{},
	                        [&]<class S>(S /*store*/) { Follow<S>::restored(ctx, restored.template of<S>()); });
}

} // namespace deluge::edits
