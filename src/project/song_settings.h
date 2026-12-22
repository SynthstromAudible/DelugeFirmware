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

#include "project/groove.h"
#include "project/parts.h"
#include "project/reverb_settings.h"
#include "project/transport.h"
#include "serialization/schema/extras.h"

import std.compat;
import deluge.music.core;

namespace deluge::project {

/// @brief The clip whose length scales the input clock, and the offset it gives the displayed tempo's magnitude. One
///        part: the two are worked out together.
struct SyncScaling {
	std::optional<uint32_t> clip_id;
	int32_t offset_from_bpm{0};
	bool operator==(const SyncScaling&) const = default;
};

/// @brief The song's own settings, as the person set them: one record of parts, held by undo steps. The clock plays
///        them composed with what plays on its own (tempo automation, an external clock's match), which never writes
///        here. The key, the user scale and the mapper are ScaleSettings', which a scale change rewrites with rows.
struct SongSettings {
	/// The tempo: audio samples per timer tick, as UQ32.32, exactly as set (a tap or a loop's length gives any value).
	uint64_t samples_per_timer_tick_big{uint64_t{1} << 32};
	/// Orders of magnitude (log2) the inside world's clock runs faster than input ticks, as set (the clock scale).
	int32_t clock_scale{0};
	SyncScaling sync_scaling;
	/// The transport's keys this firmware does not know, written back unchanged.
	serialization::schema::Extras transport_extras;
	Groove groove;
	ReverbSettings reverb;
	/// The preset scales the song does not offer.
	music::ScaleSet disabled_scales;
	/// Which pair of the song's knobs the mod buttons select.
	uint8_t mod_knob_mode{1};

	bool operator==(const SongSettings&) const = default;

	/// An undo restores each part on its own (parts.h): a later change to another part stands, one to the same clashes.
	auto parts() {
		return std::tie(samples_per_timer_tick_big, clock_scale, sync_scaling, transport_extras, groove, reverb,
		                disabled_scales, mod_knob_mode);
	}
	[[nodiscard]] auto parts() const {
		return std::tie(samples_per_timer_tick_big, clock_scale, sync_scaling, transport_extras, groove, reverb,
		                disabled_scales, mod_knob_mode);
	}

	/// @return The input tick magnitude as set: the clock scale with sync scaling's offset, as the file stores it.
	[[nodiscard]] constexpr int32_t input_tick_magnitude() const { return clock_scale + sync_scaling.offset_from_bpm; }
};

static_assert(parts_cover<SongSettings>(), "every member of SongSettings is in its parts()");

/// @return The transport the song file holds, from @p settings (its reciprocal left to the clock).
[[nodiscard]] inline Transport transport_of(const SongSettings& settings) {
	Transport transport;
	transport.samples_per_timer_tick_big = settings.samples_per_timer_tick_big;
	transport.inside_world_tick_magnitude = settings.clock_scale;
	transport.inside_world_tick_magnitude_offset_from_bpm = settings.sync_scaling.offset_from_bpm;
	transport.sync_scaling_clip_id = settings.sync_scaling.clip_id;
	transport.extras = settings.transport_extras;
	return transport;
}

/// @brief @p settings takes the tempo, clock scale, sync scaling and unknown keys of @p transport.
inline void take_transport(SongSettings& settings, const Transport& transport) {
	settings.samples_per_timer_tick_big = transport.samples_per_timer_tick_big;
	settings.clock_scale = transport.inside_world_tick_magnitude;
	settings.sync_scaling = SyncScaling{.clip_id = transport.sync_scaling_clip_id,
	                                    .offset_from_bpm = transport.inside_world_tick_magnitude_offset_from_bpm};
	settings.transport_extras = transport.extras;
}

} // namespace deluge::project
