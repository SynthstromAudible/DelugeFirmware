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

#include "model/clip/clip_array.h"
#include "model/song/song.h"
#include "model/topology/render_walk.h"
#include "model/topology/revert_probe.h"
#include "model/topology/topology_generation.h"
#include "model/topology/topology_snapshot.h"
#include "model/topology/track_table.h"
#include "processing/engines/audio_engine.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <memory>
#include <optional>
#include <system_error>
#include <utility>
#include <vector>

#ifdef DELUGE_HOST
#include "model/clip/clip.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/output.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <string>
#endif

namespace deluge::model {
namespace {

/// The slot owns its snapshot: mutable here so it can be destroyed, handed out const.
std::atomic<TopologySnapshot*> published{nullptr};
std::atomic<uint32_t> published_gen{0};
#ifdef DELUGE_HOST
std::atomic<uint32_t> g_incomplete_publishes{0};
#endif

void destroy_snapshot(void* snapshot) {
	delete static_cast<TopologySnapshot*>(snapshot);
}

/// The snapshot of a song a swap is about to make current, built before the swap; the swap moves it into the slot.
std::atomic<TopologySnapshot*> incoming{nullptr};
/// The generation of noted changes the incoming snapshot was built at.
std::atomic<uint32_t> incoming_gen{0};
/// The snapshot a swap moved out of the slot, for the interaction tier to retire (the swap may run on the render).
std::atomic<TopologySnapshot*> swapped_out{nullptr};
#ifdef DELUGE_HOST
std::atomic<uint32_t> g_swaps_unpublished{0};
std::atomic<uint32_t> g_swaps_let_go{0};
#endif

/// [interaction] Retires the snapshot a swap moved out, if any.
void retire_swapped_out() {
	if (swapped_out.load(std::memory_order_acquire) == nullptr) {
		return;
	}
	AudioEngine::reserveRetirements(1);
	if (TopologySnapshot* old = swapped_out.exchange(nullptr, std::memory_order_acq_rel); old != nullptr) {
		AudioEngine::retireMemory(old, &destroy_snapshot);
	}
}

/// [interaction] A snapshot kept with room for the published one's lists, and room on the retire list for the swap,
/// so a retire republishes without allocating.
std::unique_ptr<TopologySnapshot> spare;

/// Puts @p next in the slot and retires what it held.
void swap_in(std::unique_ptr<TopologySnapshot> next) {
	AudioEngine::reserveRetirements(1);
	if (TopologySnapshot* old = published.exchange(next.release(), std::memory_order_acq_rel); old != nullptr) {
		AudioEngine::retireMemory(old, &destroy_snapshot);
	}
}

/// Makes the spare as roomy as @p like, and the retire list room for one more; on no room the spare stays as it is.
void reserve_spare(const TopologySnapshot& like) noexcept {
	try {
		if (!spare) {
			spare = std::make_unique<TopologySnapshot>();
		}
		spare->tracks.reserve(like.tracks.size());
		spare->session_clips.reserve(like.session_clips.size());
		spare->arrangement_only_clips.reserve(like.arrangement_only_clips.size());
		AudioEngine::reserveRetirements(1);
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
	reserve_spare(*published.load(std::memory_order_relaxed));
	return true;
}

void clear_published_topology() {
	swap_in(nullptr);
}

bool publish_incoming_topology(::Song& song, uint32_t generation) {
	retire_swapped_out();
	std::optional<TopologySnapshot> built = build_topology_snapshot(song.project.topology, song);
	if (!built || !built->complete) {
		return false;
	}
	AudioEngine::reserveRetirements(1);
	auto next = std::make_unique<TopologySnapshot>(std::move(*built));
	incoming_gen.store(generation, std::memory_order_relaxed);
	if (TopologySnapshot* old = incoming.exchange(next.release(), std::memory_order_acq_rel); old != nullptr) {
		AudioEngine::retireMemory(old, &destroy_snapshot);
	}
	return true;
}

void discard_incoming_topology() {
	AudioEngine::reserveRetirements(1);
	if (TopologySnapshot* old = incoming.exchange(nullptr, std::memory_order_acq_rel); old != nullptr) {
		AudioEngine::retireMemory(old, &destroy_snapshot);
	}
}

void promote_incoming_topology(const ::Song& song) noexcept {
	TopologySnapshot* in = incoming.load(std::memory_order_acquire);
	if (in == nullptr || in->song != &song) {
		note_topology_change(); // the next publish point refreshes and publishes the song from its runtime
#ifdef DELUGE_HOST
		g_swaps_unpublished.fetch_add(1, std::memory_order_relaxed);
#endif
		return;
	}
	incoming.store(nullptr, std::memory_order_release);
	TopologySnapshot* old = published.exchange(in, std::memory_order_acq_rel);
	published_gen.store(incoming_gen.load(std::memory_order_relaxed), std::memory_order_release);
	TopologySnapshot* none = nullptr;
	if (old != nullptr && !swapped_out.compare_exchange_strong(none, old, std::memory_order_acq_rel)) {
		// A swap the interaction tier has not caught up with yet holds the slot: this one is let go of, not freed
#ifdef DELUGE_HOST
		g_swaps_let_go.fetch_add(1, std::memory_order_relaxed);
#endif
	}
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
		// No room on the retire list: what is left is let go of at the next swap's publish
	}
}

#ifdef DELUGE_HOST
uint32_t swaps_unpublished() noexcept {
	return g_swaps_unpublished.load(std::memory_order_relaxed);
}

bool incoming_held() noexcept {
	return incoming.load(std::memory_order_acquire) != nullptr || incoming_tracks_held();
}

bool swapped_out_held() noexcept {
	return swapped_out.load(std::memory_order_acquire) != nullptr || swapped_out_tracks_held();
}

uint32_t swaps_let_go() noexcept {
	return g_swaps_let_go.load(std::memory_order_relaxed) + track_swaps_let_go();
}
#endif

void republish_topology_without(const void* object) noexcept {
	const TopologySnapshot* current = published.load(std::memory_order_relaxed);
	if (current == nullptr || (current->song != object && !snapshot_names(*current, object))) {
		return; // nothing published names it
	}
	if (current->song == object || !spare_holds(*current)) {
		// Its song goes, or there is no room to build one without it: the render has no snapshot until the next publish
		try {
			clear_published_topology();
		} catch (...) {
			// No room on the retire list: the snapshot is let go of, not freed
			(void)published.exchange(nullptr, std::memory_order_acq_rel);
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
	// The retire list has the room reserve_spare made for this swap
	TopologySnapshot* old = published.exchange(next.release(), std::memory_order_acq_rel);
	try {
		AudioEngine::retireMemory(old, &destroy_snapshot);
	} catch (...) {
		// No room after all: the old snapshot is let go of, not freed
	}
	reserve_spare(*published.load(std::memory_order_relaxed));
}

const TopologySnapshot* published_topology() noexcept {
	return published.load(std::memory_order_acquire);
}

uint32_t published_generation() noexcept {
	return published_gen.load(std::memory_order_acquire);
}

Output* first_listed_output(const ::Song& song) noexcept {
	return song.live.media.first_output;
}

const TopologySnapshot* render_topology(const ::Song& song) noexcept {
	// Every change to the lists is published before the render runs again: its song's newest snapshot is the lists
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
	const TopologySnapshot* snapshot = published_topology();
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
		std::array<char, 16> line{};
		const auto [end, error] =
		    std::to_chars(line.data(), line.data() + line.size(), site_lines[i].load(std::memory_order_relaxed));
		sites += sites.empty() ? "" : " ";
		sites += file;
		sites += ':';
		sites.append(line.data(), error == std::errc{} ? end : line.data());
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
