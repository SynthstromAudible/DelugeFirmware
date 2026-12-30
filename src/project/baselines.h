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

/// @file
/// @brief Each owner's baselines: the values its params, cable routes and CCs hold across its clips. A clip's value
/// of a param is an offset from its owner's baseline (`DocAutoParam::clip_offset`), and each automation node an
/// offset from that. The owners with baselines are a synth, a kit, a sound drum, an audio track, a MIDI track and the
/// song (its own params); expression and a melodic row's lanes have none (their baseline is 0).

#include "plugin/types/param.h"
#include "project/containers.h"
#include "project/owner_key.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/parts.h"
#include "project/record_store.h"

import std.compat;

namespace deluge::project {

class Recorder;
class Song;
struct SongDocument;

/// @brief A cable route's baseline: its amount, and its polarity with it (#5425 keeps the two together).
struct RouteBaseline {
	int32_t amount{0};
	uint8_t polarity{1}; ///< 0 unipolar, 1 bipolar, as DocCable's
	bool operator==(const RouteBaseline&) const = default;
};

/// @brief One owner's baselines. A route is keyed by its cable's depth id, which names its destination and its
/// sources, nearest first.
struct DocBaselines {
	model_map<plugin::ParamId, int32_t> params;
	model_map<plugin::ParamId, RouteBaseline> routes;
	model_map<uint8_t, int32_t> ccs;

	/// An undo restores each param, route and CC on its own (parts.h).
	auto parts() { return std::tie(params, routes, ccs); }
	[[nodiscard]] auto parts() const { return std::tie(params, routes, ccs); }

	/// @brief Whether @p a and @p b hold the same baselines: a param or CC at 0 is the same as none, as each reads 0; a
	/// route is the same only as itself, as a held route keeps its polarity at amount 0.
	friend bool operator==(const DocBaselines& a, const DocBaselines& b) {
		return same_nonzero(a.params, b.params) && a.routes == b.routes && same_nonzero(a.ccs, b.ccs);
	}

private:
	/// @brief Whether @p a and @p b hold the same nonzero entries.
	template <class Map>
	[[nodiscard]] static bool same_nonzero(const Map& a, const Map& b) {
		const auto covered = [](const Map& from, const Map& in) {
			return std::ranges::all_of(from, [&](const auto& entry) {
				const auto found = in.find(entry.first);
				return entry.second == 0 || (found != in.end() && found->second == entry.second);
			});
		};
		return covered(a, b) && covered(b, a);
	}
};

static_assert(parts_cover<DocBaselines>(), "every member of DocBaselines is in its parts()");

/// @brief Every owner's baselines. An owner, param, route or CC with none reads 0 (a route: amount 0, bipolar).
struct Baselines {
	/// Each owner's table, as a version a copy of the baselines shares until either side writes it.
	RecordStore<OwnerId, DocBaselines> by_owner;

	/// @return @p owner's table, or nullptr when it has none. Valid until the owner's table is next written.
	[[nodiscard]] const DocBaselines* of(const OwnerId& owner) const { return by_owner.find(owner); }

	[[nodiscard]] int32_t param(const OwnerId& owner, plugin::ParamId id) const;
	[[nodiscard]] RouteBaseline route(const OwnerId& owner, plugin::ParamId depth) const;
	/// @brief Whether @p owner's table holds route @p depth: one with a strength, or a cleared one keeping its
	/// polarity.
	[[nodiscard]] bool holds_route(const OwnerId& owner, plugin::ParamId depth) const;
	[[nodiscard]] int32_t cc(const OwnerId& owner, uint8_t cc) const;

	/// @brief Whether @p a and @p b give every owner the same table, whichever versions hold them: an owner with none
	/// is the same as one whose table holds nothing but zeros.
	friend bool operator==(const Baselines& a, const Baselines& b) {
		const auto covered = [](const Baselines& from, const Baselines& in) {
			return std::ranges::all_of(from.by_owner, [&](const auto& entry) {
				const DocBaselines* other = in.of(entry.first);
				return entry.second == (other != nullptr ? *other : DocBaselines{});
			});
		};
		return covered(a, b) && covered(b, a);
	}
};

/// @brief The owner whose baselines the lanes of @p lane_owner are offsets from: a synth's, kit's or audio or MIDI
/// track's (a clip's lanes over its track's), a sound drum's, the song's for its own params; nullopt for a melodic
/// row's (its baseline is 0).
[[nodiscard]] std::optional<OwnerId> baseline_owner_of(const Song& song, const OwnerKey& lane_owner);
/// @copydoc baseline_owner_of(const Song&, const OwnerKey&)
[[nodiscard]] std::optional<OwnerId> baseline_owner_of(const SongDocument& song, const OwnerKey& lane_owner);

/// @brief The baseline the lane at @p address is an offset from: its owner's for its param, route or CC; 0 for
/// expression, the arp and an owner with none.
[[nodiscard]] int32_t baseline_for(const Song& song, const ParamAddress& address);

/// @brief The baseline @p table (one owner's) holds for the lane @p id in @p space: a cable depth's its route's amount;
/// 0 where it holds none.
[[nodiscard]] int32_t baseline_in(const DocBaselines& table, ParamSpace space, plugin::ParamId id);

/// @brief The baseline in @p baselines of the lane @p id in @p space of @p owner: a cable depth's its route's amount.
[[nodiscard]] int32_t baseline_of(const Baselines& baselines, const OwnerId& owner, ParamSpace space,
                                  plugin::ParamId id);

/// @brief What a song file's tables name of one owner's baselines, where they are its baselines already (#5425's
/// `presetPatchCables`, `presetPatchCablePolarities` and `presetMidiValues`).
struct NamedBaselines {
	bool routes{false};                      ///< a route table: a route it leaves out has amount 0
	bool ccs{false};                         ///< a CC table: a CC it leaves out is 0
	std::vector<plugin::ParamId> polarities; ///< the routes whose polarity a table names
	bool operator==(const NamedBaselines&) const = default;
};

/// @brief Whether the table of @p owner in @p song names param @p id: a set holds a slot for every param of its block,
/// some of which its owner may not have.
using ParamNamed = bool (*)(const Song& song, const OwnerId& owner, plugin::ParamId id);

/// @brief The depth id of the cable a set's cable list (DocParamManager::cables) names as @p cable: the host decodes
/// the runtime's word it is held by.
using CableDepthOf = plugin::ParamId (*)(plugin::ParamId cable);

/// The most cables a set patches: a voice's kMaxNumPatchCables, which the engine asserts equal.
inline constexpr std::size_t kMaxRoutesPerSet = 32;

/// @brief The routes of @p owner in @p baselines that a set holding @p cables lacks: each nonzero route whose depth no
/// cable of @p cables names (through @p depth_of; null: the list names depths), by depth id, in depth-id order. A
/// clip plays them though it holds none (decision 7: the set holds only what it changes).
[[nodiscard]] std::vector<std::pair<plugin::ParamId, RouteBaseline>> routes_lacking(const Baselines& baselines,
                                                                                    const OwnerId& owner,
                                                                                    std::span<const DocCable> cables,
                                                                                    CableDepthOf depth_of = nullptr);

/// @brief Whether a set holding @p cables patches, within a voice's kMaxRoutesPerSet, its own cables, @p owner's
/// nonzero routes in @p baselines it lacks and those of @p new_routes it lacks. A set already over still fits an edit
/// whose routes are all its own cables: it plays them as before.
/// @param new_routes Depth ids.
[[nodiscard]] bool cables_fit(const Baselines& baselines, const OwnerId& owner, std::span<const DocCable> cables,
                              std::span<const plugin::ParamId> new_routes = {}, CableDepthOf depth_of = nullptr);

/// @brief How many routes a set holding @p cables patches: its own cables and @p owner's nonzero routes it lacks.
[[nodiscard]] std::size_t patched_count(const Baselines& baselines, const OwnerId& owner,
                                        std::span<const DocCable> cables, CableDepthOf depth_of = nullptr);

/// @brief Whether every set of @p owner in @p song (each clip's, each row's, its clipless set) patches, within a
/// voice's kMaxRoutesPerSet, its own cables, the owner's nonzero routes it lacks and those of @p new_routes it lacks.
/// @param new_routes Depth ids.
[[nodiscard]] bool routes_fit(const Song& song, const OwnerId& owner, std::span<const plugin::ParamId> new_routes,
                              CableDepthOf depth_of = nullptr);
/// @brief routes_fit with @p owner's routes read from @p baselines, not @p song's: what a step leaves, say.
[[nodiscard]] bool routes_fit(const Song& song, const Baselines& baselines, const OwnerId& owner,
                              std::span<const plugin::ParamId> new_routes, CableDepthOf depth_of = nullptr);

/// @brief Take each owner's baselines from a song as read: the clipless set's values where the owner has one, else
/// its first clip's (its lowest clip id); a route's amount and polarity from the same set. Every lane of the owner's
/// sets then holds its value as an offset from them. Run once, on the song's lanes as read (each over baseline 0).
///
/// A baseline the owner holds already stays, so a file's tables come first. Where @p named records an owner's
/// tables, a route or CC its table leaves out is 0, not its first set's, a route's amount comes from its first set
/// only where it has no route table, and a route's polarity a table does not name comes from the first set holding
/// the route (its cable's, found through @p depth_of).
/// @param song     The song, as read.
/// @param named    Each owner's tables, for a file that names its baselines in part.
/// @param depth_of How a set's cable list names a cable's depth (a route's polarity is its cable's).
/// @param names    Which params an owner's table names: a set's slot for a param no table names holds no baseline.
///                 Unset, every slot does.
/// @param by       What notes the writes.
void take_baselines(Song& song, const model_map<OwnerId, NamedBaselines>& named, CableDepthOf depth_of,
                    ParamNamed names, Recorder by);
/// @brief As take_baselines(Song&, …), on a decoded document: the same steps, so a decode holds what a load holds.
void take_baselines(SongDocument& song, const model_map<OwnerId, NamedBaselines>& named = {},
                    CableDepthOf depth_of = nullptr);

/// @brief How a set's cable list names the cable of depth id @p depth: the runtime's word for it.
using CableWordOf = plugin::ParamId (*)(plugin::ParamId depth);

/// @brief Pin each nonzero route a set lacks at clip value 0: a cable (the route's polarity) whose depth lane is the
/// route's baseline less, where the set holds no lane of it already, while the set has a slot for it. A song saved
/// before a clip played the routes it lacks (#5425's, and ours before paramLayers 2) played such a clip without them; a
/// load runs this after take_baselines() so it sounds as saved.
/// @param depth_of How a set's cable list names a cable's depth.
/// @param word_of  How a set's cable list names the cable of a depth.
/// @param by       What notes the writes.
void pin_lacking_routes(Song& song, CableDepthOf depth_of, CableWordOf word_of, Recorder by);
/// @brief As pin_lacking_routes(Song&, …), on a decoded document.
void pin_lacking_routes(SongDocument& song, CableDepthOf depth_of, CableWordOf word_of);

/// @brief Take the song's own params (`master_params`) as its baselines: each its lane's value as read, clamped to
/// the int32 range, the lane holding the rest as its offset (#5425's song baselines, taken at every load and new song,
/// never saved). Replaces any it held. A tempo lane's absolute nodes stay as they are. @p by notes the writes.
void take_song_baselines(Song& song, Recorder by);
/// @brief As take_song_baselines(Song&), on a decoded document.
void take_song_baselines(SongDocument& song);
/// @brief The song's own params as a save writes them: each lane at its value, its baseline added back (a load takes
/// the baselines again).
/// @param song The song.
/// @return Its `master_params`, each lane's offset over baseline 0.
[[nodiscard]] DocParamManager song_param_values(const SongDocument& song);

/// @brief Return @p set's values to @p owner's baselines (#5425's Reset Param Values): every param, cable depth and CC
/// lane gets clip offset 0, its automation kept (an absolute tempo lane's nodes stay the tempos they are). A cable or
/// CC left unautomated that @p owner holds no route or CC for (it plays nothing) leaves the set; one @p owner holds
/// stays, with the clip's polarity. Expression and arp lanes are not the owner's: untouched.
/// @param owner    The owner whose baselines @p set's lanes are offsets from; none: every baseline is 0.
/// @param depth_of How @p set's cable list names a cable's depth (null: by its depth id).
/// @return Whether anything changed.
bool reset_offsets(DocParamManager& set, const Baselines& baselines, const std::optional<OwnerId>& owner,
                   CableDepthOf depth_of = nullptr);

/// @brief Make @p value the baseline of param @p id of @p owner. Each clip's offset stays, so every clip's value moves
/// with it (a track value change, #5425's). @p by notes the write.
void set_baseline(Song& song, const OwnerId& owner, plugin::ParamId id, int32_t value, Recorder by);

/// @brief Make @p route the baseline of route @p depth of @p owner, its polarity with it. An amount of 0 erases it but
/// for a polarity other than bipolar, which a cleared route keeps (#5425's: a linked edit recreating it gives it that).
/// Each clip's offset stays. @p by notes the write.
void set_route_baseline(Song& song, const OwnerId& owner, plugin::ParamId depth, RouteBaseline route, Recorder by);

/// @brief Make @p value the baseline of CC @p cc of @p owner; 0 erases it. Each clip's offset stays. @p by notes the
/// write.
void set_cc_baseline(Song& song, const OwnerId& owner, uint8_t cc, int32_t value, Recorder by);

/// @brief Give each set of @p owner lacking CC @p cc its entry at offset 0, so it sends the baseline (#5425's linked
/// CC edit).
/// @param by What notes the writes.
/// @return The sets that gained it.
[[nodiscard]] std::vector<OwnerKey> gain_cc(Song& song, const OwnerId& owner, uint8_t cc, Recorder by);

/// @brief Add @p shift to the clip offset of each lane of @p owner's sets reading the baseline of @p id in @p space:
/// what an undo of a baseline edit, moved by a preset save past what an int32 baseline holds, keeps (#5425's offset
/// shift). A set lacking the lane is left alone. @p by notes the writes.
void shift_offsets(Song& song, const OwnerId& owner, ParamSpace space, plugin::ParamId id, int64_t shift, Recorder by);

/// @brief A cable a linked clear took out of a set: where it was, and its depth lane where it had one.
struct ClearedCable {
	OwnerKey set;
	std::size_t index{0};
	DocCable cable;
	std::optional<DocCableDepth> lane;
};

/// @brief Take out of each set of @p owner its cable of route @p depth holding nothing of its own (no depth lane, or
/// one at offset 0 with no automation): with the route cleared it plays nothing (#5425's linked clear). A cable holding
/// a strength of its own stays.
/// @param depth_of How a set's cable list names a cable's depth (null: by its depth id).
/// @param by       What notes the writes.
/// @return The cables taken out, in the order taken.
[[nodiscard]] std::vector<ClearedCable> clear_route_cables(Song& song, const OwnerId& owner, plugin::ParamId depth,
                                                           CableDepthOf depth_of, Recorder by);

/// @brief Whether each set of @p cleared, given its cable back, patches within kMaxRoutesPerSet with route @p depth
/// at @p route: what undoing the clear needs. A set which lacked the route is not asked (it gains no cable).
[[nodiscard]] bool cleared_cables_fit(const Song& song, const OwnerId& owner, plugin::ParamId depth,
                                      RouteBaseline route, std::span<const ClearedCable> cleared,
                                      CableDepthOf depth_of = nullptr);
/// @brief cleared_cables_fit with @p owner's other routes read from @p baselines, not @p song's.
[[nodiscard]] bool cleared_cables_fit(const Song& song, const Baselines& baselines, const OwnerId& owner,
                                      plugin::ParamId depth, RouteBaseline route, std::span<const ClearedCable> cleared,
                                      CableDepthOf depth_of = nullptr);

/// @brief Give each set of @p cleared its cable back where it was, with its depth lane, noted by @p by.
void restore_route_cables(Song& song, std::span<const ClearedCable> cleared, Recorder by);

/// @brief Make @p table @p owner's whole table of baselines at once, moving none of its clips' offsets. Where @p owner
/// has a table already it allocates nothing the moved-in table did not bring (a preset save's last step, which cannot
/// fail). @p by notes the write.
void replace_baselines(Song& song, const OwnerId& owner, DocBaselines table, Recorder by);

} // namespace deluge::project
