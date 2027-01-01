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

#include "model/song/track_reconciler.h"

#include "libdeluge/system.h"
#include "model/output.h"
#include "model/project_bridge/param_build.h"
#include "model/song/output_pool.h"
#include "model/song/song.h"
#include "processing/audio_output.h"
#include "processing/engines/audio_engine.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"

import std.compat;
import deluge.base.contract;

using namespace deluge::site::literals;

namespace deluge::model {

namespace {

/// @return Whether @p output carries the track id @p id.
[[nodiscard]] bool is_track(const Output& output, project::TrackId id) {
	return output.id() == std::to_underlying(id);
}

/// @return Whether @p song's list is the one the reconciler last left, and names the records' tracks in order with no
///         other output: the common case, found with nothing allocated.
[[nodiscard]] bool settled(const ::Song& song) {
	const TrackListState& state = song.live.track_list;
	const Output* output = song.live.media.first_output;
	std::size_t at = 0;
	for (const project::Track& track : song.project.topology.tracks()) {
		if (output == nullptr || !is_track(*output, track.id) || at >= state.built.size()
		    || state.built[at] != output) {
			return false;
		}
		output = output->next;
		++at;
	}
	return output == nullptr && at == state.built.size();
}

/// @return @p song's listed outputs, in order.
[[nodiscard]] std::vector<Output*> listed_outputs(const ::Song& song) {
	std::vector<Output*> listed;
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		listed.push_back(output);
	}
	return listed;
}

/// @brief Links @p outputs as @p song's list, in order, with the render held off.
void relink(::Song& song, std::span<Output* const> outputs) {
	AudioExcludedSection section; // the render walks this list: see noteOutputListEdit()
	noteOutputListEdit(&song);
	for (std::size_t i = 0; i < outputs.size(); ++i) {
		outputs[i]->next = i + 1 < outputs.size() ? outputs[i + 1] : nullptr;
	}
	song.live.media.first_output = outputs.empty() ? nullptr : outputs.front();
}

} // namespace

void reconcile_tracks(::Song& song) {
	TrackListState& state = song.live.track_list;
	if (song.isReadingFromFile() || state.holds > 0) {
		return;
	}
	++state.runs;
	if (settled(song)) {
		state.released.clear(); // nothing left the list
		return;
	}
	std::vector<Output*> listed = listed_outputs(song);
	if (listed != state.built) {
		// Spliced behind the records' back: the records win, and the splice is undone below
		++state.desyncs;
		if constexpr (deluge::contract::kAudit) {
			deluge::contract::fail("E488"_f);
		}
	}
	std::vector<Output*> wanted;
	wanted.reserve(song.project.topology.track_count() + listed.size());
	for (const project::Track& track : song.project.topology.tracks()) {
		const auto at = std::ranges::find_if(listed, [&](const Output* output) { return is_track(*output, track.id); });
		Output* output = at != listed.end() ? *at : song.live.parked.find(track.id);
		if (output == nullptr) {
			// A track whose output the song holds nowhere: a step's hold keeps this from happening
			if constexpr (deluge::contract::kAudit) {
				deluge::contract::fail("E489"_f);
			}
			continue;
		}
		wanted.push_back(output);
	}
	for (Output* output : listed) {
		if (!output->id()) {
			wanted.push_back(output); // an output with no id is a read's, which the records do not name yet
		}
	}
	if (wanted != listed) {
		std::vector<Output*> leaving;
		for (Output* output : listed) {
			if (!std::ranges::contains(wanted, output)) {
				leaving.push_back(output);
			}
		}
		std::vector<Output*> woken; // from the parked chain, not handed in: set up again as a hibernated one is
		std::vector<Output*> arriving;
		for (Output* output : wanted) {
			if (!std::ranges::contains(listed, output)) {
				if (song.live.parked.is_parked(*output)) {
					woken.push_back(output);
				}
				arriving.push_back(output);
				(void)song.live.parked.unpark(song, *output);
			}
		}
		relink(song, wanted);
		for (Output* output : woken) {
			// Its lanes may all be keyed by clips that are away (a replace's undone copies): it plays the first of them
			bridge::show_parked_lanes(song, output);
			song.setupWokenOutput(*output);
		}
		// An audio track whose record records from an arriving track records from it now: the record was projected
		// while that track was off the list (a convert to audio and its undo, which a recording track follows), and
		// the track it recorded from before may be leaving, which would clear it
		for (Output* output : wanted) {
			if (output->type != OutputType::AUDIO || output->doc() == nullptr || std::ranges::contains(woken, output)) {
				continue;
			}
			const std::optional<uint32_t> source = output->doc()->audio->recording_from_output_id;
			const Output* const runtime = output->getOutputRecordingFrom();
			if (source && (runtime == nullptr || runtime->id() != source)
			    && std::ranges::any_of(arriving, [&](const Output* in) { return in->id() == source; })) {
				static_cast<AudioOutput*>(output)->takeUpSource(song);
			}
		}
		song.anyOutputsSoloingInArrangement =
		    std::ranges::any_of(wanted, [](const Output* output) { return output->soloingInArrangementMode; });
		// The engine half of a removal, once the output is off the list: a kit's rows are read through its track while
		// it is listed, and reading them there would seed the track again
		for (Output* output : leaving) {
			if (!std::ranges::contains(state.released, output)) {
				song.releaseFromList(*output, true);
			}
			song.live.parked.hand_in(*output);
		}
		if (!leaving.empty()) {
			AudioEngine::mustUpdateReverbParamsBeforeNextRender = true;
		}
	}
	state.built = std::move(wanted);
	state.released.clear();
}

void note_list_built(::Song& song) {
	song.live.track_list.built = listed_outputs(song);
	song.live.track_list.released.clear();
}

TrackListHold::TrackListHold(::Song& song) : song_{song} {
	++song_.live.track_list.holds;
}

TrackListHold::~TrackListHold() {
	if (--song_.live.track_list.holds == 0) {
		reconcile_tracks(song_);
	}
}

int32_t TrackListHold::take_out(Output& output) {
	Output** at = song_.live.media.first_output.link();
	int32_t place = 0;
	while (*at != nullptr && *at != &output) {
		at = &(*at)->next;
		++place;
	}
	if (*at == nullptr) {
		return -1;
	}
	{
		AudioExcludedSection section; // the render walks this list: see noteOutputListEdit()
		noteOutputListEdit(&song_);
		*at = output.next;
	}
	note_list_built(song_);
	return place;
}

void TrackListHold::put_in(Output& output, int32_t place) {
	Output** at = song_.live.media.first_output.link();
	for (int32_t i = 0; i < place && *at != nullptr; ++i) {
		at = &(*at)->next;
	}
	{
		AudioExcludedSection section; // the render walks this list: see noteOutputListEdit()
		noteOutputListEdit(&song_);
		output.next = *at;
		*at = &output;
	}
	note_list_built(song_);
}

} // namespace deluge::model
