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

// recip_estimate and recip_step, the scalar emulations of ARM's VRECPE.F32 and VRECPS.F32 that hosts run, against the
// instructions themselves on the A9's NEON (qemu here), bit for bit, so that a host and the device take one reciprocal.
//
// The estimate reads only the sign, the exponent and the top eight mantissa bits (ARM's FPRecipEstimate), so the sweep
// takes every sign and exponent (512) × every top-eight-bit pattern (256) × 64 low-bit patterns (0, all ones, and 62
// seeded), 8.4 M inputs, plus the special values; not all 2^32 patterns, which qemu would take minutes over. The step
// is checked over 10^7 seeded bit-pattern pairs (every class: NaN, ±inf, ±0, denormals, products that underflow) and
// the pairs a reciprocal's refinement makes, (x, estimate(x)).

#include "dsp/core/recip_estimate.h"

#include <arm_neon.h>
#include <bit>
#include <cppspec.hpp>
#include <cstdint>
#include <cstdio>
#include <random>

namespace {

uint64_t g_reported = 0;

[[nodiscard]] uint32_t hw_estimate(uint32_t x) {
	return std::bit_cast<uint32_t>(vget_lane_f32(vrecpe_f32(vdup_n_f32(std::bit_cast<float>(x))), 0));
}

[[nodiscard]] uint32_t hw_step(uint32_t a, uint32_t b) {
	return std::bit_cast<uint32_t>(
	    vget_lane_f32(vrecps_f32(vdup_n_f32(std::bit_cast<float>(a)), vdup_n_f32(std::bit_cast<float>(b))), 0));
}

[[nodiscard]] uint32_t hw_rsqrt_estimate(uint32_t x) {
	return std::bit_cast<uint32_t>(vget_lane_f32(vrsqrte_f32(vdup_n_f32(std::bit_cast<float>(x))), 0));
}

[[nodiscard]] uint32_t hw_rsqrt_step(uint32_t a, uint32_t b) {
	return std::bit_cast<uint32_t>(
	    vget_lane_f32(vrsqrts_f32(vdup_n_f32(std::bit_cast<float>(a)), vdup_n_f32(std::bit_cast<float>(b))), 0));
}

[[nodiscard]] bool check(const char* what, uint32_t a, uint32_t b, uint32_t got, uint32_t want) {
	if (got == want) {
		return true;
	}
	if (g_reported < 20) {
		++g_reported;
		printf("  mismatch %s a=0x%08x b=0x%08x emulated=0x%08x hardware=0x%08x\n", what, a, b, got, want);
	}
	return false;
}

[[nodiscard]] uint64_t estimate_mismatches() {
	uint64_t fails = 0;
	std::mt19937 rng{1};
	for (uint32_t sign_exponent = 0; sign_exponent < 512; ++sign_exponent) {
		for (uint32_t top = 0; top < 256; ++top) {
			for (uint32_t k = 0; k < 64; ++k) {
				const uint32_t low = k == 0 ? 0U : (k == 1 ? 0x7fffU : (rng() & 0x7fffU));
				const uint32_t x = (sign_exponent << 23) | (top << 15) | low;
				const uint32_t got = std::bit_cast<uint32_t>(deluge::dsp::recip_estimate(std::bit_cast<float>(x)));
				fails += check("estimate", x, 0, got, hw_estimate(x)) ? 0 : 1;
			}
		}
	}
	return fails;
}

[[nodiscard]] uint64_t step_mismatches() {
	uint64_t fails = 0;
	std::mt19937 rng{2};
	constexpr uint32_t kSpecials[] = {0x00000000U, 0x80000000U, 0x00000001U, 0x807fffffU, 0x00800000U, 0x7f800000U,
	                                  0xff800000U, 0x7fc00000U, 0xffc00001U, 0x7f800001U, 0x3f800000U, 0x40000000U,
	                                  0x7f7fffffU, 0xff7fffffU, 0x1f800000U, 0x20000000U, 0x1fffffffU};
	for (const uint32_t a : kSpecials) {
		for (const uint32_t b : kSpecials) {
			const uint32_t got =
			    std::bit_cast<uint32_t>(deluge::dsp::recip_step(std::bit_cast<float>(a), std::bit_cast<float>(b)));
			fails += check("step", a, b, got, hw_step(a, b)) ? 0 : 1;
		}
	}
	for (uint32_t i = 0; i < 10'000'000U; ++i) {
		uint32_t a = rng();
		uint32_t b = rng();
		if (i % 2 == 1) {
			// The pairs a refinement makes: x and its estimate.
			b = hw_estimate(a);
		}
		else if (i % 4 == 0) {
			// Exponents near each other's negation, so the product lands near 1 and near the underflow edge.
			b = (b & 0x807fffffU) | ((253U - ((a >> 23) & 0xffU) + (rng() % 5)) & 0xffU) << 23;
		}
		const uint32_t got =
		    std::bit_cast<uint32_t>(deluge::dsp::recip_step(std::bit_cast<float>(a), std::bit_cast<float>(b)));
		fails += check("step", a, b, got, hw_step(a, b)) ? 0 : 1;
	}
	return fails;
}

[[nodiscard]] uint64_t rsqrt_estimate_mismatches() {
	uint64_t fails = 0;
	std::mt19937 rng{3};
	for (uint32_t sign_exponent = 0; sign_exponent < 512; ++sign_exponent) {
		for (uint32_t top = 0; top < 256; ++top) {
			for (uint32_t k = 0; k < 64; ++k) {
				const uint32_t low = k == 0 ? 0U : (k == 1 ? 0x7fffU : (rng() & 0x7fffU));
				const uint32_t x = (sign_exponent << 23) | (top << 15) | low;
				const uint32_t got = std::bit_cast<uint32_t>(deluge::dsp::rsqrt_estimate(std::bit_cast<float>(x)));
				fails += check("rsqrt estimate", x, 0, got, hw_rsqrt_estimate(x)) ? 0 : 1;
			}
		}
	}
	return fails;
}

[[nodiscard]] uint64_t rsqrt_step_mismatches() {
	uint64_t fails = 0;
	std::mt19937 rng{4};
	constexpr uint32_t kSpecials[] = {0x00000000U, 0x80000000U, 0x00000001U, 0x807fffffU, 0x00800000U, 0x7f800000U,
	                                  0xff800000U, 0x7fc00000U, 0xffc00001U, 0x7f800001U, 0x3f800000U, 0x40000000U,
	                                  0x7f7fffffU, 0xff7fffffU, 0x1f800000U, 0x20000000U, 0x1fffffffU, 0x40400000U};
	for (const uint32_t a : kSpecials) {
		for (const uint32_t b : kSpecials) {
			const uint32_t got =
			    std::bit_cast<uint32_t>(deluge::dsp::rsqrt_step(std::bit_cast<float>(a), std::bit_cast<float>(b)));
			fails += check("rsqrt step", a, b, got, hw_rsqrt_step(a, b)) ? 0 : 1;
		}
	}
	for (uint32_t i = 0; i < 10'000'000U; ++i) {
		uint32_t a = rng();
		uint32_t b = rng();
		if (i % 2 == 1) {
			// The pairs a refinement makes: x·e and e, so the product lands near 1 and (3 − p)/2 near 1.
			const uint32_t x = a & 0x7fffffffU;
			const uint32_t e = hw_rsqrt_estimate(x);
			a = std::bit_cast<uint32_t>(std::bit_cast<float>(x) * std::bit_cast<float>(e));
			b = e;
		}
		else if (i % 4 == 0) {
			// Exponents near each other's negation, so the product lands near 1 and near the underflow edge.
			b = (b & 0x807fffffU) | ((253U - ((a >> 23) & 0xffU) + (rng() % 5)) & 0xffU) << 23;
		}
		const uint32_t got =
		    std::bit_cast<uint32_t>(deluge::dsp::rsqrt_step(std::bit_cast<float>(a), std::bit_cast<float>(b)));
		fails += check("rsqrt step", a, b, got, hw_rsqrt_step(a, b)) ? 0 : 1;
	}
	return fails;
}

} // namespace

// clang-format off
describe recip_estimate_neon_parity("recip_estimate and recip_step on NEON", ${
	it("recip_estimate equals vrecpe for every sign, exponent and estimate-table input", _ {
		expect(estimate_mismatches()).to_equal(static_cast<uint64_t>(0));
	});
	it("recip_step equals vrecps over special values and 10^7 seeded pairs", _ {
		expect(step_mismatches()).to_equal(static_cast<uint64_t>(0));
	});
	it("rsqrt_estimate equals vrsqrte for every sign, exponent and estimate-table input", _ {
		expect(rsqrt_estimate_mismatches()).to_equal(static_cast<uint64_t>(0));
	});
	it("rsqrt_step equals vrsqrts over special values and 10^7 seeded pairs", _ {
		expect(rsqrt_step_mismatches()).to_equal(static_cast<uint64_t>(0));
	});
});
// clang-format on

CPPSPEC_SPEC(recip_estimate_neon_parity);
