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
/// @brief The transforms one table build asks for, laid out on first request in storage the caller owns.

#include "dsp/float/fft/real_fft.h"
#include "dsp/float/fft/twiddles.h"
#include "dsp/float/wavetable/table.h"
#include "dsp/float/wavetable/table_builder.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace deluge::dsp::fp::wavetable {

/// @brief A bump arena of transforms for one build: each magnitude's tables and scratch laid out in the caller's
/// storage on its first request. Not movable (the builder holds pointers into it).
class BuildTransforms {
public:
	/// @brief The storage a build of @p source and @p kind needs: fft::storage_bytes(m), each rounded up to 8, over
	/// the magnitudes TableBuilder requests: the cycle's analysis transform when the cycle is a power of two (an
	/// 8-sample cycle analysed as 16: magnitude 4), and every band's synthesis transform (band_bits(b), b = 0 … 10).
	/// The frame map transforms nothing, so @p kind adds none.
	[[nodiscard]] static std::size_t storage_bytes(Source source, Kind kind);

	/// @param storage At least storage_bytes() for the build, 8-byte aligned; it outlives the arena.
	explicit BuildTransforms(std::span<std::byte> storage);
	~BuildTransforms() = default;
	BuildTransforms(const BuildTransforms&) = delete;
	BuildTransforms& operator=(const BuildTransforms&) = delete;
	BuildTransforms(BuildTransforms&&) = delete;
	BuildTransforms& operator=(BuildTransforms&&) = delete;

	/// @brief The transform of 2^@p magnitude points, laid out on first request; null outside fft::kMinMagnitude …
	/// fft::kMaxMagnitude or when the storage is exhausted.
	[[nodiscard]] const fft::RealFft* get(int32_t magnitude);

	/// @brief Makes @p arena the one function() serves, while it lives: TransformFor is a bare function pointer, and
	/// the loader builds one table at a time, off the audio tier.
	class Scope {
	public:
		explicit Scope(BuildTransforms& arena);
		~Scope();
		Scope(const Scope&) = delete;
		Scope& operator=(const Scope&) = delete;
		Scope(Scope&&) = delete;
		Scope& operator=(Scope&&) = delete;
		/// @brief The TransformFor over the scoped arena.
		[[nodiscard]] static TransformFor function();
		/// @brief Whether a Scope is alive (a build holds the slot): a second build must not start.
		[[nodiscard]] static bool active();
	};

private:
	std::span<std::byte> storage_;
	std::size_t used_ = 0;
	std::array<std::optional<fft::RealFft>, fft::kMaxMagnitude + 1> ffts_{};
};

} // namespace deluge::dsp::fp::wavetable
