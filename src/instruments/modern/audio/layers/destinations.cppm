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

module;

#include "plugin/types/float_param.h"
#include "plugin/types/mod_space.h"
#include "plugin/types/param.h"

/// @file
/// @brief A layer's mod-matrix destinations (its row's params and its own, its slots' params) and the two programs its
/// cables compile to.
export module deluge.instruments.modern.audio.layers:destinations;

import std.compat;
import deluge.instruments.modern.state;
import deluge.instruments.modern.audio.matrix;
import :params;

namespace deluge::instruments::modern::audio::layers {

namespace matrix = instruments::modern::audio::matrix;
namespace state = instruments::modern::state;

} // namespace deluge::instruments::modern::audio::layers

export namespace deluge::instruments::modern::audio::layers {

/// @brief A layer's mod-matrix destinations for row @p R: the row's modulatable params (row_count of them), then
/// level, pan, the four LFO rates (each the scope of its LFO in @p lfos), the parts' gain, and the envelopes' params
/// (row_count + 7 + 5·envelope + stage, each the scope of its envelope in @p envelopes).
static_assert(state::kMaxRowParams + 7 + 20 <= matrix::kMaxDestinations, "a row's params and the layer's own fit");

template <class R>
struct LayerDestinations {
	std::array<matrix::Destination, matrix::kMaxDestinations> dests{};
	std::size_t count = 0;
	std::size_t row_count = 0;
	[[nodiscard]] constexpr std::span<const matrix::Destination> view() const { return {dests.data(), count}; }

	LayerDestinations(const std::array<matrix::LfoSettings, 4>& lfos,
	                  const std::array<matrix::EnvSettings, 4>& envelopes) {
		const auto add = [&](const plugin::FloatParam& p, plugin::ModScope scope) {
			dests[count++] = {.id = static_cast<uint16_t>(p.id.value),
			                  .space = {.kind = p.space, .min = p.min, .max = p.max},
			                  .scope = scope};
		};
		for (const plugin::FloatParam& p : R::params()) {
			add(p, p.scope);
		}
		row_count = count; // NOLINT(cppcoreguidelines-prefer-member-initializer): the row's params counted
		add(kLayerParams[0], plugin::ModScope::Part);
		add(kLayerParams[1], plugin::ModScope::Part);
		for (std::size_t k = 0; k < 4; ++k) {
			add(kLayerParams[22 + k], lfos[k].scope);
		}
		add(kLayerParams[26], plugin::ModScope::Part);
		dests[count - 1].pool_gain = true;
		for (std::size_t k = 0; k < 20; ++k) {
			add(kLayerParams[27 + k], envelopes[k / 5].scope);
		}
	}
};

/// @brief The scopes of @p layer's LFOs and envelopes.
template <class Layer>
[[nodiscard]] matrix::ModulatorScopes scopes_of(const Layer& layer) {
	matrix::ModulatorScopes out;
	for (std::size_t k = 0; k < 4; ++k) {
		out.lfos[k] = layer.lfos[k].scope;
		out.envs[k] = layer.envelopes[k].scope;
	}
	return out;
}

/// @brief The most slot params a layer's slot program reaches (and publishes): the slot chain's own cap, apart from
/// the row's (kMaxDestinations), so a wide row does not widen every slot table.
inline constexpr std::size_t kMaxSlotDestinations = 64;
static_assert(kMaxSlotDestinations <= matrix::kMaxDestinations, "a slot program is a program");

/// @brief A layer's slot params as mod-matrix destinations, every one layer-scope: slot by slot, each kind's params
/// at their slot ids, at most kMaxSlotDestinations.
struct SlotDestinations {
	std::array<matrix::Destination, kMaxSlotDestinations> dests{};
	std::size_t count = 0;
	[[nodiscard]] constexpr std::span<const matrix::Destination> view() const { return {dests.data(), count}; }

	constexpr explicit SlotDestinations(std::span<const SlotParams> chain) {
		for (const SlotParams& slot : chain) {
			for (std::size_t i = 0; i < slot.params.size() && count < dests.size(); ++i) {
				const plugin::FloatParam& p = slot.params[i];
				if (const std::optional<uint32_t> index = slot_index(p, i)) {
					dests[count++] = {.id = static_cast<uint16_t>(slot_param_id(slot.slot, *index)),
					                  .space = {.kind = p.space, .min = p.min, .max = p.max},
					                  .scope = plugin::ModScope::Layer};
				}
			}
		}
	}
};

/// @brief @p layer's cables split by what they reach: a cable onto a slot param, and a depth cable onto such a
/// cable's slot, are the slot program's; the rest are the part program's.
template <class Layer>
struct SplitCables {
	std::array<matrix::Cable, matrix::kMaxCables> part{};
	std::size_t part_count = 0;
	std::array<matrix::Cable, matrix::kMaxCables> slot{};
	std::size_t slot_count = 0;

	explicit SplitCables(const Layer& layer) {
		std::array<bool, matrix::kDepthSlots> slot_owned{};
		for (std::size_t c = 0; c < layer.cable_count; ++c) {
			const matrix::Cable& cable = layer.cables[c];
			if (!cable.to_depth && slot_param(cable.target) && cable.slot < slot_owned.size()) {
				slot_owned[cable.slot] = true;
			}
		}
		for (std::size_t c = 0; c < layer.cable_count; ++c) {
			const matrix::Cable& cable = layer.cables[c];
			const bool to_slot = cable.to_depth ? (cable.target < slot_owned.size() && slot_owned[cable.target])
			                                    : slot_param(cable.target);
			if (to_slot) {
				slot[slot_count++] = cable;
			}
			else {
				part[part_count++] = cable;
			}
		}
	}
};

/// @brief Compiles @p layer's cables for row @p R into @p out: every cable but those SplitCables gives the slot
/// program.
template <class R, class Layer>
[[nodiscard]] matrix::CompileError compile_layer(const Layer& layer, matrix::Program& out) {
	const LayerDestinations<R> d{layer.lfos, layer.envelopes};
	const SplitCables<Layer> split{layer};
	return matrix::compile({split.part.data(), split.part_count}, d.view(), scopes_of(layer), out);
}

/// @brief Compiles the cables onto @p layer's slot params (and the depth cables onto theirs) over its slots @p chain
/// into @p out: a second program, evaluated in the layer pass.
template <class Layer>
// Out of line: its destinations stay off the frames of the codec and the state checks, which hold a program of their
// own.
[[nodiscard]] [[gnu::noinline]] matrix::CompileError
compile_slots(const Layer& layer, std::span<const SlotParams> chain, matrix::Program& out) {
	const SlotDestinations d{chain};
	const SplitCables<Layer> split{layer};
	// One depth slot, one cable, as within one program: the split must not let a part cable and a slot cable share one
	for (std::size_t s = 0; s < split.slot_count; ++s) {
		for (std::size_t p = 0; p < split.part_count; ++p) {
			if (split.slot[s].slot == split.part[p].slot) {
				out = {};
				return matrix::CompileError::SlotTwice;
			}
		}
	}
	return matrix::compile({split.slot.data(), split.slot_count}, d.view(), scopes_of(layer), out);
}

/// @brief Compiles the cables onto @p layer's own slots' params into @p out.
template <class Layer>
[[nodiscard]] matrix::CompileError compile_slots(const Layer& layer, matrix::Program& out) {
	const LayerSlots slots{layer.slots};
	return compile_slots(layer, slots.view(), out);
}

} // namespace deluge::instruments::modern::audio::layers
