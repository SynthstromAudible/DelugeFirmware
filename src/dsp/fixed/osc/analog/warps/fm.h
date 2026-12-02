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

#include "dsp/fixed/osc/analog/cores/sine.h"
#include "dsp/fixed/osc/analog/driver.h"
#include "dsp/fixed/osc/analog/effects.h"
#include <algorithm>
#include <argon.hpp>
#include <cmath>
#include <cstdint>
#include <span>

namespace deluge::dsp::fixed::analog {

/// FM: a sine at a ratio of its target's pitch, phase modulating its target.
///
/// - Timbre is the ratio itself (1 is the target's pitch, 2 an octave up, 1.5 a fifth...): the modulator's ratio
///   setting times its pitch adjust (voice_virtual_analog.cpp).
/// - Colour is the depth, ramped across the block: |colour| · kMaxDepth cycles of phase swing at full scale (and on
///   past it, to kMaxCycles, as the FM mode's levels go).
/// - Shape is the sine's own feedback, ramped: |shape| · kMaxFeedback cycles of its phase per unit of its output.
///   The driver hard clips the result to ±kFeedbackClip cycles, so the top of the range drives into the clip.
struct FmWarp {
	using Core = PureSineCore;

	/// The phase swing at full depth, in cycles: ±2 cycles is a modulation index of about 12.6
	static constexpr float kMaxDepth = 2.f;

	/// The feedback at full shape, in cycles per unit of output
	static constexpr float kMaxFeedback = 0.25f;

	/// A ratio of the target's own pitch, so the ratio holds whatever the target's transpose
	static uint32_t increment(TargetPitch target, const BlockParams& params) {
		return ratio_increment(target.increment, params.timbre.start);
	}

	static BlockParams::Ramp feedback(const BlockParams& params) {
		return {.start = std::abs(params.shape.start) * kMaxFeedback, .end = std::abs(params.shape.end) * kMaxFeedback};
	}

	/// Whether feedback() isn't 0 all block, without working it out
	static bool feeds_back(const BlockParams& params) { return !params.shape.is_zero(); }

	/// The phase offsets the sine makes in its target, a vector at a time as the driver renders it, so the sine's
	/// never stored (part.cpp streams it into its target's offsets, or straight into its target's own render): hand
	/// it each vector of the sine's samples in turn. @p per_n is 1 / the block's length
	static auto modulation(const BlockParams& params, float per_n) {
		return
		    [depth = Depth{params, per_n}]<class V>(V samples) mutable { return phase_of(samples * depth.next<V>()); };
	}

	/// Adds the sine times the depth to the target's phase offsets: stored over them if it's the first warp to give
	/// the target any (so they needn't be zeroed first), else added on
	static void publish(const UnitOutput& rendered, const BlockParams& params, EffectsBuilder& target) {
		const auto n = static_cast<int32_t>(rendered.samples.size());
		bool add = false;
		std::span<uint32_t> offsets = target.phase_offset_to_write(add);
		auto modulate = modulation(params, 1.f / static_cast<float>(n));
		for (int32_t i = 0; i < n; i += 4) {
			Argon<uint32_t> offset = modulate(Argon<float>::Load(rendered.samples.data() + i));
			if (add) {
				offset = offset + Argon<uint32_t>::Load(offsets.data() + i);
			}
			offset.StoreTo(offsets.data() + i);
		}
	}

	/// Fused (part.cpp): its sine rendered in its target's own pass, straight into the phase its target reads
	/// (StreamedOffsets), which band limits the target from where it read each sample: the sine is smooth, so its
	/// offsets change by at most slew() a sample
	static constexpr bool kFusesBandLimited = true;
	static bool fusable(uint32_t /*increment*/) { return true; }
	static auto fuse(const Fusing& fusing) {
		return StreamedOffsets<Core, decltype(modulation(fusing.params, fusing.per_n))>{
		    .unit = UnitStream<Core, true>{kCoeffs, fusing.increment, fusing.params, fusing.per_n, fusing.state},
		    .modulate = modulation(fusing.params, fusing.per_n),
		    .record = fusing.record,
		    .slew = fusing.record != nullptr ? slew(fusing.params, fusing.increment, fusing.per_n) : 0u,
		};
	}
	/// fuse() with its sine's feedback on (lagged: UnitStream's kFed). Its offsets still move smoothly, but the sine
	/// moves faster or slower as the feedback pushes its phase (pushed()), which the band limiting's bound takes in
	static auto fuse_fed_back(const Fusing& fusing) {
		const BlockParams::Ramp fed = feedback(fusing.params);
		return StreamedOffsets<Core, decltype(modulation(fusing.params, fusing.per_n)), true>{
		    .unit =
		        UnitStream<Core, true, true>{kCoeffs, fusing.increment, fusing.params, fusing.per_n, fusing.state, fed},
		    .modulate = modulation(fusing.params, fusing.per_n),
		    .record = fusing.record,
		    .slew = fusing.record != nullptr ? slew(fusing.params, fusing.increment, fusing.per_n,
		                                            pushed(fed, fusing.increment, fusing.per_n))
		                                     : 0u,
		};
	}

	/// The most the sine's lagged feedback moves its phase from one sample to the next, beyond its increment, in
	/// cycles. The offset is a · m (a the amount, m the mean of two outputs, within ±1), so it changes by at most
	/// a · |Δm| + |Δa| a sample; m changes by at most the sine's own change, 2π times its phase's step, which is the
	/// increment plus this push again. So the push p ≤ a · 2π (inc + p) + |Δa|, which while 2πa is under 1 gives
	/// p ≤ (2πa · inc + |Δa|) / (1 − 2πa). Past that the clip's the only bound: the offset stays within
	/// ±kFeedbackClip, so it moves at most twice that
	static float pushed(BlockParams::Ramp fed, uint32_t increment, float per_n) {
		const float most = std::max(fed.start, fed.end);
		const float swing = 2.f * std::min(most, kFeedbackClip);
		const float loop = 6.2831853f * most * 1.01f; // 2πa, rounded up
		if (loop >= 0.9f) {
			return swing;
		}
		const float ramp = std::abs(fed.end - fed.start) * per_n * 1.01f;
		const float bound = ((loop * static_cast<float>(increment) * 0x1p-32f) + ramp) / (1.f - loop);
		return std::min(bound + 1e-6f, swing);
	}

	/// The most the offsets change from one sample to the next, UQ32, rounded up: depth · sin(φ) moves at most
	/// depth · 2π · the sine's step (the polynomial's slope is within a hair of 2π cos), plus the depth's own ramp,
	/// plus the polynomial's error and phase_of()'s rounding. Saturates past half a cycle (then every step is tested)
	/// @param pushed The most feedback moves the sine's phase from one sample to the next, beyond its increment, in
	/// cycles
	static uint32_t slew(const BlockParams& params, uint32_t increment, float per_n, float pushed = 0.f) {
		const float start = std::min(std::abs(params.colour.start) * kMaxDepth, kMaxCycles);
		const float end = std::min(std::abs(params.colour.end) * kMaxDepth, kMaxCycles);
		const float depth = std::max(start, end);
		const float sine_step = ((static_cast<float>(increment) * 0x1p-32f) + pushed) * 6.2831853f * 1.01f;
		const float cycles = (depth * (sine_step + 2e-6f)) + (std::abs(end - start) * per_n * 1.01f) + 0x1p-24f;
		return static_cast<uint32_t>(std::min(cycles * 0x1p32f, 0x1p31f)) + 2u;
	}

private:
	/// Its sine's Coeffs (none: a plain sine), for the stream to keep a reference to
	static constexpr Core::Coeffs kCoeffs{};

	/// The most phase swing, in cycles: more than the FM mode's modulators reach, and short of phase_of()'s ±64
	static constexpr float kMaxCycles = 63.f;

	/// The depth across a block, in cycles of swing per unit of sine: colour's ramp, 4 samples at a time
	struct Depth {
		Depth(const BlockParams& params, float per_n) {
			const float start = std::min(std::abs(params.colour.start) * kMaxDepth, kMaxCycles);
			const float end = std::min(std::abs(params.colour.end) * kMaxDepth, kMaxCycles);
			const float per_sample = (end - start) * per_n;
			lanes = Argon<float>{start}.MultiplyAdd(Argon<float>{1.f, 2.f, 3.f, 4.f}, per_sample);
			step = per_sample * 4.f;
		}
		/// The depth for the next 4 or 8 samples (@p V), and on past them. (The step broadcast where it's used,
		/// splat_here(): this runs in the fused FM loop, short of registers)
		template <class V>
		[[gnu::always_inline]] V next() {
			if constexpr (std::is_same_v<V, Argon<float>>) {
				const V now = lanes;
				lanes = lanes + splat_here(step);
				return now;
			}
			else {
				const V now{lanes, lanes + splat_here(step)};
				lanes = now.b + splat_here(step);
				return now;
			}
		}
		Argon<float> lanes;
		float step;
	};

	/// A phase offset of @p cycles, UQ32: whole cycles wrap away. |cycles| below 64 (kMaxCycles): converted with 25
	/// fractional bits so it can't saturate, then shifted up to 32, the whole cycles falling off the top. 2^-25 of a
	/// cycle is finer than a float near 64 holds anyway
	template <class V>
	[[gnu::always_inline]] static UintOf<V> phase_of(V cycles) {
		static_assert(kMaxCycles < 64.f, "phase_of converts with 25 fractional bits: ±64 cycles at most");
		return cycles.template ConvertTo<int32_t, 25>().template As<uint32_t>().template ShiftLeft<7>();
	}
};
static_assert(Warp<FmWarp>);

} // namespace deluge::dsp::fixed::analog
