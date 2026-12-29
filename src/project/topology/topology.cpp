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

#include "project/topology/topology.h"
#include "project/edit_guard.h"
#include "project/record_store.h"
#include "project/shared.h"
#include "project/topology/ids.h"

import std;
import deluge.base.contract;

using namespace deluge::site::literals;

namespace deluge::project {

namespace {

/// @brief Where the track @p id sits in @p tracks, or their end.
template <typename Tracks>
auto find_track(Tracks& tracks, TrackId id) {
	return std::ranges::find_if(tracks, [id](const Record<Track>& track) { return track.get()->id == id; });
}

} // namespace

const Track* Topology::track(TrackId id) const {
	const auto found = find_track(tracks_, id);
	return found == tracks_.end() ? nullptr : found->get();
}

Shared<Track> Topology::track_version(TrackId id) const {
	const auto found = find_track(tracks_, id);
	return found == tracks_.end() ? Shared<Track>{} : found->version();
}

std::optional<RecordWriter<Track>> Topology::write_track(TrackId id) {
	return write_track(id, noted_.hook);
}

std::optional<RecordWriter<Track>> Topology::write_track(TrackId id, const TrackNoted& by) {
	const auto found = find_track(tracks_, id);
	if (found == tracks_.end()) {
		return std::nullopt;
	}
	note(id, found->version(), by);
	return std::optional<RecordWriter<Track>>{found->write()};
}

void Topology::restore_track(TrackId id, Shared<Track> version) {
	restore_track(id, std::move(version), noted_.hook);
}

void Topology::restore_track(TrackId id, Shared<Track> version, const TrackNoted& by) {
	const auto found = find_track(tracks_, id);
	note(id, found == tracks_.end() ? Shared<Track>{} : found->version(), by);
	if (found != tracks_.end() && version) {
		found->restore(std::move(version));
		return;
	}
	if (found == tracks_.end() && !version) {
		return;
	}
	{
		const EditGuard guard{ModelEdit::Records};
		if (found != tracks_.end()) {
			tracks_.erase(found);
		}
		else {
			tracks_.emplace_back(std::move(version));
		}
	}
	write_order_unnoted(); // the order names every track; the order's own restore puts them in place
}

void Topology::restore_order(Shared<TrackOrder> version) {
	restore_order(std::move(version), order_noted_.hook);
}

void Topology::restore_order(Shared<TrackOrder> version, const OrderNoted& by) {
	note_order(by);
	const TrackOrder& order = *version;
	const auto rank = [&](const Record<Track>& track) {
		const auto named = std::ranges::find(order, track.get()->id);
		return static_cast<std::size_t>(named - order.begin()); // an id the order omits ranks after every one it names
	};
	if constexpr (deluge::contract::kAudit) {
		// an order naming a track the topology lacks: its track's restore did not run first
		deluge::contract::check(
		    std::ranges::all_of(order, [&](TrackId id) { return find_track(tracks_, id) != tracks_.end(); }), "E487"_f);
	}
	{
		const EditGuard guard{ModelEdit::Records};
		std::ranges::stable_sort(tracks_, {}, rank);
	}
	order_.restore(std::move(version));
	if (!std::ranges::equal(*order_.get(), tracks_, {}, {},
	                        [](const Record<Track>& track) { return track.get()->id; })) {
		write_order_unnoted(); // the version omitted a track: the record names every one
	}
}

void Topology::note(TrackId id, const Shared<Track>& before, const TrackNoted& by) {
	if (by.note != nullptr) {
		by.note(id, before, by.context);
	}
}

void Topology::note_order(const OrderNoted& by) const {
	if (by.note != nullptr) {
		by.note(std::monostate{}, order_.version(), by.context);
	}
}

void Topology::write_order_unnoted() {
	const auto order = order_.write();
	order->clear();
	for (const Record<Track>& track : tracks_) {
		order->push_back(track.get()->id);
	}
}

RecordWriter<Track> Topology::add_track(Track track, std::size_t place) {
	return add_track(std::move(track), place, noted_.hook, order_noted_.hook);
}

RecordWriter<Track> Topology::add_track(Track track, std::size_t place, const TrackNoted& by,
                                        const OrderNoted& order_by) {
	note(track.id, Shared<Track>{}, by);
	note_order(order_by);
	place = std::min(place, tracks_.size());
	const TrackId id = track.id;
	Shared<Track> made = Shared<Track>::make(std::move(track));
	{
		const auto order = order_.write();
		order->insert(order->begin() + static_cast<std::ptrdiff_t>(place), id);
	}
	Record<Track>* added = nullptr;
	{
		const EditGuard guard{ModelEdit::Records};
		added = &*tracks_.emplace(tracks_.begin() + static_cast<std::ptrdiff_t>(place), std::move(made));
	}
	return added->write();
}

void Topology::remove_track(TrackId id) {
	remove_track(id, noted_.hook, order_noted_.hook);
}

void Topology::remove_track(TrackId id, const TrackNoted& by, const OrderNoted& order_by) {
	const auto found = find_track(tracks_, id);
	if (found == tracks_.end()) {
		return;
	}
	note(id, found->version(), by);
	note_order(order_by);
	const auto order = order_.write();
	order->erase(std::ranges::find(*order, id));
	const EditGuard guard{ModelEdit::Records};
	tracks_.erase(found);
}

void Topology::move_track(TrackId id, std::size_t place) {
	move_track(id, place, order_noted_.hook);
}

void Topology::move_track(TrackId id, std::size_t place, const OrderNoted& order_by) {
	const auto found = find_track(tracks_, id);
	if (found == tracks_.end()) {
		return;
	}
	note_order(order_by);
	place = std::min(place, tracks_.size() - 1);
	const auto from = found - tracks_.begin();
	const auto to = static_cast<std::ptrdiff_t>(place);
	{
		const EditGuard guard{ModelEdit::Records};
		if (from < to) {
			std::rotate(found, found + 1, tracks_.begin() + to + 1);
		}
		else {
			std::rotate(tracks_.begin() + to, found, found + 1);
		}
	}
	write_order_unnoted();
}

std::optional<TrackId> Topology::track_of(ClipId clip) const {
	const auto found = clips.find(clip);
	if (found == clips.end()) {
		return std::nullopt;
	}
	return found->second.track;
}

InstanceId Topology::mint_instance() {
	return InstanceId{next_instance_++};
}

NoteRowId Topology::mint_note_row() {
	return NoteRowId{next_note_row_++};
}

ClipId Topology::mint_clip() {
	return ClipId{next_clip_++};
}

void Topology::note_clip_id(ClipId id) {
	next_clip_ = std::max(next_clip_, std::to_underlying(id) + 1);
}

void Topology::assign_lists(Topology&& other) {
	for (const Track& track : other.tracks()) {
		for (const Instance& instance : track.instances) {
			next_instance_ = std::max(next_instance_, std::to_underlying(instance.id) + 1);
		}
	}
	next_instance_ = std::max(next_instance_, other.next_instance_);
	next_note_row_ = std::max(next_note_row_, other.next_note_row_);
	for (const auto& [id, clip] : other.clips) {
		note_clip_id(id);
	}
	next_clip_ = std::max(next_clip_, other.next_clip_);
	// A track read equal to the one the records hold keeps its version: a re-read copies nothing, and an undo's
	// restored version stays the one it restored
	for (Record<Track>& read : other.tracks_) {
		const auto held = find_track(tracks_, read.get()->id);
		if (held != tracks_.end() && *held->get() == *read.get()) {
			read = *held;
		}
	}
	{
		const EditGuard guard{ModelEdit::Records};
		tracks_ = std::move(other.tracks_);
	}
	write_order_unnoted();
	session_clips = std::move(other.session_clips);
	arrangement_only_clips = std::move(other.arrangement_only_clips);
	clips = std::move(other.clips);
}

bool Topology::operator==(const Topology& other) const {
	return std::ranges::equal(tracks(), other.tracks()) && session_clips == other.session_clips
	       && arrangement_only_clips == other.arrangement_only_clips && clips == other.clips;
}

} // namespace deluge::project
