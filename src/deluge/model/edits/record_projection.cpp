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

#include "model/baselines.h"
#include "model/edits/edit.h"
#include "model/output.h"
#include "model/song/song.h"
#include "model/topology/track_table.h"
#include "processing/engines/audio_engine.h"
#include "project/capture_stores.h"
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
