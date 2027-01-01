/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 * Licensed under the GNU General Public License v3 or later; see LICENSE.
 */

// The matrix core's four-lane forms against its scalar functions, lane for lane: operand corners and random operands,
// and every param the four-lane curves compute, with corner and random presets, on the host and on ARM.

#include "modulation/params/param.h"
#include "param_regions.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <vector>

#include "support/spec_main.h"
#include <cppspec.hpp>
import deluge.dsp.core;
import deluge.dsp.fixed.curves;
import deluge.dsp.vector;
import deluge.instruments.classic.audio.matrix;

using namespace deluge::instruments::classic::audio::matrix;
namespace params = deluge::modulation::params;
namespace regions = deluge::synth::test::regions;

namespace {

using deluge::dsp::Q;
using deluge::dsp::QVec;
constexpr int32_t kMin = std::numeric_limits<int32_t>::min();
constexpr int32_t kMax = std::numeric_limits<int32_t>::max();

constexpr std::array<int32_t, 19> kCorners{
    kMin,
    kMax,
    kMin + 1,
    kMax - 1,
    1 << 30,
    -(1 << 30),
    (1 << 30) + 1,
    -(1 << 30) - 1,
    1 << 29,
    -(1 << 29),
    1 << 26,
    -(1 << 26),
    0,
    1,
    -1,
    -3,
    -5,
    -7,
    -1234567,
};

/// xorshift32: every bit of its output varies.
struct Random {
	uint32_t state = 0x9E3779B9u;
	int32_t next() {
		state ^= state << 13;
		state ^= state >> 17;
		state ^= state << 5;
		return static_cast<int32_t>(state);
	}
	/// A value in [-2^bits, 2^bits].
	int32_t within(int32_t bits) {
		const auto span = static_cast<int64_t>(1) << (bits + 1);
		return static_cast<int32_t>((static_cast<int64_t>(static_cast<uint32_t>(next())) % (span + 1)) - (span / 2));
	}
};

/// Every patched param's neutral and reach, by runtime index, as the four-lane loads read them.
struct Tables {
	alignas(16) std::array<Q<31>, kNumPatched + 4> neutrals{};
	alignas(16) std::array<Q<30>, kNumPatched + 4> reaches{};
	Tables() {
		for (uint8_t p = 0; p < kNumPatched; ++p) {
			neutrals[p] = rules_at(p).neutral;
			reaches[p] = rules_at(p).reach;
		}
	}
};

/// Each param of [@p from, @p to) with random presets: @p vector's four-lane final values against the scalar chain
/// and curve.
template <class Vector>
int32_t region_differing(int32_t from, int32_t to, Vector vector) {
	static const Tables tables;
	int32_t bad = 0;
	Random rng;
	for (int32_t round = 0; round < 4000; ++round) {
		for (int32_t p = from; p + 4 <= to; ++p) {
			alignas(16) std::array<Q<31>, 4> preset{};
			alignas(16) std::array<int32_t, 4> out{};
			for (int32_t l = 0; l < 4; ++l) {
				preset[l] =
				    Q<31>::from_raw(round < static_cast<int32_t>(kCorners.size()) ? kCorners[round] : rng.next());
			}
			const QVec<29> terms = preset_terms(QVec<31>::load(preset.data()), QVec<30>::load(&tables.reaches[p]));
			vector(QVec<31>::load(&tables.neutrals[p]), terms).raw().StoreTo(out.data());
			for (int32_t l = 0; l < 4; ++l) {
				const auto at = static_cast<uint8_t>(p + l);
				const Q<29> combination =
				    uncabled_combination(rules_at(at).chain, preset_term(preset[l], rules_at(at).reach));
				bad += out[l] != final_word_at(at, combination) ? 1 : 0;
			}
		}
	}
	return bad;
}

} // namespace

// clang-format off
describe matrix_exactness_spec_body("the matrix core's four-lane forms", ${
	it("saturates an add chain rather than wrapping it", _{
		expect(add_step(Q<29>::max(), kOne).raw()).to_equal(kMax);
		expect(add_step(Q<29>::min(), Q<29>::from_raw(-1)).raw()).to_equal(kMin);
	});

	// The sound's linear and hybrid regions hold fewer than four params, so the evaluator runs them scalar
	it("give uncabled volume, linear and hybrid params their scalar final values", _{
		auto volume = [](QVec<31> n, QVec<29> t) { return deluge::dsp::fixed::curve_square(n, uncabled_multiply(t)); };
		auto linear = [](QVec<31> n, QVec<29> t) { return deluge::dsp::fixed::curve_linear(n, uncabled_multiply(t)); };
		auto hybrid = [](QVec<31> n, QVec<29> t) { return deluge::dsp::fixed::curve_bipolar(n, t); };
		expect(region_differing(0, regions::kLocalLinear, volume)).to_equal(0);
		expect(region_differing(regions::kLocalLinear, regions::kLocalBipolar, linear)).to_equal(0);
		expect(region_differing(regions::kLocalBipolar, regions::kLocalExponential, hybrid)).to_equal(0);
		expect(region_differing(params::FIRST_GLOBAL, regions::kGlobalLinear, volume)).to_equal(0);
	});
});
// clang-format on

DELUGE_SPEC(matrix_exactness_spec, matrix_exactness_spec_body)
