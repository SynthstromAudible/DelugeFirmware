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

#include "model/edits/track_edits.h"

#include "base/error.h"
#include "model/clip/clip.h"
#include "model/clip/clip_array.h"
#include "model/clip/clip_writes.h"
#include "model/edits/edit.h"
#include "model/edits/instance_edits.h"
#include "model/edits/reversible_edit.h"
#include "model/instrument/instrument.h"
#include "model/output.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/song/output_pool.h"
#include "model/song/song.h"
#include "model/song/track_reconciler.h"
#include "model/song/track_replace.h"
#include "model/topology/track_table.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"

import std.compat;

namespace deluge::edits {

std::expected<Inverse, Error> CreateTrack::apply(Context& ctx) {
	::Output* const output = ctx.song.live.parked.find(id_);
	if (output == nullptr || ctx.model.topology.track(id_) != nullptr) {
		return std::unexpected(Error::BUG);
	}
	{
		model::RecordOperation operation{ctx.song}; // the list follows the track at its end, inside this Edit's frame
		const auto count = static_cast<int32_t>(ctx.model.topology.track_count());
		(void)ctx.model.topology.add_track(bridge::track_of(*output),
		                                   static_cast<std::size_t>(std::clamp(place_, 0, count)));
	}
	ctx.song.adoptOutput(output); // its records, in this Edit's step
	if (&ctx.song == currentSong) {
		output->resyncLFOs(); // synced LFOs roll from the song's position, as a listed output's do
	}
	return Inverse{};
}

std::expected<Inverse, Error> DeleteTrack::apply(Context& ctx) {
	const project::Topology& topology = ctx.model.topology;
	const project::Track* const track = topology.track(id_);
	::Output* const output = ctx.song.outputForId(std::to_underlying(id_));
	if (track == nullptr || output == nullptr || topology.track_count() <= 1
	    || std::ranges::any_of(track->instances, [](const project::Instance& instance) {
		       return std::to_underlying(instance.clip) != 0;
	       })) {
		return std::unexpected(Error::BUG);
	}
	{
		model::RecordOperation operation{ctx.song}; // the list follows the track at its end, inside this Edit's frame
		writes::clear(ctx, *output);                // none of its instances plays a clip, so none is lost
		ctx.song.clearRecordingFromReferencesTo(output); // their records, in this Edit's step
		ctx.song.releaseFromList(*output, true);         // a kit's rows its own, read while its track is there
		ctx.model.topology.remove_track(id_);
	}
	return Inverse{};
}

std::expected<Inverse, Error> MoveTrack::apply(Context& ctx) {
	project::Topology& topology = ctx.model.topology;
	const auto tracks = topology.tracks();
	const auto at = std::ranges::find(tracks, track_, &project::Track::id);
	if (at == tracks.end() || (direction_ != 1 && direction_ != -1)) {
		return std::unexpected(Error::BUG);
	}
	const std::ptrdiff_t place = std::distance(tracks.begin(), at) + direction_;
	if (place < 0 || place >= std::ssize(tracks)) {
		return Inverse{}; // at the end of the order: nothing moves
	}
	model::RecordOperation operation{ctx.song}; // the list follows the order inside this Edit's frame
	topology.move_track(track_, static_cast<std::size_t>(place));
	model::reconcile_tracks(ctx.song);
	return Inverse{};
}

std::expected<Inverse, Error> ReplaceTrack::apply(Context& ctx) {
	::Output* const old = ctx.song.outputForId(std::to_underlying(old_track_));
	::Output* const now = ctx.song.live.parked.find(new_track_);
	if (old == nullptr || now == nullptr || old->type == OutputType::AUDIO || now->type == OutputType::AUDIO) {
		return std::unexpected(Error::BUG);
	}
	std::vector<project::ClipId> clips;
	for (const ClipArray* list : {&ctx.song.live.clips.session_clips, &ctx.song.live.clips.arrangement_only_clips}) {
		for (const ::Clip* clip : *list) {
			if (clip->output == old) {
				clips.push_back(project::ClipId{clip->id()});
			}
		}
	}
	auto& replacing = static_cast<::Instrument&>(*now);
	model::replace_track_records(ctx.song, static_cast<::Instrument&>(*old), replacing, keep_rows_with_midi_input_);
	ctx.song.instrumentSwapped(&replacing);
	if (clips.empty()) {
		return Inverse{};
	}
	return make_inverse<SetClipsTrack>(std::move(clips), old_track_, keep_rows_with_midi_input_);
}

std::expected<Inverse, Error> SetClipsTrack::apply(Context& ctx) {
	std::vector<project::ClipId> moving;
	std::optional<project::TrackId> from;
	for (const project::ClipId clip : clips_) {
		if (const std::optional<project::TrackId> track = ctx.model.topology.track_of(clip)) {
			from = from.value_or(*track);
			moving.push_back(clip);
		}
	}
	if (!from) {
		return Inverse{};
	}
	{
		model::RecordOperation operation{ctx.song}; // the clips stage moves them at its end
		for (const project::ClipId clip : moving) {
			model::clip_writes::set_track(ctx.song, clip, track_, keep_rows_with_midi_input_);
		}
	}
	if (::Output* target = ctx.song.outputForId(std::to_underlying(track_));
	    target != nullptr && target->type != OutputType::AUDIO) {
		ctx.song.instrumentSwapped(static_cast<::Instrument*>(target));
	}
	return make_inverse<SetClipsTrack>(std::move(moving), *from, keep_rows_with_midi_input_);
}

Error replace_track(Context& ctx, ::Instrument& old, ::Instrument& now, StepOpening opening, Action** step) {
	const project::TrackId replacing = park_new_output(ctx.song, now);
	ReplaceTrack edit{project::TrackId{old.id().value_or(0)}, replacing};
	return apply(ctx, edit, opening, step);
}

project::TrackId park_new_output(::Song& song, ::Output& output) {
	if (!song.live.parked.is_parked(output)) {
		song.claimOutputId(output);
		song.live.parked.hand_in(output); // never listed: nothing to put to sleep
	}
	return project::TrackId{*output.id()};
}

} // namespace deluge::edits
