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

#include "effects/slot_state.h"
#include "plugin/clap/hosted.h"
#include "plugin/events.h"
#include "plugin/instrument.h"

#include <clap/host.h>
#include <clap/plugin.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string_view>

/// @file
/// @brief A chain of runtime-selectable CLAP effects by stable slot id, run in order in place: a float layer's
/// post-sum chain, and the host's track, return and master chains to come.
namespace deluge::effects {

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
	/// @details An unknown kind is an empty slot whose state is kept, not a failure. A kept slot's new params reach it
	/// on its next block ahead of the owner's events for that block, so an owner that hands every value wins. A slot
	/// starts processing on its first block (the audio tier), as CLAP requires.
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
	/// @return The most active of its slots' statuses: Tail while any slot rings and none plays on; Sleep when it has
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
	/// @return Whether it differs from the chain it was built from (or had none): what an owner crossfades from on the
	/// block it takes it. Computed at build, so the audio tier compares no states.
	[[nodiscard]] bool changed() const { return changed_; }

private:
	struct Slot;
	struct Scratch;
	struct Entry {
		Slot* slot = nullptr; ///< Null: an empty slot.
		bool owned = false;   ///< False once a newer chain has taken it.
	};
	friend plugin::Status crossfade(SlotChain* from, SlotChain* to, std::span<float> left, std::span<float> right,
	                                const plugin::Transport& transport, std::span<const SlotEvents> events);

	SlotChain();
	/// Runs the slots at positions [@p begin, @p end) over the block; with @p skip, every slot @p skip also holds is
	/// passed over. A slot that slept last block is passed over while its input is silent (its events still land).
	plugin::Status run(std::span<float> left, std::span<float> right, const plugin::Transport& transport,
	                   std::span<const SlotEvents> events, const SlotChain* skip, std::size_t begin = 0,
	                   std::size_t end = kMaxSlots);
	[[nodiscard]] bool holds(const Slot* slot) const;
	void release();

	std::array<Entry, kMaxSlots> entries_{};
	std::unique_ptr<Scratch> scratch_;
	ChainState state_;
	bool changed_ = true;
};

/// @brief Crossfades one block from @p from's output to @p to's, both fed the same input: what the owner runs on the
/// block it swaps chains. Null is no chain (the input itself), so a first slot fades in and a last one out.
/// @details Equal gain over the block (the two outputs come from one input, so they are correlated): the new chain
/// alone at the block's last sample. The slots both chains hold at their head, in the same order, run once and feed
/// both; a slot @p to took from @p from anywhere else runs once, in @p to. @p events are @p to's.
/// @return @p to's status (Sleep without one).
plugin::Status crossfade(SlotChain* from, SlotChain* to, std::span<float> left, std::span<float> right,
                         const plugin::Transport& transport, std::span<const SlotEvents> events = {});

} // namespace deluge::effects
