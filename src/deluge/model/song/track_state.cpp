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

#include "model/song/track_state.h"

#include "definitions_cxx.hpp"
#include "model/instrument/instrument.h"
#include "model/output.h"
#include "model/song/song.h"

namespace deluge::model {

namespace {

[[nodiscard]] bool is_instrument(const Output& output) {
	return output.type != OutputType::AUDIO;
}

/// @brief @p output's fields that hold the track's state take @p state (its record holds the same).
void set_fields(Output& output, const TrackState& state) {
	output.colour = state.colour;
	output.mutedInArrangementMode = state.arrangement.muted_in_arrangement;
	output.soloingInArrangementMode = state.arrangement.soloing_in_arrangement;
	output.armedForRecording = state.arrangement.armed_for_recording;
	if (state.default_velocity && is_instrument(output)) {
		static_cast<Instrument&>(output).defaultVelocity = *state.default_velocity;
	}
}

} // namespace

TrackState take_track_state(::Song& /*song*/, Output& from) {
	Output* const output = &from;
	TrackState state;
	if (const project::DocOutput* record = output->doc(); record != nullptr) {
		state = {.colour = record->identity->colour,
		         .arrangement = *record->arrangement,
		         .track_link = record->track_link,
		         .default_velocity =
		             is_instrument(*output) ? std::optional{record->identity->default_velocity} : std::nullopt};
		{
			auto written = output->writeDoc();
			written->identity.write().colour = 0;
			written->arrangement.write() = project::ArrangementFlags{};
			written->track_link = false;
		}
		set_fields(*output, {.colour = 0, .arrangement = {}, .track_link = false, .default_velocity = std::nullopt});
		return state;
	}
	state = {.colour = output->colour,
	         .arrangement = {.muted_in_arrangement = output->mutedInArrangementMode,
	                         .soloing_in_arrangement = output->soloingInArrangementMode,
	                         .armed_for_recording = output->armedForRecording},
	         .track_link = output->trackLinkPending,
	         .default_velocity = is_instrument(*output)
	                                 ? std::optional{static_cast<Instrument*>(output)->defaultVelocity}
	                                 : std::nullopt};
	output->colour = 0;
	output->mutedInArrangementMode = false;
	output->soloingInArrangementMode = false;
	output->armedForRecording = false;
	output->trackLinkPending = false;
	return state;
}

void give_track_state(::Song& /*song*/, Output& to, const TrackState& state) {
	Output* const output = &to;
	const bool velocity = state.default_velocity && is_instrument(*output);
	if (output->doc() != nullptr) {
		{
			auto written = output->writeDoc();
			written->identity.write().colour = state.colour;
			if (velocity) {
				written->identity.write().default_velocity = *state.default_velocity;
			}
			written->arrangement.write() = state.arrangement;
			written->track_link = state.track_link;
		}
		set_fields(*output, state);
		return;
	}
	set_fields(*output, state);
	output->trackLinkPending = state.track_link;
}

} // namespace deluge::model
