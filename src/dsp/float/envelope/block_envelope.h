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

#include "dsp/core/pack.h"
#include "dsp/core/pack_f32.h"
#include "dsp/core/sample.h"
#include "dsp/float/envelope/curve.h"
#include "dsp/float/envelope/envelope.h"
#include "dsp/float/envelope/stages.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

/// @file
/// @brief EnvBank: envelopes stepped a block at a time, each lane of V its own Program. A stage's level comes from its
/// phase in closed form (fp::Envelope's curve), so a block costs one curve per lane, every lane in one vector pass; a
/// lane whose stage ends inside the block, or that is released there, walks its stages as a scalar. Its stages enter
/// as fp::Envelope's do (stages.h): the same program gives the same levels at a block's edges, to the per-sample
/// stepper's rounding.
namespace deluge::dsp::fp {

/// @brief Lane @p l 's segment, or −1 at rest.
template <class V>
[[nodiscard]] inline int env_stage(const V& stage, std::size_t l) {
	return static_cast<int>(detail::lane(stage, l));
}

/// @brief Envelopes stepped a block at a time, one per lane of @p V (f32, or Pack<f32, N>).
template <class V>
struct EnvBank {
	static constexpr std::size_t kLanes = detail::kLanes<V>; ///< Envelopes in the bank.
	V level{};                                               ///< Each lane's level.
	V from{};                                                ///< The level its stage's curve starts from.
	V target{};                                              ///< Its stage's target.
	V hi{};                                                  ///< Its stage's phase, 0 to 1.
	V lo{};                                                  ///< What the phase rounds off.
	V inverse{};                                             ///< 1 / its stage's length; 0 for a stage that holds.
	V curve{};                                               ///< Its stage's curve, in octaves.
	V scale{};                                               ///< 1 / (2^curve − 1); 0 for a line or a stage that holds.
	V line{};      ///< 1 for a line or a stage that holds (its shape is what is left of it), else 0.
	V stage{-1.f}; ///< Its segment, a whole number, or −1 at rest.
	V released{};  ///< 1 once gated off since its last gate-on, else 0.
	// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name set_lane requires.
	static constexpr auto fields = std::tuple{&EnvBank::level, &EnvBank::from,    &EnvBank::target,  &EnvBank::hi,
	                                          &EnvBank::lo,    &EnvBank::inverse, &EnvBank::curve,   &EnvBank::scale,
	                                          &EnvBank::line,  &EnvBank::stage,   &EnvBank::released};
};

/// @brief Whether lane @p l of @p b is gated off since its last gate-on.
template <class V>
[[nodiscard]] bool env_released(const EnvBank<V>& b, std::size_t l) {
	return detail::lane(b.released, l) > 0.5f;
}

namespace block_detail {

/// A segment's length, at least a sample (as Envelope::coefficients makes it).
[[nodiscard]] inline f32 length_of(const Segment<f32>& g) {
	return g.length == kForever ? kForever : std::max(g.length, 1.f);
}

/// Lane @p l 's stage settings from its segment in @p program; its phase and starting level kept (a live change).
template <class V>
void load(const Program& program, EnvBank<V>& b, std::size_t l) {
	const int i = env_stage(b.stage, l);
	if (i < 0) {
		return;
	}
	const Segment<f32>& g = program.segments[static_cast<uint8_t>(i)];
	const f32 length = length_of(g);
	const bool holds = length == kForever;
	detail::set_lane_of(b.target, l, g.target);
	detail::set_lane_of(b.inverse, l, holds ? 0.f : 1.f / length);
	detail::set_lane_of(b.curve, l, g.curve);
	const f32 scale = holds ? 0.f : curve_scale(g.curve);
	detail::set_lane_of(b.scale, l, scale);
	detail::set_lane_of(b.line, l, scale == 0.f ? 1.f : 0.f);
	if (holds) {
		detail::set_lane_of(b.from, l, g.target);
	}
}

/// Lane @p l at rest at @p level.
template <class V>
void rest(EnvBank<V>& b, std::size_t l, f32 level) {
	detail::set_lane_of(b.stage, l, -1.f);
	detail::set_lane_of(b.level, l, level);
	detail::set_lane_of(b.from, l, level);
	detail::set_lane_of(b.target, l, level);
	detail::set_lane_of(b.hi, l, 0.f);
	detail::set_lane_of(b.lo, l, 0.f);
	detail::set_lane_of(b.inverse, l, 0.f);
	detail::set_lane_of(b.curve, l, 0.f);
	detail::set_lane_of(b.scale, l, 0.f);
	detail::set_lane_of(b.line, l, 1.f);
}

/// Lane @p l enters segment @p i of @p program from the level @p from, on to the next while nothing of one is left.
template <class V>
void enter(const Program& program, EnvBank<V>& b, std::size_t l, f32 i, f32 from) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	for (std::size_t passed = 0; passed <= kMaxSegments; ++passed) {
		if (i < 0.f) {
			rest(b, l, from);
			return;
		}
		detail::set_lane_of(b.stage, l, i);
		load(program, b, l);
		const Segment<f32>& g = program.segments[static_cast<std::size_t>(i)];
		const f32 length = length_of(g);
		if (length == kForever) {
			detail::set_lane_of(b.hi, l, 0.f);
			detail::set_lane_of(b.lo, l, 0.f);
			detail::set_lane_of(b.level, l, g.target);
			return;
		}
		const stages::Entry e =
		    stages::entry(g.resume > 0.5f, from, g.target, g.curve, length, detail::lane(b.inverse, l), 0.f);
		detail::set_lane_of(b.hi, l, e.hi);
		detail::set_lane_of(b.lo, l, e.lo);
		detail::set_lane_of(b.from, l, e.from);
		detail::set_lane_of(b.level, l, e.left >= 1.f ? from : e.end);
		if (e.left >= 1.f) {
			return;
		}
		from = e.end;
		i = g.next;
	}
	rest(b, l, from);
}

/// The level of lane @p l 's curve at its phase, as Envelope::curve_level.
template <class V>
[[nodiscard]] f32 curve_level(const EnvBank<V>& b, std::size_t l) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const f32 rest = (1.f - detail::lane(b.hi, l)) - detail::lane(b.lo, l);
	const f32 scale = detail::lane(b.scale, l);
	const f32 shape = scale == 0.f ? rest : exp2m1(detail::lane(b.curve, l) * rest) * scale;
	const f32 target = detail::lane(b.target, l);
	return target + ((detail::lane(b.from, l) - target) * shape);
}

/// Lane @p l @p m samples on, its stages handing on as they end.
template <class V>
void walk(const Program& program, EnvBank<V>& b, std::size_t l, f32 m) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	for (std::size_t passed = 0; passed <= kMaxSegments + 1 && m > 0.f; ++passed) {
		const int i = env_stage(b.stage, l);
		const f32 inverse = detail::lane(b.inverse, l);
		if (i < 0 || inverse == 0.f) {
			return; // at rest, or holding
		}
		const f32 left = ((1.f - detail::lane(b.hi, l)) - detail::lane(b.lo, l)) / inverse;
		if (m < left) {
			detail::set_lane_of(b.hi, l, detail::lane(b.hi, l) + (m * inverse));
			detail::set_lane_of(b.level, l, curve_level(b, l));
			return;
		}
		m = m - left;
		const f32 target = detail::lane(b.target, l);
		enter(program, b, l, program.segments[static_cast<uint8_t>(i)].next, target);
	}
}

} // namespace block_detail

/// @brief Gate-on of lane @p l on @p program: from its restart level, or the level there is.
template <class V>
void env_start(const Program& program, EnvBank<V>& b, std::size_t l) {
	detail::set_lane_of(b.released, l, 0.f);
	block_detail::enter(program, b, l, 0.f, stages::start_level(program.restart, detail::lane(b.level, l)));
}

/// @brief Every lane @p n samples on, lane l along `programs[l]` (a program changed since the last block is taken up
/// from the phase there is). A lane with `release_at[l]` not negative is gated off on that sample of the block.
template <class V>
void env_advance(std::span<const Program, EnvBank<V>::kLanes> programs, EnvBank<V>& b, uint32_t n,
                 std::span<const int32_t, EnvBank<V>::kLanes> release_at) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	constexpr std::size_t kLanes = EnvBank<V>::kLanes;
	for (std::size_t l = 0; l < kLanes; ++l) {
		block_detail::load(programs[l], b, l);
	}
	const auto samples = static_cast<f32>(n);
	// Every lane along its stage's curve at once: a line's shape is what is left of it, a curve's its exponential (0
	// on a line, whose scale is 0); a lane that holds or rests has its level as from and target
	const V hi = b.hi + (V{samples} * b.inverse);
	const V rest = max((V{1.f} - hi) - b.lo, V{0.f});
	const V shape = (exp2m1(b.curve * rest) * b.scale) + (rest * b.line);
	const V before_hi = b.hi;
	b.hi = hi;
	b.level = b.target + ((b.from - b.target) * shape);
	// A lane whose stage ends, or that is released, inside the block walks it as a scalar
	for (std::size_t l = 0; l < kLanes; ++l) {
		const bool ends =
		    detail::lane(rest, l) <= 0.f && detail::lane(b.inverse, l) > 0.f && env_stage(b.stage, l) >= 0;
		const bool releasing = release_at[l] >= 0;
		if (!ends && !releasing) {
			continue;
		}
		detail::set_lane_of(b.hi, l, detail::lane(before_hi, l));
		if (env_stage(b.stage, l) >= 0 && detail::lane(b.inverse, l) > 0.f) {
			detail::set_lane_of(b.level, l, block_detail::curve_level(b, l));
		}
		f32 m = samples;
		if (releasing) {
			const auto at = static_cast<f32>(std::min<int32_t>(release_at[l], static_cast<int32_t>(n)));
			block_detail::walk(programs[l], b, l, at);
			m = samples - at;
			if (!env_released(b, l)) {
				detail::set_lane_of(b.released, l, 1.f);
				const Program& p = programs[l];
				if (stages::releases(p.release, static_cast<f32>(env_stage(b.stage, l)), false)) {
					block_detail::enter(p, b, l, p.release, detail::lane(b.level, l));
				}
			}
		}
		block_detail::walk(programs[l], b, l, m);
	}
}

/// @brief Whether lane @p l is at rest.
template <class V>
[[nodiscard]] bool env_resting(const EnvBank<V>& b, std::size_t l) {
	return env_stage(b.stage, l) < 0;
}

} // namespace deluge::dsp::fp
