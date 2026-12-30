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
#include "model/edits/reversible_edit.h"
#include "model/output.h"
#include "model/project_bridge/setting_projection.h"
#include "model/song/song.h"
#include "project/arrangement.h"
#include "project/capture_stores.h"
#include "project/clip_address.h"
#include "project/doc_clip.h"
#include "project/doc_clip_fields.h"
#include "project/song.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"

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

/// The session macro slots that launch @p clip, a bit each.
[[nodiscard]] uint8_t launch_macros_of(const project::Song& model, ClipId clip) {
	uint8_t slots = 0;
	for (size_t i = 0; i < model.arrangement.session_macros.size(); i++) {
		const project::SessionMacro& macro = model.arrangement.session_macros[i];
		if (macro.kind == project::SessionMacroKind::CLIP_LAUNCH && macro.clip_id == std::to_underlying(clip)) {
			slots |= static_cast<uint8_t>(1U << i);
		}
	}
	return slots;
}

/// Points the session macro slots in @p slots (a bit each) at launching @p clip.
void point_launch_macros(project::Song& model, ClipId clip, uint8_t slots) {
	for (size_t i = 0; i < model.arrangement.session_macros.size(); i++) {
		if ((slots & (1U << i)) != 0) {
			model.arrangement.session_macros[i].kind = project::SessionMacroKind::CLIP_LAUNCH;
			model.arrangement.session_macros[i].clip_id = std::to_underlying(clip);
		}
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

AddClip::~AddClip() {
	if (!applied_ && song_ != nullptr && id_ && song_->live.unlisted_clips.holds(*id_)) {
		song_->live.unlisted_clips.let_go(*song_, *id_);
	}
}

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
	Inverse inverse = make_inverse<RemoveClip>(id);
	if (clones) {
		model::clone_source(ctx.song, id, *source_);
	}
	model::clip_writes::insert(ctx.song, id, list_, track_, index_,
	                           list_ == model::ClipList::Session ? launch_macros_ : uint8_t{0});
	if (!places.holds(id)) {
		return std::unexpected(
		    Error::INSUFFICIENT_RAM); // the stage had nothing to make it from: the records dropped it
	}
	if (list_ == model::ClipList::Session) {
		point_launch_macros(ctx.model, id, launch_macros_);
	}
	id_ = id;
	applied_ = true;
	return inverse;
}

std::size_t AddClip::memory_bytes() const noexcept {
	const std::size_t unlisted =
	    !applied_ && song_ != nullptr && id_ ? song_->live.unlisted_clips.memory_bytes(*id_) : 0;
	return sizeof(*this) + unlisted;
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
	if (!at) {
		Inverse inverse = make_inverse<AddClip>(*track, model::ClipList::ArrangementOnly, *arrangement_at, std::nullopt,
		                                        std::optional{clip_});
		if (inverse) {
			static_cast<AddClip*>(inverse.get())->lets_go_of_unlisted(ctx.song);
		}
		model::clip_writes::remove(ctx.song, clip_);
		return inverse;
	}
	const uint8_t launch_macros = launch_macros_of(ctx.model, clip_);
	if (has_instances(topology, clip_)) {
		project::DocClip* record = record_of(ctx, clip_);
		if (record == nullptr) {
			return std::unexpected(Error::BUG);
		}
		Inverse inverse = make_inverse<ClipToSession>(clip_, *at, record->fields.section, launch_macros);
		write_section(ctx, clip_, arrangement_section_);
		model::clip_writes::to_arrangement_only(ctx.song, clip_, arrangement_at_);
		return inverse;
	}
	Inverse inverse =
	    make_inverse<AddClip>(*track, model::ClipList::Session, *at, std::nullopt, std::optional{clip_}, launch_macros);
	if (inverse) {
		static_cast<AddClip*>(inverse.get())->lets_go_of_unlisted(ctx.song);
	}
	model::clip_writes::remove(ctx.song, clip_);
	return inverse;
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
	Inverse inverse = make_inverse<MoveClip>(clip_, *at);
	model::clip_writes::move_session(ctx.song, clip_, index_);
	return inverse;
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
	// A move to a synth gives the clip that synth's arp: the way back gives it its own again
	Inverse inverse = make_inverse<SetClipTrack>(clip_, *from, clip->fields().values.arp);
	if (*from != track_) {
		model::clip_writes::set_track(ctx.song, clip_, track_);
	}
	if (arp_) {
		bridge::put_clip_arp(ctx.song, *clip, arp_);
	}
	return inverse;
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
	Inverse inverse = make_inverse<RemoveClip>(clip_, *at, record->fields.section);
	write_section(ctx, clip_, section_);
	model::clip_writes::to_session(ctx.song, clip_, index_);
	point_launch_macros(ctx.model, clip_, launch_macros_);
	return inverse;
}

} // namespace deluge::edits
