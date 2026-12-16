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

// Behavioural spec for the deluge::dsp::fixed Amplitude VCA mixer (out = raw*amp + mix).
// Runs on BOTH x86 (SIMDe) and ARM/QEMU via CTest, so every assertion is also an
// x86-vs-NEON cross-check. Bit-exact equivalence with the legacy
// applyAmplitudeVectorToBuffer is covered by the golden harness for whole vectors, and by the
// "blocks that are not a lane multiple" cases here, whose values were recorded from the legacy
// function (which rounds the block up to whole vectors) at -m32 and -m64.

#include "dsp/core/buffer_view.h"
#include "dsp/core/fixed_point.h"
#include "dsp/core/fixed_point_neon.h"
#include "dsp/core/kernel.h"
#include "dsp/core/mono.h"
#include "dsp/fixed/vca/amplitude.h"
#include "raw_words.h"
#include <arm_neon.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <tuple>
#include <vector>

#include "support/spec_main.h"
#include <cppspec.hpp>

namespace reference {
// A raw-Argon reference of Amplitude (q31 spelt int32_t): the typed VCA must match it bit for bit.
class Amplitude {
	Argon<int32_t> amplitude_;
	Argon<int32_t> amplitude_increment_;

public:
	Amplitude(int32_t amplitude, int32_t amplitude_increment)
	    : amplitude_{Argon<int32_t>{amplitude}.MultiplyAdd(amplitude_increment, int32x4_t{1, 2, 3, 4}) >> 1},
	      amplitude_increment_{amplitude_increment << 1} {}

	Argon<int32_t> render(Argon<int32_t> raw, Argon<int32_t> mix) {
		int32x4_t scaled = vqdmulhq_s32(amplitude_, raw);
		amplitude_ = amplitude_ + amplitude_increment_;
		return Argon<int32_t>{vaddq_s32(scaled, mix)};
	}
};
} // namespace reference

namespace {
using deluge::dsp::EmptyBlock;
using deluge::dsp::Mono;
using deluge::dsp::Q;
using deluge::dsp::QVec;
using deluge::dsp::typed_view;
using deluge::dsp::fixed::Amplitude;

/// The settings for a ramp from @p amplitude rising by @p increment per sample, Q31 raw.
Amplitude::Settings settings(int32_t amplitude, int32_t increment) {
	return {.amplitude = Q<31>::from_raw(amplitude), .increment = Q<31>::from_raw(increment)};
}

/// The kernel stepped a vector at a time, as a block's loop steps it after one prepare.
struct Vca {
	Amplitude::Coefficients c;
	Amplitude::State s{};

	Vca(Q<31> amplitude, Q<31> increment)
	    : c{Amplitude::coefficients({.amplitude = amplitude, .increment = increment})} {
		std::ignore = Amplitude::prepare(c, s, 4);
	}
	QVec<31> render(QVec<31> raw, QVec<31> mix) { return Amplitude::step(c, EmptyBlock{}, s, raw, mix); }
};

std::uint32_t xorshift(std::uint32_t& s) {
	s ^= s << 13;
	s ^= s >> 17;
	s ^= s << 5;
	return s;
}

/// Lanes where the VCA and the reference differ over 2^12 random four-block runs: random raw and mix, a steady
/// amplitude every fourth run, ramps bounded so the reference's signed adds stay defined (|amplitude| ≤ 2^30,
/// |increment| ≤ 2^24, four blocks).
std::size_t reference_mismatches() {
	std::size_t bad = 0;
	std::uint32_t s = 0xa5a5'1234u;
	for (int k = 0; k < (1 << 12); ++k) {
		const auto amplitude = static_cast<int32_t>(xorshift(s)) >> 1;
		const int32_t increment = k % 4 == 0 ? 0 : static_cast<int32_t>(xorshift(s)) >> 7;
		Vca vca{Q<31>::from_raw(amplitude), Q<31>::from_raw(increment)};
		reference::Amplitude expected{amplitude, increment};
		for (int block = 0; block < 4; ++block) {
			std::array<int32_t, 4> raw{};
			std::array<int32_t, 4> mix{};
			for (std::size_t i = 0; i < 4; ++i) {
				raw[i] = static_cast<int32_t>(xorshift(s));
				mix[i] = static_cast<int32_t>(xorshift(s));
			}
			if (k < 16) {
				raw.fill(k % 2 == 0 ? INT32_MIN : INT32_MAX);
			}
			const auto got = vca.render(QVec<31>::from_raw(Argon<int32_t>::Load(raw.data())),
			                            QVec<31>::from_raw(Argon<int32_t>::Load(mix.data())))
			                     .raw()
			                     .to_array();
			const auto want =
			    expected.render(Argon<int32_t>::Load(raw.data()), Argon<int32_t>::Load(mix.data())).to_array();
			for (std::size_t i = 0; i < 4; ++i) {
				bad += got[i] != want[i] ? 1 : 0;
			}
		}
	}
	return bad;
}

// Apply a fresh VCA to one broadcast 4-lane vector: out = (raw * amp) + mix.
int32x4_t applyOnce(int32_t amplitude, int32_t increment, int32_t raw, int32_t mix) {
	Vca vca{Q<31>::from_raw(amplitude), Q<31>::from_raw(increment)};
	return vca.render(QVec<31>::from_raw(Argon<int32_t>{raw}), QVec<31>::from_raw(Argon<int32_t>{mix})).raw();
}

constexpr std::array<int32_t, 7> kRaw{0x7FFFFFFF, -0x40000000, 0x12345678, -0x7FFFFFFF,
                                      0x3C3C3C3C, -0x0F0F0F0F, 0x60000000};
constexpr std::array<int32_t, 7> kMix{0x01000000,  -0x02000000, 0x00ABCDEF, 0x10000000,
                                      -0x00123456, 0x05555555,  -0x20000000};

// A fresh VCA over the first n samples, mixed in place into the mix (as the voice calls it).
std::vector<int32_t> mixBlock(int32_t amplitude, int32_t increment, std::size_t n) {
	std::vector<int32_t> out(kMix.begin(), kMix.begin() + static_cast<std::ptrdiff_t>(n));
	Mono<Amplitude> vca{settings(amplitude, increment)};
	vca.render_block(typed_view(std::span{kRaw}.first(n)), typed_view(std::span{out}), typed_view(std::span{out}));
	return out;
}
} // namespace

// clang-format off
describe amplitude_vca("deluge::dsp::fixed Amplitude (VCA mixer)", ${
	context("amplitude scaling", _ {
		it("passes the mix through unchanged at zero amplitude", _ {
			int32x4_t out = applyOnce(0, 0, 0x40000000, 0x12345678);
			expect(vgetq_lane_s32(out, 0)).to_equal(0x12345678);
			expect(vgetq_lane_s32(out, 3)).to_equal(0x12345678);
		});
		it("produces a positive, attenuated output for a positive input", _ {
			// createAmplitudeVector halves the amplitude, so full scale maps below the input.
			int32_t out0 = vgetq_lane_s32(applyOnce(kOneQ31, 0, 0x40000000, 0), 0);
			expect(out0).to_be_greater_than(0);
			expect(out0).to_be_less_than(0x40000000);
		});
		it("scales monotonically with amplitude", _ {
			int32_t quarter = vgetq_lane_s32(applyOnce(kOneQ31 / 4, 0, kOneQ31, 0), 0);
			int32_t full = vgetq_lane_s32(applyOnce(kOneQ31, 0, kOneQ31, 0), 0);
			expect(full).to_be_greater_than(quarter);
		});
	});

	context("mix accumulation", _ {
		it("adds exactly the existing mix on top of the scaled wave", _ {
			// out(raw, mix) - out(raw, 0) == mix, for the same amplitude (scaled term identical).
			constexpr int32_t mix = 0x0ABCDEF0;
			int32x4_t with_mix = applyOnce(kOneQ31, 0, 0x40000000, mix);
			int32x4_t no_mix = applyOnce(kOneQ31, 0, 0x40000000, 0);
			expect(vgetq_lane_s32(with_mix, 0) - vgetq_lane_s32(no_mix, 0)).to_equal(mix);
			expect(vgetq_lane_s32(with_mix, 2) - vgetq_lane_s32(no_mix, 2)).to_equal(mix);
		});
	});

	context("the per-lane amplitude ramp", _ {
		it("rises across the four lanes with a positive increment", _ {
			int32x4_t out = applyOnce(0, 0x08000000, kOneQ31, 0);
			expect(vgetq_lane_s32(out, 0)).to_be_less_than(vgetq_lane_s32(out, 1));
			expect(vgetq_lane_s32(out, 1)).to_be_less_than(vgetq_lane_s32(out, 2));
			expect(vgetq_lane_s32(out, 2)).to_be_less_than(vgetq_lane_s32(out, 3));
		});
	});

	it("matches the raw-Argon reference bit for bit", _ {
		expect(reference_mismatches()).to_equal(std::size_t{0});
	});

	context("blocks that are not a lane multiple", _ {
		it("ramps across a 5-sample block, its tail included", _ {
			expect(mixBlock(0x20000000, 0x00800000, 5))
			    .to_equal(std::vector<int32_t>{289406975, -171966464, 51226431, -16777216, 134998472});
		});
		it("ramps down across a 7-sample block, its tail included", _ {
			expect(mixBlock(0x50000000, -0x00C00000, 7))
			    .to_equal(std::vector<int32_t>{681574399, -362807296, 104018737, -377487360, 299809946, 14967908,
			                                   -66584576});
		});
		it("matches a fresh VCA per block, each block starting where the last one's ramp ended", _ {
			expect(mixBlock(0x30000000, 0x00400000, 5))
			    .to_equal(std::vector<int32_t>{421527551, -236978176, 69420390, -142606336, 193225280});
			expect(mixBlock(0x30000000 + (5 * 0x00400000), 0x00400000, 7))
			    .to_equal(std::vector<int32_t>{432013311, -242221056, 70911698, -153092096, 198159755, 39393560,
			                                   -216006656});
		});
		it("advances a whole vector on a partial block", _ {
			Mono<Amplitude> vca{settings(0x20000000, 0x00800000)};
			std::vector<int32_t> out(kMix.begin(), kMix.end());
			vca.render_block(typed_view(std::span{kRaw}), typed_view(std::span{out}), typed_view(std::span{out}));
			const Amplitude::Coefficients& c = vca.coefficients();
			// Seven samples are two vector steps: the ramp stands two vectors' rise past its start
			const int32_t start = c.start.raw().to_array()[0];
			const int32_t rise = c.increment.raw().to_array()[0];
			expect(vca.state().amplitude.raw().to_array()[0]).to_equal(start + (2 * rise));
		});
		it("starts each block's ramp at the settings' amplitude", _ {
			Mono<Amplitude> vca{settings(0x30000000, 0x00400000)};
			std::vector<int32_t> first(kMix.begin(), kMix.end());
			std::vector<int32_t> second(kMix.begin(), kMix.end());
			vca.render_block(typed_view(std::span{kRaw}), typed_view(std::span{first}), typed_view(std::span{first}));
			vca.render_block(typed_view(std::span{kRaw}), typed_view(std::span{second}), typed_view(std::span{second}));
			expect(second).to_equal(first);
		});
	});
});
// clang-format on

DELUGE_SPEC(amplitude_spec, amplitude_vca)
