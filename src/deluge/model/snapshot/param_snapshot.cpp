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

#include "model/snapshot/param_snapshot.h"
#include "model/edits/write_recorder.h"

#include "project/baselines.h"        // deluge::project::baseline_for
#include "project/param_automation.h" // DocAutoParam
#include "project/param_edit.h"       // deluge::project::setValueForRegion
#include "project/param_layers.h"
#include "project/song.h" // Song::resolveParam
import std.compat;

namespace deluge::snapshot {

std::optional<deluge::project::RegionWriteResult>
ParamSnapshot::applyPatch(deluge::project::Song& model, const deluge::project::ParamAddress& address, int32_t value,
                          int32_t pos, int32_t length, const std::optional<RegionContext>& region) {
	deluge::project::DocAutoParam* doc = model.resolve_param(address, deluge::edits::recorder());
	const deluge::project::LaneFrame frame{.baseline = deluge::project::baseline_for(model, address)};
	if (doc == nullptr) {
		// Engine-only lane (owner not yet id-addressed): nothing to patch in the model; the engine's own store
		// still carries it. The coarse rebuild (projectFromStoreAfterRead) covers the load path.
		return std::nullopt;
	}

	if (!region.has_value()) {
		// Scalar path (the length==0 / no-timeline route in automation::set_value_possibly_for_region): the effect is a
		// plain base sync. Nodes are untouched for an unautomated param, and an automated param's node array is
		// likewise not rewritten by the scalar path.
		deluge::project::set_base(*doc, frame.baseline, value);
		return std::nullopt;
	}

	// Region path (nonzero length + a live timeline counter): reproduce AutoParam::setValueForRegion's node/value
	// mutation exactly, via the DOM kernel, which is bit-equivalent to it (checked across the engine==DOM matrix in
	// tests/integration/scenarios/drivers/param_projection.cpp). The kernel writes doc->nodes and — when the playhead
	// is inside the edited region, or playback is stopped — the lane's base, and returns the engine's
	// `automationChanged` (nullopt when pos is at/past effectiveLength).
	const RegionContext& r = *region;
	if (r.hold) {
		return deluge::project::hold_value_for_region(
		    frame, *doc, static_cast<uint32_t>(pos), static_cast<uint32_t>(length), r.effectiveLength,
		    r.interpolation.ramp_in, r.interpolation.ramp_out, r.recordingLinearly, r.clockActive, r.livePos,
		    r.currentlyPlayingReversed);
	}
	return deluge::project::setValueForRegion(frame, *doc, static_cast<uint32_t>(pos), static_cast<uint32_t>(length),
	                                          value, r.effectiveLength, r.interpolation.ramp_in,
	                                          r.interpolation.ramp_out, r.recordingLinearly, r.clockActive, r.livePos,
	                                          r.currentlyPlayingReversed);
}

} // namespace deluge::snapshot
