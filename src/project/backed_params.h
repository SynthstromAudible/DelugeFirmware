/*
 * Copyright © 2016-2023 Synthstrom Audible Limited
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

#include "project/param_address.h"    // OwnerId
#include "project/param_automation.h" // DocParamManager
#include "project/param_store_map.h"
#include "project/record_store.h"
#include "project/shared.h"
import std.compat;

namespace deluge::project {

/// @brief Composite identity of one instrument-shared automation store, mirroring `ParamBackup`'s
/// owner-and-clip key in serial terms, free of engine pointers.
///
/// The `owner` is an `INSTRUMENT` (SoundInstrument / Kit, by Output::id) or a `DRUM` (SoundDrum, by Drum::id), and
/// `clip_id` is which clip's override this is; nullopt is the owner's shared default (the null-Clip backup entry).
/// Ordered so it can key the `fast_map` (a `std::map`) store.
struct BackedParamKey {
	OwnerId owner{};
	std::optional<uint32_t> clip_id{};

	auto operator<=>(const BackedParamKey&) const = default;
};

/// @brief Per-(owner, clip) automation node storage for the params that migrate between a clip's live manager, the
/// instrument/drum shared default, and NoteRows (synth, kit clip-level FX, and per-drum params).
///
/// This is the persistent-tree form of `ParamBackup`: the nodes live here (addressed by `Song::resolveParam` via a
/// `ParamAddress`), while the engine `ParamManager`/`ParamBackup` retains only the interpolation cursors. Keyed by
/// stable serial ids, so it is unaffected by clip reorders and by `stealParamCollectionsFrom` moving the engine
/// cursor-holder. A component of `deluge::project::Song`.
struct BackedParams {
	ParamStoreMap<BackedParamKey> by_owner;
	/// @brief What notes a write of the store's records (RecordStore::Noted).
	using Noted = ParamStoreMap<BackedParamKey>::Noted;

	/// @return The manager for exactly (@p owner, @p clip_id), to read, or nullptr. Valid until its next write.
	[[nodiscard]] const DocParamManager* find(const OwnerId& owner, std::optional<uint32_t> clip_id) const {
		return by_owner.find(BackedParamKey{.owner = owner, .clip_id = clip_id});
	}
	/// @return The manager for (@p owner, @p clip_id), to write (copied first while anything else holds it), or nullptr
	/// when there is none.
	DELUGE_UNNOTED_ENTRY [[nodiscard]] DocParamManager* writable(const OwnerId& owner,
	                                                             std::optional<uint32_t> clip_id) {
		return by_owner.writable(BackedParamKey{.owner = owner, .clip_id = clip_id}, by_owner.installed());
	}
	/// @brief As writable() above, the version it replaces noted first by @p by.
	[[nodiscard]] DocParamManager* writable(const OwnerId& owner, std::optional<uint32_t> clip_id, const Noted& by) {
		return by_owner.writable(BackedParamKey{.owner = owner, .clip_id = clip_id}, by);
	}
	/// @return The manager for (@p owner, @p clip_id), to write: an empty one made when there is none.
	DELUGE_UNNOTED_ENTRY [[nodiscard]] DocParamManager& write(const OwnerId& owner, std::optional<uint32_t> clip_id) {
		return *by_owner.write(BackedParamKey{.owner = owner, .clip_id = clip_id}, by_owner.installed());
	}
	/// @brief As write() above, the version it replaces noted first by @p by.
	[[nodiscard]] DocParamManager& write(const OwnerId& owner, std::optional<uint32_t> clip_id, const Noted& by) {
		return *by_owner.write(BackedParamKey{.owner = owner, .clip_id = clip_id}, by);
	}
	/// @brief The manager for @p key becomes @p manager.
	DELUGE_UNNOTED_ENTRY void put(const BackedParamKey& key, DocParamManager manager) {
		by_owner.restore(key, Shared<DocParamManager>::make(std::move(manager)), by_owner.installed());
	}
	/// @brief As put() above, the version it replaces noted first by @p by.
	void put(const BackedParamKey& key, DocParamManager manager, const Noted& by) {
		by_owner.restore(key, Shared<DocParamManager>::make(std::move(manager)), by);
	}
	/// @brief Drop the manager for (@p owner, @p clip_id).
	DELUGE_UNNOTED_ENTRY void remove(const OwnerId& owner, std::optional<uint32_t> clip_id) {
		by_owner.erase(BackedParamKey{.owner = owner, .clip_id = clip_id}, by_owner.installed());
	}
	/// @brief As remove() above, the version it replaces noted first by @p by.
	void remove(const OwnerId& owner, std::optional<uint32_t> clip_id, const Noted& by) {
		by_owner.erase(BackedParamKey{.owner = owner, .clip_id = clip_id}, by);
	}
	/// @return The keys of @p owner's managers, its clipless one first, then by clip.
	[[nodiscard]] std::vector<BackedParamKey> keys_of(const OwnerId& owner) const {
		std::vector<BackedParamKey> keys;
		for (const auto& [key, manager] : by_owner) {
			if (key.owner == owner) {
				keys.push_back(key);
			}
		}
		return keys;
	}
	/// @return Whether @p owner has any manager.
	[[nodiscard]] bool holds_owner(const OwnerId& owner) const {
		return std::ranges::any_of(by_owner, [&](const auto& entry) { return entry.first.owner == owner; });
	}

	/// @brief Drop every manager for @p owner (all clip overrides): on an instrument's or drum's death.
	/// @pre The owner's engine ParamManagers are gone, so nothing is still bound to these stores.
	DELUGE_UNNOTED_ENTRY void removeOwner(const OwnerId& owner) {
		for (const BackedParamKey& key : keys_of(owner)) {
			by_owner.erase(key, by_owner.installed());
		}
	}
	/// @brief As removeOwner() above, each version it lets go of noted first by @p by.
	void removeOwner(const OwnerId& owner, const Noted& by) {
		for (const BackedParamKey& key : keys_of(owner)) {
			by_owner.erase(key, by);
		}
	}

	/// @brief Whether @p a and @p b hold the same managers, whichever versions hold them.
	friend bool operator==(const BackedParams& a, const BackedParams& b) {
		return same_managers(a.by_owner, b.by_owner);
	}
};

} // namespace deluge::project
