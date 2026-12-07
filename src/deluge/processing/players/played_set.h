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

#include "processing/players/published_source.h"
#include "project/lane_play.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace deluge::players {
namespace lane_play = project::lane_play;

/// @brief Where and how a player is played: the timeline position and direction, the lane facts aside.
struct Position {
	int32_t pos{};
	int32_t length{2147483647};
	bool reversed{};
	bool pingponged{};
	bool may_interpolate{true};
};

/// @brief One set's played values: a slot per param in the engine's layout, each slot's play state stepped over the
///        lane its key names in the bound source. Fixed size: nothing is allocated after it is made.
template <std::size_t N>
class PlayedSet {
public:
	/// @brief Bind to @p source with a slot per key in @p keys, and derive every slot at @p at: an automated lane seeks
	///        there, any other lane takes its base. Overrides and latches are cleared.
	/// @param float_slots Whether each slot interpolates in float (indexed like @p keys; empty for none).
	void bind(const PublishedSource& source, std::span<const int32_t> keys, const Position& at,
	          std::span<const bool> float_slots = {}) {
		source_ = source;
		count_ = static_cast<int32_t>(std::min(keys.size(), N));
		for (int32_t s = 0; s < count_; s++) {
			keys_[s] = keys[s];
			float_[s] = !float_slots.empty() && float_slots[s];
			derive(s, at);
		}
		generation_ = source_.generation();
	}
	/// @brief Bind to nothing: the slots keep their values and are no longer stepped.
	void unbind() {
		source_ = {};
		count_ = 0;
	}
	[[nodiscard]] bool bound() const { return source_.bound(); }
	[[nodiscard]] const PublishedSource& source() const { return source_; }
	[[nodiscard]] int32_t count() const { return count_; }
	[[nodiscard]] int32_t key(int32_t slot) const { return keys_[slot]; }

	/// @brief Follow what the source plays now, if it changed since the last look: a lane whose nodes changed (newly
	///        automated, recorded, edited, republished) keeps its cursor, which meets the new nodes at the next one it
	///        reaches, as a manager's does (an edit that moves the cursor at once says so by command); one that lost
	///        its nodes, and any other lane, takes its base.
	void follow(const Position& at) {
		if (!source_.bound() || source_.generation() == generation_) {
			return;
		}
		generation_ = source_.generation();
		for (int32_t s = 0; s < count_; s++) {
			const project::LaneView lane = source_.lane(keys_[s]);
			const bool was_automated = lane_size_[s] != 0;
			const bool changed = lane.nodes.data() != lane_data_[s] || lane.size() != lane_size_[s];
			if (lane.empty()) {
				lane_data_[s] = nullptr;
				lane_size_[s] = 0;
				states_[s].value = source_.base(keys_[s]);
				if (was_automated) {
					states_[s].stop_interpolating();
				}
			}
			else if (changed) {
				lane_data_[s] = lane.nodes.data();
				lane_size_[s] = lane.size();
			}
		}
	}

	[[nodiscard]] int32_t value(int32_t slot) const { return states_[slot].value; }
	[[nodiscard]] bool automated(int32_t slot) const { return lane_size_[slot] != 0; }
	[[nodiscard]] lane_play::PlayState& state(int32_t slot) { return states_[slot]; }
	[[nodiscard]] const lane_play::PlayState& state(int32_t slot) const { return states_[slot]; }
	[[nodiscard]] bool float_interpolation(int32_t slot) const { return float_[slot]; }
	/// @brief Whether slot @p slot's cursor has been stepped at a node (or taken) since a bind derived it: a seek after
	///        a switch and a manager's grab differ until then.
	[[nodiscard]] bool synced(int32_t slot) const { return synced_[slot]; }
	void set_synced(int32_t slot) { synced_[slot] = true; }
	/// @brief Take each slot's cursor from @p other's slot of the same key, where it has one.
	/// @return How many slots took another value than they held.
	int32_t keep_from(const PlayedSet& other) {
		int32_t changed = 0;
		for (int32_t s = 0; s < count_; s++) {
			const int32_t o = other.slot_of(keys_[s]);
			if (o >= 0) {
				changed += states_[s].value != other.states_[o].value ? 1 : 0;
				states_[s] = other.states_[o];
				synced_[s] = true;
			}
		}
		return changed;
	}
	/// @brief The slot lane @p key plays in, or -1.
	[[nodiscard]] int32_t slot_of(int32_t key) const {
		if (key >= 0 && key < count_ && keys_[key] == key) {
			return key; // a param set's slots are its params
		}
		for (int32_t s = 0; s < count_; s++) {
			if (keys_[s] == key) {
				return s;
			}
		}
		return -1;
	}

private:
	void derive(int32_t s, const Position& at) {
		const project::LaneView lane = source_.lane(keys_[s]);
		lane_data_[s] = lane.empty() ? nullptr : lane.nodes.data();
		lane_size_[s] = lane.size();
		synced_[s] = lane.empty();
		if (lane.empty()) {
			states_[s] = lane_play::PlayState{.value = source_.base(keys_[s])};
			return;
		}
		(void)lane_play::seek(lane, states_[s], context(s, at));
	}
	[[nodiscard]] lane_play::Context context(int32_t s, const Position& at) const;

	PublishedSource source_;
	uint32_t generation_{};
	int32_t count_{};
	std::array<int32_t, N> keys_{};
	std::array<lane_play::PlayState, N> states_{};
	std::array<const project::ParamNode*, N> lane_data_{};
	std::array<int32_t, N> lane_size_{};
	std::array<bool, N> float_{};
	std::array<bool, N> synced_{};
};

/// @brief The kernel's context for slot @p s at @p at.
lane_play::Context play_context(const Position& at, bool float_interpolation);

template <std::size_t N>
lane_play::Context PlayedSet<N>::context(int32_t s, const Position& at) const {
	return play_context(at, float_[s]);
}

} // namespace deluge::players
