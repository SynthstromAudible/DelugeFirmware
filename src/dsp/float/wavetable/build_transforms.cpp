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

#include "dsp/float/wavetable/build_transforms.h"

#include "dsp/float/fft/real_fft.h"
#include "dsp/float/fft/twiddles.h"
#include "dsp/float/osc/saw_bands.h"
#include "dsp/float/wavetable/table.h"
#include "dsp/float/wavetable/table_builder.h"

#include <array>
#include <bit>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace deluge::dsp::fp::wavetable {

namespace {

/// The arena a Scope serves (none outside one).
BuildTransforms*& current() {
	static BuildTransforms* arena = nullptr;
	return arena;
}

const fft::RealFft* scoped(int32_t magnitude) {
	BuildTransforms* arena = current();
	return arena != nullptr ? arena->get(magnitude) : nullptr;
}

[[nodiscard]] constexpr std::size_t rounded(std::size_t bytes) {
	return (bytes + 7) & ~std::size_t{7};
}

} // namespace

std::size_t BuildTransforms::storage_bytes(Source source, Kind /*kind*/) {
	std::array<bool, fft::kMaxMagnitude + 1> wanted{};
	const auto n = static_cast<uint32_t>(source.cycle_size);
	if (std::has_single_bit(n)) {
		// An 8-sample cycle (the builder's smallest) is analysed as two periods: 16 points.
		const int32_t m = std::countr_zero(n == 8U ? 2 * n : n);
		if (m >= fft::kMinMagnitude && m <= fft::kMaxMagnitude) {
			wanted[m] = true;
		}
	}
	for (std::size_t b = 0; b < kSawBands; ++b) {
		wanted[band_bits(b)] = true;
	}
	std::size_t bytes = 0;
	for (int32_t m = fft::kMinMagnitude; m <= fft::kMaxMagnitude; ++m) {
		bytes += wanted[m] ? rounded(fft::storage_bytes(m)) : 0;
	}
	return bytes;
}

BuildTransforms::BuildTransforms(std::span<std::byte> storage) : storage_{storage} {
}

const fft::RealFft* BuildTransforms::get(int32_t magnitude) {
	if (magnitude < fft::kMinMagnitude || magnitude > fft::kMaxMagnitude) {
		return nullptr;
	}
	std::optional<fft::RealFft>& slot = ffts_[magnitude];
	if (!slot) {
		const std::size_t bytes = rounded(fft::storage_bytes(magnitude));
		if (used_ + bytes > storage_.size()) {
			return nullptr;
		}
		fft::Layout layout = fft::lay_out(storage_.subspan(used_, bytes), magnitude);
		used_ += bytes;
		fft::factor(layout.twiddles);
		fft::generate_stage_twiddles(layout.twiddles);
		fft::generate_super_twiddles(layout.twiddles);
		slot.emplace(layout.twiddles, layout.scratch);
	}
	return &*slot;
}

BuildTransforms::Scope::Scope(BuildTransforms& arena) {
	assert(current() == nullptr);
	current() = &arena;
}

BuildTransforms::Scope::~Scope() {
	current() = nullptr;
}

bool BuildTransforms::Scope::active() {
	return current() != nullptr;
}

TransformFor BuildTransforms::Scope::function() {
	return scoped;
}

} // namespace deluge::dsp::fp::wavetable
