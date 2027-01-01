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

#include "model/edits/clip_edits.h"
#include "model/edits/write_recorder.h"
#include "model/project_bridge/param_tree.h"

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "model/clip/clip_array.h"
#include "model/clip/clip_reconciler.h"
#include "model/clip/clip_writes.h"
#include "model/clip/unlisted_clips.h"
#include "model/edits/edit.h"
#include "model/edits/record_pairs.h"
#include "model/edits/reversible_edit.h"
#include "model/output.h"
#include "model/project_bridge/setting_projection.h"
#include "model/song/song.h"
#include "project/capture_stores.h"
#include "project/clip_address.h"
#include "project/doc_clip.h"
#include "project/doc_clip_fields.h"
#include "project/shared.h"
#include "project/song.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"
#include "util/exceptions.h"

import std.compat;

namespace deluge::edits {
namespace {

using project::ClipId;
using project::ClipPlaces;
using project::Topology;

/// The index of @p clip in @p list, or nullopt where its place is in the other list or there is none.
[[nodiscard]] std::optional<int32_t> place_in(const ClipPlaces& places, project::ClipList list, ClipId clip) {
	const project::ClipPlace* place = places.find(clip);
	return place != nullptr && place->list == list ? places.index_of(clip) : std::nullopt;
}

/// The record of @p clip's structure, whose section a move between the lists writes.
[[nodiscard]] project::DocClip* record_of(Context& ctx, ClipId clip) {
	return ctx.model.resolveClip(project::ClipAddress{std::to_underlying(clip)});
}

/// Writes @p clip's section, as every write of a clip's fields is made: noted first (project::Song::write_clip_fields).
void write_section(Context& ctx, ClipId clip, uint8_t section) {
	if (project::DocClipFields* fields = ctx.model.write_clip_fields(clip, deluge::edits::recorder());
	    fields != nullptr) {
		fields->section = section;
	}
}

/// Room in the runtime list @p list for one clip more, made before any record is written so a clip the stage adds
/// always has a place.
[[nodiscard]] bool room_in(Context& ctx, model::ClipList list) {
	ClipArray& array = list == model::ClipList::Session ? ctx.song.live.clips.session_clips
	                                                    : ctx.song.live.clips.arrangement_only_clips;
	return array.reserveExtra(1).has_value();
}

/// Keeps @p made unlisted and applies the AddClip that lists it, through @p apply_add; lets go of it on failure.
template <typename ApplyAdd>
std::expected<ClipId, Error> hand_in_with(Context& ctx, ::Clip& made, model::ClipList list, int32_t index,
                                          ApplyAdd apply_add) {
	const ClipId id{made.id()};
	const project::TrackId track{made.output != nullptr ? made.output->id().value_or(0) : 0};
	ctx.song.live.unlisted_clips.keep_made(id, &made);
	AddClip add{track, list, index, std::nullopt, id};
	if (const Error error = apply_add(add); error != Error::NONE) {
		ctx.song.live.unlisted_clips.let_go(ctx.song, id);
		return std::unexpected(error);
	}
	// Listed, it reads its lanes from the model under its owner's key, as clip_writes::adopt binds one: a clip made on
	// a new track was made before its output had the id the key names
	bridge::bind_clip_to_tree(ctx.song.project, made);
	return id;
}

/// Whether an arrangement instance of any track plays @p clip.
[[nodiscard]] bool has_instances(const Topology& topology, ClipId clip) {
	return std::ranges::any_of(topology.tracks(), [&](const project::Track& track) {
		return std::ranges::contains(track.instances, clip, &project::Instance::clip);
	});
}

} // namespace

std::expected<Inverse, Error> AddClip::apply(Context& ctx) {
	Topology& topology = ctx.model.topology;
	const ClipPlaces& places = ctx.model.clip_places;
	const bool clones = source_ && places.holds(*source_);
	const bool takes_back = !source_ && id_ && ctx.song.live.unlisted_clips.holds(*id_);
	if ((!clones && !takes_back) || topology.track(track_) == nullptr) {
		return std::unexpected(Error::BUG);
	}
	if (!room_in(ctx, list_)) {
		return std::unexpected(Error::INSUFFICIENT_RAM);
	}
	const ClipId id = id_ ? *id_ : topology.mint_clip();
	if (clones) {
		model::clone_source(ctx.song, id, *source_);
	}
	model::clip_writes::insert(ctx.song, id, list_, track_, index_);
	if (!places.holds(id)) {
		return std::unexpected(
		    Error::INSUFFICIENT_RAM); // the stage had nothing to make it from: the records dropped it
	}
	id_ = id;
	return Inverse{};
}

std::expected<Inverse, Error> RemoveClip::apply(Context& ctx) {
	const Topology& topology = ctx.model.topology;
	const ClipPlaces& places = ctx.model.clip_places;
	const std::optional<int32_t> at = place_in(places, model::ClipList::Session, clip_);
	const std::optional<int32_t> arrangement_at = place_in(places, model::ClipList::ArrangementOnly, clip_);
	const std::optional<project::TrackId> track = places.track_of(clip_);
	if ((!at && !arrangement_at) || !track) {
		return std::unexpected(Error::BUG);
	}
	if (at && has_instances(topology, clip_)) {
		if (record_of(ctx, clip_) == nullptr) {
			return std::unexpected(Error::BUG);
		}
		write_section(ctx, clip_, arrangement_section_);
		model::clip_writes::to_arrangement_only(ctx.song, clip_, arrangement_at_);
		return Inverse{};
	}
	model::clip_writes::remove(ctx.song, clip_);
	return Inverse{};
}

std::expected<ClipId, Error> hand_in(Context& ctx, ::Clip& made, model::ClipList list, int32_t index, Action* step) {
	return hand_in_with(ctx, made, list, index, [&](AddClip& add) { return apply(ctx, add, step); });
}

std::expected<ClipId, Error> hand_in(Context& ctx, ::Clip& made, model::ClipList list, int32_t index,
                                     StepOpening opening, Action** step) {
	return hand_in_with(ctx, made, list, index, [&](AddClip& add) { return apply(ctx, add, opening, step); });
}

std::expected<Inverse, Error> MoveClip::apply(Context& ctx) {
	const std::optional<int32_t> at = place_in(ctx.model.clip_places, model::ClipList::Session, clip_);
	if (!at) {
		return std::unexpected(Error::BUG);
	}
	model::clip_writes::move_session(ctx.song, clip_, index_);
	return Inverse{};
}

std::expected<Inverse, Error> SetClipTrack::apply(Context& ctx) {
	const Topology& topology = ctx.model.topology;
	const std::optional<project::TrackId> from = ctx.model.track_of(clip_);
	const project::Track* to = topology.track(track_);
	::Clip* clip = ctx.song.clipForId(std::to_underlying(clip_));
	if (!from || to == nullptr || clip == nullptr) {
		return std::unexpected(Error::BUG);
	}
	// An inverse never meets a recording clip: a recording's start records a step above the move's (or breaks the
	// history), and starting one clears the redo list
	const bool audio = clip->type == ClipType::AUDIO;
	const bool kit = to->device.kind == project::DeviceKind::KIT
	                 || (clip->output != nullptr && clip->output->type == OutputType::KIT);
	if (audio != (to->device.kind == project::DeviceKind::CLIP_PLAYER) || kit
	    || clip->getCurrentlyRecordingLinearly()) {
		return std::unexpected(Error::UNSPECIFIED);
	}
	if (*from != track_) {
		model::clip_writes::set_track(ctx.song, clip_, track_); // the stage moves it, giving it a synth's arp
	}
	return Inverse{};
}

std::expected<Inverse, Error> ClipToSession::apply(Context& ctx) {
	const std::optional<int32_t> at = place_in(ctx.model.clip_places, model::ClipList::ArrangementOnly, clip_);
	project::DocClip* record = record_of(ctx, clip_);
	if (!at || record == nullptr) {
		return std::unexpected(Error::BUG);
	}
	if (!room_in(ctx, model::ClipList::Session)) {
		return std::unexpected(Error::INSUFFICIENT_RAM);
	}
	write_section(ctx, clip_, section_);
	model::clip_writes::to_session(ctx.song, clip_, index_);
	return Inverse{};
}

Inverse listing_of(::Song& song, ClipId clip) {
	project::Shared<project::ClipPlace> place = song.project.clip_places.version(clip);
	if (!place) {
		return Inverse{};
	}
	try {
		project::CapturedVersions pairs;
		pairs.of<project::ClipPlaceRecords>().push_back({.key = clip, .before = {}, .after = std::move(place)});
		return make_inverse<RecordPairs>(std::move(pairs), &song);
	} catch (deluge::exception&) {
		return Inverse{};
	}
}

} // namespace deluge::edits
