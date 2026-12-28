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

#include "model/topology/topology_publication.h"

#include "libdeluge/system.h"
#include "memory/heaps.h"
#include "model/clip/clip_array.h"
#include "model/song/song.h"
#include "model/topology/render_walk.h"
#include "model/topology/revert_probe.h"
#include "model/topology/topology_generation.h"
#include "model/topology/topology_snapshot.h"
#include "model/topology/track_table.h"
#include "processing/engines/audio_engine.h"
#include "processing/engines/render_domain.h"

import std.compat;
import deluge.base.concurrency.publication;
import deluge.base.text.number_format;

#ifdef DELUGE_HOST
#include "model/clip/clip.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/output.h"

#endif

namespace deluge::model {
namespace {

/// The render's topology snapshot: the published one, the incoming one a song swap takes (built before the swap), and
/// the one a swap displaced, for the interaction tier to retire (the swap may run on the render).
deluge::base::concurrency::Publication<TopologySnapshot, AudioEngine::RenderRetire<TopologySnapshot>> g_topology;
std::atomic<uint32_t> published_gen{0};
#ifdef DELUGE_HOST
std::atomic<uint32_t> g_incomplete_publishes{0};
#endif

/// The generation of noted changes the incoming snapshot was built at.
std::atomic<uint32_t> incoming_gen{0};

/// [interaction] The snapshot the pass rebuilt, waiting for its batch, and the generation it reflects.
std::unique_ptr<TopologySnapshot> held;
uint32_t held_gen{0};
/// Whether a snapshot is held: set before the held snapshot, cleared after it is staged or let go, so the render,
/// which reads it, never sees neither it nor the staged one while a snapshot newer than the published one waits.
std::atomic<bool> snapshot_held{false};
/// [interaction] The generation the snapshot staged with the waiting batch reflects, and whether the staged snapshot is
/// a batch's (or an incoming song's, whose generation is incoming_gen).
uint32_t staged_gen{0};
bool staged_with_batch{false};
#ifdef DELUGE_HOST
std::atomic<uint32_t> g_direct_swaps{0};
std::atomic<uint32_t> g_parts_declined{0};
#endif
#ifdef DELUGE_HOST
std::atomic<uint32_t> g_swaps_unpublished{0};
#endif

/// [interaction] Retires the snapshot a swap moved out, if any.
void retire_swapped_out() {
	if (!g_topology.displaced_held()) {
		return;
	}
	g_topology.reserve_displaced();
	g_topology.retire_displaced();
}

/// [interaction] A snapshot kept with room for the published one's lists, and room on the retire list for the swap,
/// so a retire republishes without allocating.
std::unique_ptr<TopologySnapshot> spare;

/// Puts @p next in the slot and retires what it held.
void swap_in(std::unique_ptr<TopologySnapshot> next) {
	g_topology.reserve_publish(next.get());
	g_topology.publish(std::move(next));
#ifdef DELUGE_HOST
	g_direct_swaps.fetch_add(1, std::memory_order_relaxed);
#endif
}

/// Makes the spare as roomy as @p like, and the retire list room for a publish that replaces @p like; on no room the
/// spare stays as it is.
void reserve_spare(const TopologySnapshot& like) noexcept {
	try {
		if (!spare) {
			spare = std::make_unique<TopologySnapshot>();
		}
		spare->tracks.reserve(like.tracks.size());
		spare->session_clips.reserve(like.session_clips.size());
		spare->arrangement_only_clips.reserve(like.arrangement_only_clips.size());
		g_topology.reserve_publish(&like);
	} catch (...) {
		// A later retire withdraws the snapshot instead, as it would with no spare
	}
}

/// Whether @p spare can hold @p snapshot's lists without growing.
[[nodiscard]] bool spare_holds(const TopologySnapshot& snapshot) noexcept {
	return spare && spare->tracks.capacity() >= snapshot.tracks.size()
	       && spare->session_clips.capacity() >= snapshot.session_clips.size()
	       && spare->arrangement_only_clips.capacity() >= snapshot.arrangement_only_clips.size();
}

/// Whether @p snapshot names @p object as a track's output or a clip.
[[nodiscard]] bool snapshot_names(const TopologySnapshot& snapshot, const void* object) noexcept {
	const auto is = [object](const void* pointer) { return pointer == object; };
	return std::ranges::any_of(snapshot.tracks, [&](const TrackView& track) { return is(track.runtime); })
	       || std::ranges::any_of(snapshot.session_clips, is)
	       || std::ranges::any_of(snapshot.arrangement_only_clips, is);
}

} // namespace

bool publish_topology(::Song& song, uint32_t generation) {
#ifdef DELUGE_HOST
	revert_probe::note_publish();
#endif
	std::optional<TopologySnapshot> built = build_topology_snapshot(song.project.topology, song);
	if (!built) {
		return false;
	}
	if (!built->complete) {
		// The records name an object twice or miss one: the render keeps the snapshot it has
#ifdef DELUGE_HOST
		g_incomplete_publishes.fetch_add(1, std::memory_order_relaxed);
#endif
		return false;
	}
	retire_swapped_out();
	swap_in(std::make_unique<TopologySnapshot>(std::move(*built)));
	// After the swap: a reader that sees this generation sees this snapshot or a newer one
	published_gen.store(generation, std::memory_order_release);
	reserve_spare(*g_topology.current());
	return true;
}

void clear_published_topology() {
	swap_in(nullptr);
	// A held snapshot is the going song's too: none is left for a reader off the render to find
	if (held != nullptr) {
		held.reset();
		snapshot_held.store(false, std::memory_order_release);
	}
}

bool stage_topology(::Song& song, uint32_t generation) {
#ifdef DELUGE_HOST
	revert_probe::note_publish();
#endif
	std::optional<TopologySnapshot> built = build_topology_snapshot(song.project.topology, song);
	if (!built) {
		return false;
	}
	if (!built->complete) {
		// The records name an object twice or miss one: the render keeps the snapshot it has
#ifdef DELUGE_HOST
		g_incomplete_publishes.fetch_add(1, std::memory_order_relaxed);
#endif
		return false;
	}
	auto next = std::make_unique<TopologySnapshot>(std::move(*built));
	snapshot_held.store(true, std::memory_order_release);
	held = std::move(next);
	held_gen = generation;
	return true;
}

bool held_topology_for(const ::Song& song) noexcept {
	return held != nullptr && held->song == &song;
}

bool topology_slot_free_for(const ::Song& song) noexcept {
	const TopologySnapshot* staged = g_topology.staged();
	return staged == nullptr || staged->song == &song;
}

void reserve_held_topology() {
	if (held != nullptr) {
		g_topology.reserve_stage();
	}
}

std::optional<uint32_t> stage_held_topology() noexcept {
	if (held == nullptr) {
		return std::nullopt;
	}
	staged_gen = held_gen;
	staged_with_batch = true;
	g_topology.stage(decltype(g_topology)::Owned{held.release()});
	snapshot_held.store(false, std::memory_order_release);
	return staged_gen;
}

void take_staged_topology(const ::Song& song, uint32_t generation) noexcept {
	if (!g_topology.take_staged([&](const TopologySnapshot& in) { return in.song == &song; })) {
		note_batch_part_declined();
		note_topology_change(); // the next pass builds the snapshot again
		return;
	}
	published_gen.store(generation, std::memory_order_release);
}

void note_batch_part_declined() noexcept {
#ifdef DELUGE_HOST
	g_parts_declined.fetch_add(1, std::memory_order_relaxed);
#endif
}

void discard_staged_topology() {
	g_topology.reserve_stage();
	g_topology.discard_staged();
	note_topology_change(); // withdrawn with its batch: the next pass builds it again
}

void drop_held_topology() noexcept {
	if (held != nullptr) {
		held.reset();
		snapshot_held.store(false, std::memory_order_release);
		note_topology_change();
	}
}

bool topology_behind_newest() noexcept {
	return snapshot_held.load(std::memory_order_acquire) || g_topology.staged() != nullptr;
}

void drop_held_topology_naming(const void* object) noexcept {
	if (held != nullptr && (held->song == object || snapshot_names(*held, object))) {
		drop_held_topology();
	}
}

const TopologySnapshot* newest_topology(const ::Song& song) noexcept {
	if (held_topology_for(song)) {
		return held.get();
	}
	if (const TopologySnapshot* staged = g_topology.staged(); staged != nullptr && staged->song == &song) {
		return staged;
	}
	const TopologySnapshot* current = g_topology.current();
	return current != nullptr && current->song == &song ? current : nullptr;
}

uint32_t newest_generation() noexcept {
	if (held != nullptr) {
		return held_gen;
	}
	if (g_topology.staged() != nullptr) {
		return staged_with_batch ? staged_gen : incoming_gen.load(std::memory_order_relaxed);
	}
	return published_gen.load(std::memory_order_acquire);
}

bool publish_incoming_topology(::Song& song, uint32_t generation) {
	retire_swapped_out();
	std::optional<TopologySnapshot> built = build_topology_snapshot(song.project.topology, song);
	if (!built || !built->complete) {
		return false;
	}
	auto next = std::make_unique<TopologySnapshot>(std::move(*built));
	g_topology.reserve_stage();
	// The generation and the snapshot change together: a swap on the render's tick takes both or neither
	const AudioExcludedSection section;
	incoming_gen.store(generation, std::memory_order_relaxed);
	staged_with_batch = false;
	g_topology.stage(std::move(next));
	return true;
}

void discard_incoming_topology() {
	g_topology.reserve_stage();
	g_topology.discard_staged();
}

void promote_incoming_topology(const ::Song& song) noexcept {
	// Not taken: none for @p song, or the last swap's snapshot not yet retired (two swaps the interaction tier has not
	// caught up with)
	if (!g_topology.take_staged([&](const TopologySnapshot& in) { return in.song == &song; })) {
		note_topology_change(); // the next publish point refreshes and publishes the song from its runtime
#ifdef DELUGE_HOST
		g_swaps_unpublished.fetch_add(1, std::memory_order_relaxed);
#endif
		return;
	}
	published_gen.store(incoming_gen.load(std::memory_order_relaxed), std::memory_order_release);
}

void retire_swapped_out_publications() {
	retire_swapped_out();
	retire_swapped_out_tracks();
}

void promote_incoming(const ::Song& song) noexcept {
	promote_incoming_topology(song);
	promote_incoming_tracks(song);
}

void discard_incoming() noexcept {
	try {
		discard_incoming_topology();
		discard_incoming_tracks();
	} catch (...) {
		// No room on the retire list: what is left stays, and the next stage retires it
	}
}

#ifdef DELUGE_HOST
uint32_t swaps_unpublished() noexcept {
	return g_swaps_unpublished.load(std::memory_order_relaxed);
}

bool incoming_held() noexcept {
	return g_topology.staged() != nullptr || incoming_tracks_held();
}

bool swapped_out_held() noexcept {
	return g_topology.displaced_held() || swapped_out_tracks_held();
}
#endif

void republish_topology_without(const void* object) noexcept {
	// The render held off throughout: a song swap on its tick cannot take a successor between the read of the current
	// snapshot and the publish of the one built from it
	const AudioExcludedSection section;
	const TopologySnapshot* current = g_topology.current();
	if (current == nullptr || (current->song != object && !snapshot_names(*current, object))) {
		return; // nothing published names it
	}
	if (current->song == object || !spare_holds(*current)) {
		// Its song goes, or there is no room to build one without it: the render has no snapshot until the next publish
		try {
			clear_published_topology();
		} catch (...) {
			// No room on the retire list: the snapshot is let go of, not freed
			(void)g_topology.withdraw_unretired();
		}
		return;
	}
	std::unique_ptr<TopologySnapshot> next = std::move(spare);
	next->tracks.clear();
	next->session_clips.clear();
	next->arrangement_only_clips.clear();
	std::ranges::copy_if(current->tracks, std::back_inserter(next->tracks),
	                     [&](const TrackView& track) { return track.runtime != object; });
	std::ranges::copy_if(current->session_clips, std::back_inserter(next->session_clips),
	                     [&](const Clip* clip) { return clip != object; });
	std::ranges::copy_if(current->arrangement_only_clips, std::back_inserter(next->arrangement_only_clips),
	                     [&](const Clip* clip) { return clip != object; });
	next->song = current->song;
	next->complete = current->complete;
	try {
		g_topology.reserve_publish(next.get()); // reserve_spare made this room, unless another retire since took it
	} catch (...) {
		// No room after all: the old snapshot is let go of, not freed
		(void)g_topology.withdraw_unretired();
	}
	g_topology.publish(std::move(next));
#ifdef DELUGE_HOST
	g_direct_swaps.fetch_add(1, std::memory_order_relaxed);
#endif
	reserve_spare(*g_topology.current());
}

const TopologySnapshot* published_topology() noexcept {
	return g_topology.current();
}

uint32_t published_generation() noexcept {
	return published_gen.load(std::memory_order_acquire);
}

Output* first_listed_output(const ::Song& song) noexcept {
	return song.live.media.first_output;
}

const TopologySnapshot* render_topology(const ::Song& song) noexcept {
	if (!memory::onRenderTier()) {
		return newest_topology(song); // the interaction tier owns the lists: it reads their newest snapshot
	}
	// The render reads what it took with the batch of its lists' last change
	const TopologySnapshot* snapshot = published_topology();
	return snapshot != nullptr && snapshot->song == &song ? snapshot : nullptr;
}

#ifdef DELUGE_HOST
namespace {

std::atomic<uint32_t> agreed{0};
std::atomic<uint32_t> mismatches{0};
std::atomic<uint32_t> missing{0};

/// The sites whose change a snapshot fell behind, each once: the newest noted change when a mismatch was seen.
constexpr std::size_t kSites = 8;
std::array<std::atomic<const char*>, kSites> site_files{};
std::array<std::atomic<uint32_t>, kSites> site_lines{};

void note_mismatch_site() noexcept {
	const char* file = detail::last_change_file.load(std::memory_order_relaxed);
	const uint32_t line = detail::last_change_line.load(std::memory_order_relaxed);
	for (std::size_t i = 0; i < kSites; ++i) {
		const char* held = site_files[i].load(std::memory_order_relaxed);
		if (held == nullptr) {
			site_files[i].store(file, std::memory_order_relaxed);
			site_lines[i].store(line, std::memory_order_relaxed);
			return;
		}
		if (held == file && site_lines[i].load(std::memory_order_relaxed) == line) {
			return;
		}
	}
}

[[nodiscard]] bool clips_agree(const ClipArray& clips, const std::vector<Clip*>& snapshot) {
	return std::ranges::equal(clips, snapshot);
}

[[nodiscard]] bool track_agrees(const Output& output, const TrackView& view) {
	return &output == view.runtime;
}

[[nodiscard]] bool snapshot_agrees(const ::Song& song, const TopologySnapshot& snapshot) {
	size_t track = 0;
	for (const Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		if (!output->id()) {
			continue;
		}
		if (track >= snapshot.tracks.size() || !track_agrees(*output, snapshot.tracks[track])) {
			return false;
		}
		++track;
	}
	return track == snapshot.tracks.size() && clips_agree(song.live.clips.session_clips, snapshot.session_clips)
	       && clips_agree(song.live.clips.arrangement_only_clips, snapshot.arrangement_only_clips);
}

} // namespace

void check_topology_shadow(const ::Song& song) noexcept {
	if (memory::onRenderTier() && topology_behind_newest()) {
		return; // the render reads the snapshot its last batch carried: a newer one waits for the next take
	}
	const TopologySnapshot* snapshot = memory::onRenderTier() ? published_topology() : newest_topology(song);
	if (snapshot == nullptr || snapshot->song != &song) {
		missing.fetch_add(1, std::memory_order_relaxed);
		return;
	}
	if (snapshot_agrees(song, *snapshot)) {
		agreed.fetch_add(1, std::memory_order_relaxed);
		return;
	}
	mismatches.fetch_add(1, std::memory_order_relaxed);
	note_mismatch_site();
}

TopologyShadowCounts topology_shadow_counts() noexcept {
	return {
	    .agreed = agreed.load(std::memory_order_relaxed),
	    .mismatches = mismatches.load(std::memory_order_relaxed),
	    .missing = missing.load(std::memory_order_relaxed),
	};
}

uint32_t incomplete_publishes() noexcept {
	return g_incomplete_publishes.load(std::memory_order_relaxed);
}

std::string topology_mismatch_sites() {
	std::string sites;
	for (std::size_t i = 0; i < kSites; ++i) {
		const char* file = site_files[i].load(std::memory_order_relaxed);
		if (file == nullptr) {
			break;
		}
		std::array<char, 11> line{};
		sites += sites.empty() ? "" : " ";
		sites += file;
		sites += ':';
		sites += deluge::base::text::format_int(line, site_lines[i].load(std::memory_order_relaxed));
	}
	return sites;
}

namespace {
std::atomic<uint32_t> retired_while_named{0};

[[nodiscard]] bool names(const TopologySnapshot& snapshot, const void* object) {
	return snapshot_names(snapshot, object);
}
} // namespace

namespace {
/// Whether the published track table names @p object.
[[nodiscard]] bool instances_name(const void* object) {
	const TrackTable* table = published_tracks();
	if (table == nullptr) {
		return false;
	}
	return std::ranges::any_of(table->tracks, [&](const TrackEntry& track) {
		return track.runtime == object
		       || std::ranges::any_of(track.views, [&](const InstanceView& view) { return view.clip == object; })
		       || std::ranges::contains(track.rows, object);
	});
}
} // namespace

void check_retired_unnamed(const void* object) noexcept {
	const TopologySnapshot* snapshot = published_topology();
	if ((snapshot != nullptr && names(*snapshot, object)) || instances_name(object)) {
		retired_while_named.fetch_add(1, std::memory_order_relaxed);
	}
}

uint32_t topology_retired_while_named() noexcept {
	return retired_while_named.load(std::memory_order_relaxed);
}

uint32_t topology_direct_swaps() noexcept {
	return g_direct_swaps.load(std::memory_order_relaxed);
}

uint32_t batch_parts_declined() noexcept {
	return g_parts_declined.load(std::memory_order_relaxed);
}

bool published_topology_names(const void* object) noexcept {
	const TopologySnapshot* snapshot = published_topology();
	return snapshot != nullptr && snapshot_names(*snapshot, object);
}

} // namespace deluge::model

/// @brief [task] Retires seen while the published topology snapshot still named the object, for the golden harness's
///        exit check.
extern "C" uint32_t deluge_topology_retired_while_named(void) {
	return deluge::model::topology_retired_while_named();
}

namespace deluge::model {
namespace {
std::atomic<uint32_t> walks_snapshot{0};
std::atomic<uint32_t> walks_missing{0};
std::atomic<uint32_t> walks_changed{0};
} // namespace

void note_render_walk(bool snapshot, bool changed) noexcept {
	(snapshot ? walks_snapshot : walks_missing).fetch_add(1, std::memory_order_relaxed);
	if (changed) {
		walks_changed.fetch_add(1, std::memory_order_relaxed);
	}
}

RenderWalkCounts render_walk_counts() noexcept {
	return {
	    .snapshot = walks_snapshot.load(std::memory_order_relaxed),
	    .missing = walks_missing.load(std::memory_order_relaxed),
	    .changed_mid_walk = walks_changed.load(std::memory_order_relaxed),
	};
}

void discount_deliberate_changed_walk() noexcept {
	walks_changed.fetch_sub(1, std::memory_order_relaxed);
}

} // namespace deluge::model

/// @brief [task] Snapshot walks during which a change to the lists was noted, for the golden harness's exit check.
extern "C" uint32_t deluge_render_walks_changed(void) {
	return deluge::model::render_walk_counts().changed_mid_walk;
}

/// @brief [task] Blocks whose topology snapshot differed from the render's lists with nothing unpublished, for the
///        golden harness's exit check.
extern "C" uint32_t deluge_topology_mismatches(void) {
	return deluge::model::topology_shadow_counts().mismatches;
}

/// @brief [task] Render blocks that found no published snapshot of the current song, for the golden harness's exit
///        check: a song is published before the render gets it.
extern "C" uint32_t deluge_topology_missing(void) {
	return deluge::model::topology_shadow_counts().missing;
}

/// @brief [task] The sites of the newest noted change at each topology mismatch ("file:line ..."), for the golden
///        harness's exit check. Valid until the next call.
extern "C" const char* deluge_topology_mismatch_sites(void) {
	static std::string sites;
	sites = deluge::model::topology_mismatch_sites();
	return sites.c_str();
}
#else
} // namespace deluge::model
#endif
