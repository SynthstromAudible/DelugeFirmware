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

#include "model/edits/set_sync_scaling.h"

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "project/song.h"
#include "project/transport.h"

import std.compat;

namespace deluge::edits {

Error SetSyncScaling::refusal(Context& ctx) const {
	return clip_ && ctx.song.clipForId(*clip_) == nullptr ? Error::UNSPECIFIED : Error::NONE;
}

std::expected<Inverse, Error> SetSyncScaling::apply(Context& ctx) {
	::Clip* clip = nullptr;
	if (clip_) {
		clip = ctx.song.clipForId(*clip_);
		if (clip == nullptr) {
			return std::unexpected(Error::UNSPECIFIED); // the clip has gone: a clash, nothing changed
		}
	}
	project::Transport& transport = ctx.model.transport;
	const Magnitudes before{transport.inside_world_tick_magnitude,
	                        transport.inside_world_tick_magnitude_offset_from_bpm};
	Inverse inverse = make_inverse<SetSyncScaling>(transport.sync_scaling_clip_id, before);
	if (!inverse) {
		return std::unexpected(Error::INSUFFICIENT_RAM);
	}
	ctx.song.setInputTickScaleClip(clip);
	if (exact_) {
		transport.inside_world_tick_magnitude = exact_->inside_world;
		transport.inside_world_tick_magnitude_offset_from_bpm = exact_->offset_from_bpm;
	}
	playbackHandler.resyncInternalTicksToInputTicks(&ctx.song);
	return inverse;
}

} // namespace deluge::edits
