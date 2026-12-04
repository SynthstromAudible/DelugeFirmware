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

#include "plugin/clap/hosted.h"
#include "plugin/events.h"
#include "plugin/instrument.h"
#include "serialization/value.h"

#include <clap/host.h>
#include <clap/plugin.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

/// @file
/// @brief A chain of runtime-selectable CLAP effects by stable slot id, run in order in place: a float layer's
/// post-sum chain, and the host's track, return and master chains to come.
namespace deluge::effects {

/// @brief The most slots a chain holds.
inline constexpr std::size_t kMaxSlots = 8;
/// @brief A slot's id: stable across reorders, never reused within a chain's life.
using SlotId = uint8_t;

/// @brief One slot as a state holds it: its id, its kind's CLAP id (empty: an empty slot) and the effect's state.
struct SlotState {
	SlotId id = 0;
	std::string kind; ///< e.g. "deluge.fx.svf"; owned, so a kind read from a file and not known here is kept.
	serialization::Value state = serialization::Value::makeMap(); ///< The effect's own (deluge.state-tree); may nest.
	bool operator==(const SlotState&) const = default;
};

/// @brief A chain's state: its slots in processing order.
struct ChainState {
	std::array<SlotState, kMaxSlots> slots{}; ///< The first count, in processing order.
	uint8_t count = 0;
	SlotId next_id = 1; ///< The id the next new slot takes.
	bool operator==(const ChainState&) const = default;
};

/// @brief Makes a kind's plugin for @p host (the kind list's factory, or a spec's); null for a kind it does not know.
using KindFactory = const clap_plugin_t* (*)(const clap_host_t* host, std::string_view kind);

/// @brief One slot's param events for a block.
struct SlotEvents {
	SlotId slot = 0;
	std::span<const plugin::Event> events;
};

/// @brief Up to kMaxSlots CLAP effects, built from a ChainState on the interaction tier and run on the audio tier.
/// @details A slot's instance lives on the heap, so a rebuilt chain can take it over while the chain it came from
/// still plays (that chain then no longer owns it, as a float generation hands a pool on).
class SlotChain {
public:
	/// @brief Builds @p next on the interaction tier, keeping from @p previous every slot whose id and kind match (its
	/// instance, memory and state; it takes the new state's params, as events on its next block).
	/// @details An unknown kind is an empty slot whose state is kept, not a failure.
	/// @return nullopt, @p previous unchanged, when a slot cannot be created, take its state or be activated.
	[[nodiscard]] static std::optional<SlotChain> build(const ChainState& next, SlotChain* previous,
	                                                    KindFactory factory, const clap_host_t* host,
	                                                    plugin::Activate activate);

	SlotChain(const SlotChain&) = delete;
	SlotChain& operator=(const SlotChain&) = delete;
	SlotChain(SlotChain&& other) noexcept;
	SlotChain& operator=(SlotChain&& other) noexcept;
	/// @brief Destroys the instances it owns (interaction tier).
	~SlotChain();

	/// @brief One block in place (audio tier): each slot in order, with its pending params and its @p events.
	/// @return The most active of its slots' statuses: TAIL while any slot rings and none plays on; SLEEP when it has
	/// none.
	plugin::Status process(std::span<float> left, std::span<float> right, const plugin::Transport& transport,
	                       std::span<const SlotEvents> events);

	/// @brief Gives the instances this chain took from @p previous back to it, for a chain the audio tier never took
	/// (interaction tier).
	void unwind(SlotChain* previous);

	/// @return The slot with @p id, or null (no such slot, or an empty one).
	[[nodiscard]] plugin::clap::Hosted* slot(SlotId id);
	/// @return Its slots' cycles a sample.
	[[nodiscard]] uint32_t cost_per_sample() const;
	/// @return The state it was built from.
	[[nodiscard]] const ChainState& state() const { return state_; }

private:
	struct Slot;
	struct Scratch;
	struct Entry {
		Slot* slot = nullptr; ///< Null: an empty slot.
		bool owned = false;   ///< False once a newer chain has taken it.
	};
	friend void crossfade(SlotChain& from, SlotChain& to, std::span<float> left, std::span<float> right,
	                      const plugin::Transport& transport);

	SlotChain();
	/// Runs the slots over the block; with @p skip, every slot @p skip also holds is passed over.
	plugin::Status run(std::span<float> left, std::span<float> right, const plugin::Transport& transport,
	                   std::span<const SlotEvents> events, const SlotChain* skip);
	[[nodiscard]] bool holds(const Slot* slot) const;
	void release();

	std::array<Entry, kMaxSlots> entries_{};
	std::unique_ptr<Scratch> scratch_;
	ChainState state_;
};

/// @brief Crossfades one block from @p from's output to @p to's, both fed the same input: what the owner runs on the
/// block it swaps chains. Equal-power over the block. A slot @p to took from @p from runs once, in @p to.
void crossfade(SlotChain& from, SlotChain& to, std::span<float> left, std::span<float> right,
               const plugin::Transport& transport);

} // namespace deluge::effects
