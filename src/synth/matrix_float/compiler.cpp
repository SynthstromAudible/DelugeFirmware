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
#include "synth/matrix_float/compiler.h"
#include "synth/matrix_float/descriptors.h"
#include "synth/matrix_float/program.h"

#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>

namespace deluge::synth::matrix_float {

namespace {

/// What compile knows of a layer's cables while it checks and places them.
struct Layer {
	std::span<const Cable> cables;
	std::span<const Destination> dests;
	std::array<int, kDepthSlots> slot_cable{}; ///< The cable on each slot, or −1.

	/// The destination @p id is, or −1.
	[[nodiscard]] int dest_index(uint16_t id) const {
		for (std::size_t d = 0; d < dests.size(); ++d) {
			if (dests[d].id == id) {
				return static_cast<int>(d);
			}
		}
		return -1;
	}
	/// The destination a param cable reaches, or the one the cable whose depth a depth cable targets reaches: its
	/// index, or the error that makes it none.
	[[nodiscard]] std::pair<int, CompileError> reached(const Cable& cable) const {
		if (!cable.to_depth) {
			const int d = dest_index(cable.target);
			return {d, d < 0 ? CompileError::UnknownTarget : CompileError::None};
		}
		if (cable.target >= kDepthSlots || slot_cable[cable.target] < 0) {
			return {-1, CompileError::UnknownTarget};
		}
		const Cable& controlled = cables[slot_cable[cable.target]];
		if (controlled.to_depth) {
			return {-1, CompileError::DepthOnDepth};
		}
		const int d = dest_index(controlled.target);
		return {d, d < 0 ? CompileError::UnknownTarget : CompileError::None};
	}
};

/// Each cable's slot in range and its own.
CompileError check_slots(Layer& layer) {
	layer.slot_cable.fill(-1);
	for (std::size_t c = 0; c < layer.cables.size(); ++c) {
		const uint8_t slot = layer.cables[c].slot;
		if (slot >= kDepthSlots) {
			return CompileError::SlotRange;
		}
		if (layer.slot_cable[slot] >= 0) {
			return CompileError::SlotTwice;
		}
		layer.slot_cable[slot] = static_cast<int>(c);
	}
	return CompileError::None;
}

/// Each cable reaching a destination, a layer destination by a layer source alone.
CompileError check_targets(const Layer& layer, const ModulatorScopes& scopes) {
	for (const Cable& cable : layer.cables) {
		const auto [d, error] = layer.reached(cable);
		if (error != CompileError::None) {
			return error;
		}
		if (layer.dests[d].scope == ModScope::Layer && is_part_source(cable.source, scopes)) {
			return CompileError::PartSourceOnLayer;
		}
	}
	return CompileError::None;
}

/// @p cable into @p pass at @p at, reaching @p target.
void put(Program::Pass& pass, std::size_t at, const Cable& cable, uint8_t target) {
	pass.source[at] = std::to_underlying(cable.source);
	pass.slot[at] = cable.slot;
	pass.target[at] = target;
	pass.polarity[at] = cable.polarity;
	pass.invert[at] = cable.invert;
	pass.bipolar[at] = native_bipolar(cable.source);
	pass.bipolar_shaped[at] =
	    cable.polarity == Polarity::Bipolar || (cable.polarity == Polarity::AsIs && native_bipolar(cable.source));
	pass.exponent[at] = curve_exponent(cable.curve);
}

/// Depth cables first, each in its controlled cable's scope; then param cables by destination.
void place(const Layer& layer, Program& out) {
	for (const Cable& cable : layer.cables) {
		if (cable.to_depth) {
			const int d = layer.reached(cable).first;
			Program::Pass& pass = out.pass[std::to_underlying(layer.dests[d].scope)];
			put(pass, pass.num_depth++, cable, static_cast<uint8_t>(cable.target));
		}
	}
	for (std::size_t d = 0; d < layer.dests.size(); ++d) {
		Program::Pass& pass = out.pass[std::to_underlying(layer.dests[d].scope)];
		for (const Cable& cable : layer.cables) {
			if (!cable.to_depth && layer.dest_index(cable.target) == static_cast<int>(d)) {
				put(pass, pass.num_depth + pass.num_param++, cable, static_cast<uint8_t>(d));
				if (!out.cabled[d]) {
					pass.cabled[pass.num_cabled++] = static_cast<uint8_t>(d);
				}
				out.cabled[d] = true;
			}
		}
	}
	for (const Cable& cable : layer.cables) {
		out.sources_read |= 1U << static_cast<uint32_t>(cable.source);
	}
}

/// The PART pass's cable a per-note ENV 1 brings plainly onto the pool's gain, if it is the only ENV 1 cable there;
/// and the envelopes every other cable onto that gain brings.
void mark_pooled(const ModulatorScopes& scopes, Program& out) {
	const Program::Pass& pass = out.pass[std::to_underlying(ModScope::Part)];
	int candidate = -1;
	int env1_cables = 0;
	for (std::size_t c = pass.num_depth; c < pass.num_depth + pass.num_param; ++c) {
		const auto s = static_cast<Source>(pass.source[c]);
		if (!out.dests[pass.target[c]].pool_gain || s != Source::Env1) {
			continue;
		}
		++env1_cables;
		const bool plain = pass.polarity[c] != Polarity::Bipolar && !pass.invert[c] && pass.exponent[c] == 1.f;
		if (plain && scopes.envs[0] == ModScope::Part) {
			candidate = static_cast<int>(c);
		}
	}
	if (env1_cables == 1 && candidate >= 0) {
		// The pool's gain multiplies its cables: the evaluator leaves this one out by a factor of 1
		assert(out.dests[pass.target[static_cast<std::size_t>(candidate)]].space.kind == ModSpace::Scale);
		out.pooled = static_cast<int8_t>(candidate);
		out.pooled_slot = pass.slot[static_cast<std::size_t>(candidate)];
		int env1_reads = 0;
		bool slot_reached = false;
		for (const Program::Pass& p : out.pass) {
			for (std::size_t c = 0; c < p.num_depth + p.num_param; ++c) {
				env1_reads += static_cast<Source>(p.source[c]) == Source::Env1 ? 1 : 0;
				slot_reached = slot_reached || (c < p.num_depth && p.target[c] == out.pooled_slot);
			}
		}
		out.pooled_alone = env1_reads == 1 && !slot_reached;
	}
	for (const Program::Pass& p : out.pass) {
		for (std::size_t c = p.num_depth; c < p.num_depth + p.num_param; ++c) {
			const auto s = std::to_underlying(static_cast<Source>(p.source[c]));
			const bool pooled = &p == &pass && static_cast<int>(c) == out.pooled;
			if (out.dests[p.target[c]].pool_gain && !pooled && s >= std::to_underlying(Source::Env1)
			    && s <= std::to_underlying(Source::Env4)) {
				out.gain_envs |= static_cast<uint8_t>(1U << (s - std::to_underlying(Source::Env1)));
			}
		}
	}
}

} // namespace

bool is_part_source(Source source, const ModulatorScopes& scopes) {
	const auto s = std::to_underlying(source);
	if (s >= std::to_underlying(Source::Lfo1) && s <= std::to_underlying(Source::Lfo4)) {
		return scopes.lfos[s - std::to_underlying(Source::Lfo1)] == ModScope::Part;
	}
	if (s >= std::to_underlying(Source::Env1) && s <= std::to_underlying(Source::Env4)) {
		return scopes.envs[s - std::to_underlying(Source::Env1)] == ModScope::Part;
	}
	return part_source(source);
}

CompileError compile(std::span<const Cable> cables, std::span<const Destination> dests, const ModulatorScopes& scopes,
                     Program& out) {
	out = Program{};
	if (cables.size() > kMaxCables || dests.size() > kMaxDestinations) {
		return CompileError::TooMany;
	}
	Layer layer{.cables = cables, .dests = dests};
	CompileError error = check_slots(layer);
	if (error == CompileError::None) {
		error = check_targets(layer, scopes);
	}
	if (error != CompileError::None) {
		return error;
	}
	out.num_dests = static_cast<uint8_t>(dests.size());
	for (std::size_t d = 0; d < dests.size(); ++d) {
		out.dests[d] = dests[d];
		out.span[d] = dests[d].space.span();
	}
	place(layer, out);
	mark_pooled(scopes, out);
	return CompileError::None;
}

} // namespace deluge::synth::matrix_float
