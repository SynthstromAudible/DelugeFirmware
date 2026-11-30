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

#include <argon.hpp>
#include <array>
#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>

/// @file
/// @brief What an oscillator core is: a wave written as a pure function of its phase and three params.
///
/// A core only describes its wave. It never sees a warp, a block, a voice or a buffer: the driver (driver.h) hands it
/// lanes of phases and params and does everything else, the band limiting included. So a core works under every warp,
/// and a new core needs no change anywhere but its row (rows.h).
///
/// Everything inside the oscillators is float, a full-scale wave peaking at ±1. Phases are UQ32: one cycle is 2^32.
namespace deluge::dsp::fixed::analog {

/// The longest block the oscillators render
inline constexpr size_t kMaxBlock = 128;

/// Four consecutive samples of what a core reads
struct Lanes {
	Argon<uint32_t> phase; ///< The phase the wave is read at (after any warp), UQ32
	Argon<float> timbre;   ///< The three params, each ramped across the block, about ±1
	Argon<float> colour;
	Argon<float> shape;
};

/// One block's params, each as where it starts and where it ends: the driver ramps them linearly across the block
struct BlockParams {
	struct Ramp {
		float start;
		float end;

		/// Whether it's 0 all block (either zero, + or −). Tested as bits in the core registers: a float compare has to
		/// wait for the VFP's flags (vmrs), which holds the A9 up, and these are asked several times a block
		[[nodiscard]] bool is_zero() const {
			return ((std::bit_cast<uint32_t>(start) | std::bit_cast<uint32_t>(end)) << 1) == 0;
		}
	};
	Ramp timbre;
	Ramp colour;
	Ramp shape;
};

/// A point in a cycle where a core's wave isn't smooth, for the band limiting
struct Edge {
	enum class Kind : uint8_t {
		JUMP,   ///< The value jumps (a saw's drop): corrected with a polyBLEP
		CORNER, ///< The slope jumps (a triangle's peak): corrected with a polyBLAMP
	};
	uint32_t phase; ///< Where, UQ32. The wave's value at exactly this phase is the value after the edge
	Kind kind;
};

/// A core's edges in one cycle. Only where they are: the driver finds each edge's size by evaluating the core on
/// either side of it, so the band limiting always agrees with evaluate()
struct EdgeList {
	static constexpr size_t kMax = 4;
	std::array<Edge, kMax> edges; ///< Only the first `count` are set: not zeroed, as it's made every block
	size_t count = 0;

	constexpr void add(Edge edge) { edges[count++] = edge; }
	[[nodiscard]] constexpr const Edge* begin() const { return edges.data(); }
	[[nodiscard]] constexpr const Edge* end() const { return edges.data() + count; }
};

/// An oscillator core:
///  - `Coeffs`: what the core works out once per block from the block's params (its start values)
///  - `coeffs(params)`: works that out
///  - `evaluate(coeffs, lanes)`: four samples of the wave. Branch-free NEON: no per-sample branches
///  - `edges(coeffs)`: where in a cycle the wave jumps or bends, at the block's params
template <class C>
concept OscillatorCore = requires(const typename C::Coeffs& coeffs, const Lanes& lanes, const BlockParams& params) {
	typename C::Coeffs;
	{ C::coeffs(params) } -> std::same_as<typename C::Coeffs>;
	{ C::evaluate(coeffs, lanes) } -> std::same_as<Argon<float>>;
	{ C::edges(coeffs) } -> std::same_as<EdgeList>;
};

/// Whether core @p C is smooth: it says so with `static constexpr bool kSmooth = true` (a sine). A smooth core has no
/// edges whatever its params, so the driver skips its band limiting altogether, at compile time, and can render it
/// with phase effects as cheaply as on a ramp
template <class C>
inline constexpr bool kSmoothCore = requires { requires C::kSmooth; };

/// A phase in [0, 1), from UQ32, for a core's arithmetic
[[gnu::always_inline]] inline Argon<float> unit_phase(Argon<uint32_t> phase) {
	return phase.ConvertTo<float, 32>();
}

/// @p value in every lane, broadcast right here rather than wherever the compiler likes. For loops short of
/// registers: GCC hoists any vector that doesn't change out of a loop, and where the loop needs more than NEON's 16
/// (the fused FM pass, part.cpp) it then spills them to the stack and reloads each with two loads every pass. This
/// keeps @p value in a core register (a float as its bits, so it's never moved over from a VFP register, which stalls
/// the A9) and makes it a vdup in the loop: one instruction, no vector register held
template <class T>
requires(sizeof(T) == 4)
[[gnu::always_inline]] inline Argon<T> splat_here(T value) {
#if defined(__arm__)
	uint32x4_t lanes;
	asm volatile("vdup.32 %q0, %1" : "=w"(lanes) : "r"(std::bit_cast<uint32_t>(value))); // volatile: stays here
	return Argon<uint32_t>{lanes}.As<T>();
#else // (a host build: the compiler's own choice)
	return Argon<T>{value};
#endif
}

/// The 4 floats at @p four (16-byte aligned), loaded right here, as splat_here(): one load in the loop, rather than a
/// vector register held all through it or a stack spill
[[gnu::always_inline]] inline Argon<float> load_here(const float* four) {
#if defined(__arm__)
	float32x4_t lanes;
	asm volatile("vld1.32 {%e0-%f0}, [%1:128]"
	             : "=w"(lanes)
	             : "r"(four), "m"(*reinterpret_cast<const float(*)[4]>(four)));
	return lanes;
#else
	return Argon<float>::Load(four);
#endif
}

} // namespace deluge::dsp::fixed::analog
