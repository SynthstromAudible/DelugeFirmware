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

#include "plugin/types/mod_space.h"
#include "synth/matrix_float/math.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

/// @file
/// @brief The float mod matrix's vocabulary: a destination's space, the sources, and a cable with how it shapes its
/// source.
namespace deluge::synth::matrix_float {

using plugin::ModScope;
using plugin::ModSpace;

inline constexpr std::size_t kMaxCables = 16;  ///< Cables in one layer.
inline constexpr std::size_t kDepthSlots = 16; ///< Depth-slot params in one layer.

/// @brief A destination's range and the space modulation adds in.
struct Space {
	ModSpace kind = ModSpace::LINEAR;
	f32 min = 0.f; ///< The lowest value (> 0 for LOG, >= 0 for LEVEL).
	f32 max = 1.f; ///< The highest value.

	/// @brief @p v into the space.
	[[nodiscard]] f32 to_mod(f32 v) const {
		switch (kind) {
		case ModSpace::LOG:
			return log2(v);
		case ModSpace::LEVEL:
			return root(v);
		case ModSpace::LINEAR:
		case ModSpace::SCALE:
			break;
		}
		return v;
	}
	/// @brief @p m out of the space, clamped to the range.
	[[nodiscard]] f32 to_value(f32 m) const { return to_value_lanes(m); }

	/// @brief @p m out of the space, clamped to the range, in each lane of @p V: what to_value computes, lane by lane.
	template <class V>
	[[nodiscard]] V to_value_lanes(V m) const {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		using dsp::select;
		V v = m;
		if (kind == ModSpace::LOG) {
			v = exp2(m);
		}
		else if (kind == ModSpace::LEVEL) {
			v = select(m > V{0.f}, m * m, V{0.f});
		}
		return clamp_lanes(v, min, max);
	}
	/// @brief The range's width in the space: what a depth of 1 sweeps.
	[[nodiscard]] f32 span() const {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		switch (kind) {
		case ModSpace::LOG:
			return log2(max) - log2(min);
		case ModSpace::LEVEL:
			return root(max) - root(min);
		case ModSpace::SCALE:
			return 1.f; // a factor's depth is its own
		case ModSpace::LINEAR:
			break;
		}
		return max - min;
	}
};

/// @brief What a cable reads.
enum class Source : uint8_t {
	VELOCITY, ///< The note's, 0 to 1.
	NOTE,     ///< (note − 60) / 64, −1 to 1.
	MPE_X,    ///< The note's tuning / 48 semitones, −1 to 1.
	MPE_Y,    ///< Brightness, 0 to 1.
	MPE_Z,    ///< Pressure, 0 to 1.
	RANDOM,   ///< Fixed for the part, −1 to 1.
	UNISON,   ///< The part's place in its voice's spread, −1 to 1 (0 alone).
	MACRO_1,  ///< The layer's macros, 0 to 1.
	MACRO_2,
	MACRO_3,
	MACRO_4,
	LFO_1, ///< The layer's LFOs, −1 to 1.
	LFO_2,
	LFO_3,
	LFO_4,
	ENV_1, ///< The layer's envelopes, 0 to 1.
	ENV_2,
	ENV_3,
	ENV_4,
	LAST_NOTE,        ///< The latest note the layer started, with its tuning: semitones / 127, 0 to 1.
	LOWEST_HELD_NOTE, ///< The layer's lowest held key, with its tuning (the last while none is held): semitones / 127.
	COUNT,
};
inline constexpr std::size_t kSourceCount = std::to_underlying(Source::COUNT);

/// @brief Each source's name in files, in Source order.
inline constexpr std::array<std::string_view, kSourceCount> kSourceNames{
    "velocity", "note", "mpeX", "mpeY", "mpeZ", "random", "unison", "macro1", "macro2",   "macro3",     "macro4",
    "lfo1",     "lfo2", "lfo3", "lfo4", "env1", "env2",   "env3",   "env4",   "lastNote", "lowestNote",
};

/// @brief Whether @p s is bipolar (−1 to 1) as it comes; else unipolar (0 to 1).
[[nodiscard]] constexpr bool native_bipolar(Source s) {
	switch (s) {
	case Source::NOTE:
	case Source::MPE_X:
	case Source::RANDOM:
	case Source::UNISON:
	case Source::LFO_1:
	case Source::LFO_2:
	case Source::LFO_3:
	case Source::LFO_4:
		return true;
	default:
		return false;
	}
}

/// @brief Whether @p s is the note's own: a part source, which a layer destination cannot read. (An LFO or an
/// envelope is one when its scope is PART: see is_part_source.)
[[nodiscard]] constexpr bool part_source(Source s) {
	return std::to_underlying(s) < std::to_underlying(Source::MACRO_1);
}

/// @brief How a cable reads its source.
enum class Polarity : uint8_t {
	AS_IS,    ///< As the source comes.
	BIPOLAR,  ///< A unipolar u as 2u − 1 (a bipolar source as it comes).
	UNIPOLAR, ///< A bipolar b as (b + 1) / 2 (a unipolar source as it comes).
};

/// @brief One routing: @p source, shaped, times its slot's depth, onto a destination or another cable's depth slot.
struct Cable {
	Source source = Source::VELOCITY;
	bool to_depth = false; ///< target is a depth slot (0 to 15), not a param.
	uint16_t target = 0;   ///< The destination param's local id, or the depth slot.
	uint8_t slot = 0;      ///< Its own depth slot, 0 to 15.
	Polarity polarity = Polarity::AS_IS;
	bool invert = false; ///< −x for a bipolar reading, 1 − x for a unipolar one.
	f32 curve = 0.f;     ///< −1 to 1: the shape's exponent is 4^curve (0 straight).
	bool operator==(const Cable&) const = default;
};

/// @brief @p x, a source's value (bipolar when @p bipolar), as @p cable reads it: polarity, then invert, then the
/// curve, sign(x)·|x|^(4^curve).

/// @brief shape() in each lane of @p V: polarity, invert and a square in V; any other curve lane by lane.
template <class V>
[[nodiscard]] inline V shape_lanes(V x, bool bipolar, Polarity polarity, bool invert, f32 exponent) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	using dsp::select;
	if (polarity == Polarity::BIPOLAR && !bipolar) {
		x = (V{2.f} * x) - V{1.f};
		bipolar = true;
	}
	else if (polarity == Polarity::UNIPOLAR && bipolar) {
		x = (x + V{1.f}) * V{0.5f};
		bipolar = false;
	}
	if (invert) {
		x = bipolar ? V{-1.f} * x : V{1.f} - x; // −1 · x is −x, signed zero included
	}
	if (exponent == 1.f) {
		return x;
	}
	if (exponent == 2.f) { // a square, exactly (velocity's default curve)
		const V square = x * x;
		return select(x < V{0.f}, V{-1.f} * square, square);
	}
	V out = x;
	for (std::size_t l = 0; l < dsp::fp::kLanesOf<V>; ++l) {
		const f32 v = dsp::fp::lane_of(x, l);
		dsp::fp::put_lane(out, l, v < 0.f ? -power(-v, exponent) : power(v, exponent));
	}
	return out;
}

[[nodiscard]] inline f32 shape(f32 x, bool bipolar, Polarity polarity, bool invert, f32 exponent) {
	return shape_lanes(x, bipolar, polarity, invert, exponent);
}

/// @brief A curve amount's exponent: 4^@p curve.
[[nodiscard]] inline f32 curve_exponent(f32 curve) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	return curve == 0.f ? 1.f : exp2(2.f * curve);
}

} // namespace deluge::synth::matrix_float
