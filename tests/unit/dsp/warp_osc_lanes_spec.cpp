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

// The warp oscillator's block values over lanes: four lanes as four scalar calls, bit for bit, and the values within 2
// ulps of the exact double-precision code they replaced (kept here as the reference), the band and integer fields
// equal.

#include "dsp/core/pack_f32.h"
#include "dsp/core/types.h"
#include "dsp/fixed/osc/supersaw_tuning.h"
#include "dsp/float/math/sine.h"
#include "dsp/float/osc/saw_bands.h"
#include "dsp/float/osc/u32_pack.h"
#include "dsp/float/warp/warp_osc.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <utility>
#include <vector>

#include "dsp/float/wavetable/table.h"
#include "float_wavetable_tables.h"

#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;
using namespace deluge::dsp::fp;

namespace {

using P4 = Pack<f32, 4>;

/// The specs' 64-frame wavetable.
[[nodiscard]] const wavetable::View& table64() {
	static const wavetable_tables::Table t = wavetable_tables::synthetic(64, 41U);
	return t.view;
}

/// The distance in ulps between two floats of one sign (0 for equal bits).
[[nodiscard]] int64_t ulps(f32 a, f32 b) {
	const auto key = [](f32 x) {
		const auto i = std::bit_cast<int32_t>(x);
		return i < 0 ? int64_t{std::numeric_limits<int32_t>::min()} - i : int64_t{i};
	};
	return std::abs(key(a) - key(b));
}

/// The exact reference: double increments, IEEE divisions, a square root, the angle divided by 360.
namespace reference {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
[[nodiscard]] uint32_t increment_of(f32 cycles) {
	return static_cast<uint32_t>(static_cast<double>(cycles) * 4294967296.0);
}
[[nodiscard]] warp::SuperValues super_values(std::size_t count, const warp::SlotSettings& settings) {
	const std::size_t n = std::clamp<std::size_t>(count, 1, warp::kSuperCopies);
	const f32 spread = supersaw::kMaxSpread * std::clamp(settings.depth, 0.f, 1.f);
	const f32 wet = std::clamp(settings.wet, 0.f, 1.f);
	warp::SuperValues v;
	v.detune = spread * spread;
	if (n == 1) {
		return v;
	}
	const f32 centre = supersaw::centre_mix(spread);
	const f32 side = supersaw::side_mix(spread);
	const f32 norm = 1.f / std::sqrt((centre * centre) + (static_cast<f32>(n - 1) * (side * side)));
	v.centre = 1.f + (((centre * norm) - 1.f) * wet);
	v.side = (side * norm) * wet;
	f32 widest = 0.f;
	for (std::size_t k = 1; k < n; ++k) {
		widest = std::max(widest, std::abs(supersaw::kDetuneOffsets[k]));
	}
	v.rate_factor = wet > 0.f ? 1.f + (widest * v.detune) : 1.f;
	return v;
}
[[nodiscard]] warp::SlotValues slot_values(warp::Mode mode, const warp::SlotSettings& settings, f32 render_frequency) {
	using warp::Mode;
	const f32 d = std::clamp(settings.depth, 0.f, 1.f);
	warp::SlotValues v;
	switch (mode) {
	case Mode::FM_LINEAR:
		v.depth = warp::kFmLinearRange * d;
		v.rate_factor = 1.f + v.depth;
		break;
	case Mode::FM_PHASE:
		v.depth = warp::kFmPhaseRange * d;
		v.rate_factor = 1.f + v.depth;
		break;
	case Mode::SYNC_RATIO: {
		const f32 ratio = std::clamp(settings.ratio, 1.f, warp::kSyncRatioMax);
		v.ratio_inc = increment_of(std::min(render_frequency * ratio, warp::kMaxIncrement));
		v.rate_factor = ratio;
		break;
	}
	case Mode::PW_SQUEEZE:
		v.a = 1.f - (warp::kSqueezeRange * d);
		v.b = 1.f / v.a;
		v.rate_factor = v.b;
		break;
	case Mode::PW_ASYM:
		v.a = 0.5f - (warp::kAsymRange * d);
		v.b = 0.5f / v.a;
		v.c = 0.5f / (1.f - v.a);
		v.rate_factor = v.b;
		break;
	case Mode::PW_HARMONIC: {
		const f32 k = 1.f + (warp::kHarmonicRange * d);
		v.k_whole = static_cast<uint32_t>(k);
		v.a = k - static_cast<f32>(v.k_whole);
		v.rate_factor = k;
		break;
	}
	case Mode::AM:
		v.depth = d;
		break;
	case Mode::FOLD:
		v.depth = 1.f + (warp::kFoldRange * d);
		break;
	case Mode::DRIVE:
		v.depth = 1.f + (warp::kDriveRange * d);
		break;
	case Mode::SCAN:
		v.depth = d;
		v.rate_factor = 1.f + v.depth;
		break;
	default:
		break;
	}
	return v;
}
[[nodiscard]] warp::OscBlockT<f32> osc_block(const warp::OscModes& modes, const warp::OscSettings& osc,
                                             const std::array<warp::SlotSettings, 2>& slots) {
	using warp::Shape;
	warp::OscBlockT<f32> b;
	const f32 render_frequency =
	    std::clamp(osc.frequency, 1e-6f, 0.45f) / static_cast<f32>(std::to_underlying(modes.rate));
	b.inc = increment_of(render_frequency);
	b.pulse_width = increment_of(std::clamp(osc.pulse_width, 0.01f, 0.99f));
	f32 effective = render_frequency;
	for (std::size_t s = 0; s < 2; ++s) {
		const warp::SlotValues v = reference::slot_values(modes.slot[s], slots[s], render_frequency);
		b.slot[s].depth = v.depth;
		b.slot[s].a = v.a;
		b.slot[s].b = v.b;
		b.slot[s].c = v.c;
		b.slot[s].k_whole = v.k_whole;
		b.slot[s].ratio_inc = v.ratio_inc;
		b.slot[s].wet = std::clamp(slots[s].wet, 0.f, 1.f);
		if (warp::is_scan_warp(modes.slot[s])) {
			const bool table_shape = modes.shape == Shape::WAVETABLE || modes.shape == Shape::WAVETABLE_2D;
			b.slot[s].a = table_shape ? v.depth * 0.5f * b.slot[s].wet : 0.f;
			effective = table_shape ? effective * v.rate_factor : effective;
			continue;
		}
		effective = effective * v.rate_factor;
	}
	if (const int s = warp::super_slot(modes); s >= 0) {
		const warp::SuperValues v = reference::super_values(modes.super_count, slots[static_cast<std::size_t>(s)]);
		b.super_detune = v.detune;
		b.super_centre = v.centre;
		b.super_side = v.side;
		effective = effective * v.rate_factor;
	}
	f32 turn = 0.f;
	if (modes.shape == Shape::WAVETABLE_2D) {
		turn = (std::isnan(osc.angle) ? 0.f : std::clamp(osc.angle, -90.f, 90.f)) / 360.f;
		effective = effective * (std::fabs(sine_unit(turn + 0.25f)) + std::fabs(sine_unit(turn)));
	}
	const f32 limit = modes.rate == warp::Rate::X2 ? 2.f * effective : effective;
	const std::size_t band = modes.shape == Shape::SINE ? kSawBands - 1 : saw_band_for(limit);
	b.band = static_cast<uint32_t>(band_offset(band));
	b.band_bits = band_bits(band);
	if (modes.shape == Shape::WAVETABLE_2D) {
		const f32 half = sine_unit(turn * 0.5f);
		b.rot_cos_minus_1 = -2.f * (half * half);
		b.rot_sin = sine_unit(turn);
	}
	if (modes.shape == Shape::WAVETABLE || modes.shape == Shape::WAVETABLE_2D) {
		b.position = std::isnan(osc.position) ? 0.f : std::clamp(osc.position, 0.f, 1.f);
		if (modes.table != nullptr) {
			b.band = static_cast<uint32_t>(2 * wavetable::band_offset(modes.table->frames, band));
			b.wt_row_bytes = static_cast<f32>(2 * wavetable::row_samples(band));
			b.wt_gain = modes.table->gain[band];
		}
	}
	return b;
}
} // namespace reference

/// Lane @p l of every field of @p b, as words: the kFloats float fields first, then the integers. Words 3 and 4 are the
/// rotation's (kRotation).
constexpr std::size_t kFloats = 18;
constexpr std::array<std::size_t, 2> kRotation{3, 4};
template <class V>
[[nodiscard]] std::vector<uint32_t> words(const warp::OscBlockT<V>& b, std::size_t l) {
	const auto f = [&](const V& v) { return std::bit_cast<uint32_t>(lane_of(v, l)); };
	const auto u = [&](const U32Of<V>& v) -> uint32_t {
		if constexpr (std::same_as<V, f32>) {
			return v;
		}
		else {
			return v.get(l);
		}
	};
	std::vector<uint32_t> w;
	for (const V* v : {&b.position, &b.wt_row_bytes, &b.wt_gain, &b.rot_cos_minus_1, &b.rot_sin, &b.super_detune,
	                   &b.super_centre, &b.super_side}) {
		w.push_back(f(*v));
	}
	for (const auto& s : b.slot) {
		for (const V* v : {&s.depth, &s.a, &s.b, &s.c, &s.wet}) {
			w.push_back(f(*v));
		}
	}
	for (const U32Of<V>* v : {&b.inc, &b.pulse_width, &b.band, &b.band_bits}) {
		w.push_back(u(*v));
	}
	for (const auto& s : b.slot) {
		w.push_back(u(s.k_whole));
		w.push_back(u(s.ratio_inc));
	}
	return w;
}

/// The modes the specs walk: every shape, each slot mode in either slot, SUPER beside each, at 1x and 2x.
[[nodiscard]] std::vector<warp::OscModes> all_modes() {
	using warp::Mode;
	using warp::Shape;
	std::vector<warp::OscModes> out;
	for (const Shape shape :
	     {Shape::SAW, Shape::TRIANGLE, Shape::SINE, Shape::PULSE, Shape::WAVETABLE, Shape::WAVETABLE_2D}) {
		for (const warp::Rate rate : {warp::Rate::X1, warp::Rate::X2}) {
			for (int m = 0; m <= static_cast<int>(Mode::SCAN); ++m) {
				const auto mode = static_cast<Mode>(m);
				for (const Mode other : {Mode::OFF, Mode::SUPER, Mode::PW_ASYM}) {
					warp::OscModes modes{.shape = shape, .rate = rate, .slot = {mode, other}};
					modes.table = (shape == Shape::WAVETABLE || shape == Shape::WAVETABLE_2D) ? &table64() : nullptr;
					out.push_back(modes);
					modes.slot = {other, mode};
					modes.super_count = 3;
					out.push_back(modes);
				}
			}
		}
	}
	return out;
}

/// Grid point @p i's settings.
struct Point {
	warp::OscSettings osc;
	std::array<warp::SlotSettings, 2> slots;
};
[[nodiscard]] Point point(std::size_t i) {
	const auto t = static_cast<f32>(i % 61) / 60.f;
	const f32 frequency = 1e-6f * std::pow(0.5f / 1e-6f, t); // log-spaced, past the clamp at the top
	const auto d = static_cast<f32>((i * 7) % 11) / 10.f;
	return {
	    .osc = {.frequency = frequency, .pulse_width = 0.05f + (0.9f * d), .position = d, .angle = (180.f * d) - 90.f},
	    .slots = {{{.depth = d, .ratio = 1.f + (15.f * t), .wet = 1.f - d},
		           {.depth = 1.f - d, .ratio = 16.f * d, .wet = d}}}};
}

} // namespace

// clang-format off
describe warp_osc_lanes_spec_body("the warp oscillator's blocks over lanes", $ {
	it("builds four lanes as four scalar blocks, bit for bit", _ {
		std::size_t differ = 0;
		std::size_t i = 0;
		for (const warp::OscModes& modes : all_modes()) {
			for (std::size_t round = 0; round < 8; ++round, i += 4) {
				std::array<Point, 4> p{point(i), point(i + 13), point(i + 29), point(i + 47)};
				warp::OscSettingsT<P4> osc;
				std::array<warp::SlotSettingsT<P4>, 2> slots;
				for (std::size_t l = 0; l < 4; ++l) {
					put_lane(osc.frequency, l, p[l].osc.frequency);
					put_lane(osc.pulse_width, l, p[l].osc.pulse_width);
					put_lane(osc.position, l, p[l].osc.position);
					put_lane(osc.angle, l, p[l].osc.angle);
					for (std::size_t s = 0; s < 2; ++s) {
						put_lane(slots[s].depth, l, p[l].slots[s].depth);
						put_lane(slots[s].ratio, l, p[l].slots[s].ratio);
						put_lane(slots[s].wet, l, p[l].slots[s].wet);
					}
				}
				const warp::OscBlockT<P4> lanes = warp::osc_block(modes, osc, slots);
				for (std::size_t l = 0; l < 4; ++l) {
					differ += words(lanes, l) != words(warp::osc_block(modes, p[l].osc, p[l].slots), 0) ? 1 : 0;
				}
			}
		}
		expect(differ).to_equal(std::size_t{0});
	});
	it("reads a NaN frequency, pulse width, depth or ratio as its default, in every lane", _ {
		const f32 nan = std::numeric_limits<f32>::quiet_NaN();
		std::size_t differ = 0;
		for (const warp::OscModes& modes : all_modes()) {
			const warp::OscSettings want_osc{.frequency = 1e-6f, .pulse_width = 0.5f};
			const std::array<warp::SlotSettings, 2> want_slots{{{.depth = 0.f, .ratio = 1.f}, {.depth = 0.f, .ratio = 1.f}}};
			const auto want = words(warp::osc_block(modes, want_osc, want_slots), 0);
			warp::OscSettingsT<P4> osc{.frequency = P4{nan}, .pulse_width = P4{nan}};
			std::array<warp::SlotSettingsT<P4>, 2> slots{{{.depth = P4{nan}, .ratio = P4{nan}}, {.depth = P4{nan}, .ratio = P4{nan}}}};
			const warp::OscBlockT<P4> got = warp::osc_block(modes, osc, slots);
			for (std::size_t l = 0; l < 4; ++l) { differ += words(got, l) != want ? 1 : 0; }
		}
		expect(differ).to_equal(std::size_t{0});
	});
	it("keeps the old values to 2 ulps (the rotation's to 8), the band and every integer field equal", _ {
		// Measured 2026-12-04: 2 ulps (the reciprocals and rsqrt); the rotation 6, its angle a turn's fraction by a
		// multiply, one ulp of a turn off (about 1e-7 of a degree)
		int64_t worst = 0;
		int64_t rotation = 0;
		std::size_t integers = 0;
		std::size_t i = 0;
		for (const warp::OscModes& modes : all_modes()) {
			for (std::size_t round = 0; round < 32; ++round, ++i) {
				const Point p = point(i);
				const auto now = words(warp::osc_block(modes, p.osc, p.slots), 0);
				const auto was = words(reference::osc_block(modes, p.osc, p.slots), 0);
				for (std::size_t k = 0; k < kFloats; ++k) {
					const int64_t d = ulps(std::bit_cast<f32>(now[k]), std::bit_cast<f32>(was[k]));
					const bool rotates = std::ranges::contains(kRotation, k);
					(rotates ? rotation : worst) = std::max(rotates ? rotation : worst, d);
				}
				integers += std::equal(now.begin() + kFloats, now.end(), was.begin() + kFloats) ? 0 : 1;
			}
		}
		expect(worst).to_be_less_than(int64_t{3});
		expect(rotation).to_be_less_than(int64_t{9});
		expect(integers).to_equal(std::size_t{0});
	});
});
// clang-format on
DELUGE_SPEC(warp_osc_lanes_spec, warp_osc_lanes_spec_body)
