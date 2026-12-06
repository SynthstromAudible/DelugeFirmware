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

#include "modulation/patch/compiled_routing.h"
#include "memory/heaps.h"
#include "synth/matrix/compiler.h"
#include <algorithm>
#include <cstddef>
#include <new>

namespace deluge::modulation {

namespace {

constexpr std::size_t align_up(std::size_t offset, std::size_t alignment) {
	return (offset + alignment - 1) / alignment * alignment;
}

/// Where each part of a routing's block starts, and the block's size.
struct Layout {
	std::size_t program{};
	std::array<std::size_t, 2> destinations{};
	std::size_t cables{};
	std::size_t bytes{};
};

Layout layout_of(const synth::RoutingBuild& build, uint8_t num_cables, std::size_t program_bytes) {
	Layout at;
	at.program = align_up(sizeof(CompiledRouting), alignof(synth::matrix::MatrixProgram));
	std::size_t end = at.program + program_bytes;
	for (std::size_t g = 0; g < 2; g++) {
		end = align_up(end, alignof(synth::RoutedDestination));
		at.destinations[g] = end;
		const uint8_t count = build.num_destinations[g];
		end += (count == 0) ? 0 : sizeof(synth::RoutedDestination) * (count + 1);
	}
	end = align_up(end, alignof(synth::RoutedCable));
	at.cables = end;
	at.bytes = end + (sizeof(synth::RoutedCable) * num_cables);
	return at;
}

} // namespace

const CompiledRouting* CompiledRouting::make(const synth::RoutingBuild& build, uint8_t numCables) {
	const std::size_t program_bytes = synth::matrix::program_size(build);
	const Layout at = layout_of(build, numCables, program_bytes);
	constexpr std::size_t alignment = std::max(alignof(CompiledRouting), alignof(synth::matrix::MatrixProgram));
	auto* block = static_cast<std::byte*>(deluge::memory::alloc_fast(at.bytes, alignment));
	if (block == nullptr) {
		return nullptr;
	}
	auto* routing = new (block) CompiledRouting{};
	routing->program_ = synth::matrix::compile_program(build, {block + at.program, program_bytes});
	for (std::size_t g = 0; g < 2; g++) {
		const uint8_t count = build.num_destinations[g];
		if (count != 0) {
			auto* destinations = reinterpret_cast<synth::RoutedDestination*>(block + at.destinations[g]);
			std::copy_n(build.destinations[g].begin(), count + 1, destinations);
			routing->destinations_[g] = destinations;
		}
		routing->sources_patched_[g] = build.sources_patched[g];
	}
	if (numCables != 0) {
		auto* cables = reinterpret_cast<synth::RoutedCable*>(block + at.cables);
		std::copy_n(build.cables.begin(), numCables, cables);
		routing->cables_ = cables;
	}
	routing->num_usable_ = build.num_usable;
	return routing;
}

void CompiledRouting::hold() const {
	holders_.fetch_add(1, std::memory_order_relaxed);
}

void CompiledRouting::let_go() const {
	// acq_rel: every holder's reads happen before the last one frees it
	if (holders_.fetch_sub(1, std::memory_order_acq_rel) == 1) {
		auto* self = const_cast<CompiledRouting*>(this);
		self->~CompiledRouting();
		deluge::memory::dealloc(self);
	}
}

} // namespace deluge::modulation
