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

// The vmla experiment: whether ARMv7's VMLA.F32 (NEON q and d forms, and the VFP scalar form), which multiplies and
// then adds with a rounding after each, equals a + b·c written out, bit for bit, under the device's FPSCR (round to
// nearest, flush-to-zero, default NaN). If it does, mul_add's unfused path could emit it and save an instruction per
// multiply-add without changing a record. Every combination of the special values (±0, ±denormal, ±1, ±max, ±inf, NaN
// and a few products that overflow or flush), then 4·10^6 seeded random triples per form (1.6·10^7 lane triples for
// the q form). Run under qemu, which implements VMLA by the ARM ARM's pseudocode; the same check found no mismatch on
// the A9 (a9_dsp_performance.md, § vmla).

#include <arm_neon.h>
#include <array>
#include <bit>
#include <cppspec.hpp>
#include <cstdint>
#include <cstdio>
#include <random>

namespace {

// The written-out form, rounded as written.
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
[[gnu::noinline]] float reference(float a, float b, float c) {
	return a + (b * c);
}

[[gnu::noinline]] float vfp_vmla(float a, float b, float c) {
	asm volatile("vmla.f32 %0, %1, %2" : "+t"(a) : "t"(b), "t"(c));
	return a;
}

[[gnu::noinline]] float32x2_t d_vmla(float32x2_t a, float32x2_t b, float32x2_t c) {
	asm volatile("vmla.f32 %P0, %P1, %P2" : "+w"(a) : "w"(b), "w"(c));
	return a;
}

[[gnu::noinline]] float32x4_t q_vmla(float32x4_t a, float32x4_t b, float32x4_t c) {
	asm volatile("vmla.f32 %q0, %q1, %q2" : "+w"(a) : "w"(b), "w"(c));
	return a;
}

/// The device's FPSCR for the scope: flush-to-zero (bit 24) and default NaN (bit 25), round to nearest.
class DeviceFpscr {
public:
	DeviceFpscr() : saved_{__builtin_arm_get_fpscr()} {
		__builtin_arm_set_fpscr((saved_ | (1U << 24U) | (1U << 25U)) & ~(3U << 22U));
	}
	~DeviceFpscr() { __builtin_arm_set_fpscr(saved_); }
	DeviceFpscr(const DeviceFpscr&) = delete;
	DeviceFpscr& operator=(const DeviceFpscr&) = delete;
	DeviceFpscr(DeviceFpscr&&) = delete;
	DeviceFpscr& operator=(DeviceFpscr&&) = delete;

private:
	uint32_t saved_;
};

uint64_t g_reported = 0;

[[nodiscard]] bool same(const char* form, float a, float b, float c, float got) {
	const float want = reference(a, b, c);
	if (std::bit_cast<uint32_t>(got) == std::bit_cast<uint32_t>(want)) {
		return true;
	}
	if (g_reported < 10) {
		++g_reported;
		printf("  mismatch %s a=0x%08x b=0x%08x c=0x%08x vmla=0x%08x a+b*c=0x%08x\n", form, std::bit_cast<uint32_t>(a),
		       std::bit_cast<uint32_t>(b), std::bit_cast<uint32_t>(c), std::bit_cast<uint32_t>(got),
		       std::bit_cast<uint32_t>(want));
	}
	return false;
}

constexpr std::array<uint32_t, 16> kSpecials{
    0x00000000U, 0x80000000U, // ±0
    0x00000001U, 0x807fffffU, // ±denormal
    0x3f800000U, 0xbf800000U, // ±1
    0x7f7fffffU, 0xff7fffffU, // ±max
    0x7f800000U, 0xff800000U, // ±inf
    0x7fc00000U, 0xffc00123U, // NaNs
    0x1f800000U, 0x20000000U, // products near the flush edge
    0x5f800000U, 0x00800000U, // products that overflow; the smallest normal
};

[[nodiscard]] uint64_t mismatches() {
	const DeviceFpscr fpscr;
	uint64_t fails = 0;
	const auto all = [&](float a, float b, float c) {
		fails += same("vfp", a, b, c, vfp_vmla(a, b, c)) ? 0 : 1;
		const float32x2_t d = d_vmla(vdup_n_f32(a), vdup_n_f32(b), vdup_n_f32(c));
		fails += same("d", a, b, c, vget_lane_f32(d, 1)) ? 0 : 1;
		const float32x4_t q = q_vmla(vdupq_n_f32(a), vdupq_n_f32(b), vdupq_n_f32(c));
		fails += same("q", a, b, c, vgetq_lane_f32(q, 3)) ? 0 : 1;
	};
	for (const uint32_t a : kSpecials) {
		for (const uint32_t b : kSpecials) {
			for (const uint32_t c : kSpecials) {
				all(std::bit_cast<float>(a), std::bit_cast<float>(b), std::bit_cast<float>(c));
			}
		}
	}
	std::mt19937 rng{11};
	for (uint32_t i = 0; i < 4'000'000U; ++i) {
		std::array<float, 4> a{};
		std::array<float, 4> b{};
		std::array<float, 4> c{};
		for (std::size_t l = 0; l < 4; ++l) {
			// Half the triples random bits, half products near a's scale so the sum cancels.
			a[l] = std::bit_cast<float>(static_cast<uint32_t>(rng()));
			b[l] = std::bit_cast<float>(static_cast<uint32_t>(rng()));
			c[l] = std::bit_cast<float>(static_cast<uint32_t>(rng()));
			if ((i & 1U) == 1U) {
				const uint32_t ea = (std::bit_cast<uint32_t>(a[l]) >> 23U) & 0xffU;
				const uint32_t eb = (std::bit_cast<uint32_t>(b[l]) >> 23U) & 0xffU;
				const uint32_t ec = (ea + 127U - eb + (rng() % 3U)) & 0xffU;
				c[l] = std::bit_cast<float>((std::bit_cast<uint32_t>(c[l]) & 0x807fffffU) | (ec << 23U));
			}
		}
		const float32x4_t q = q_vmla(vld1q_f32(a.data()), vld1q_f32(b.data()), vld1q_f32(c.data()));
		std::array<float, 4> qr{};
		vst1q_f32(qr.data(), q);
		const float32x2_t d = d_vmla(vld1_f32(a.data()), vld1_f32(b.data()), vld1_f32(c.data()));
		for (std::size_t l = 0; l < 4; ++l) {
			fails += same("q", a[l], b[l], c[l], qr[l]) ? 0 : 1;
		}
		fails += same("d", a[0], b[0], c[0], vget_lane_f32(d, 0)) ? 0 : 1;
		fails += same("d", a[1], b[1], c[1], vget_lane_f32(d, 1)) ? 0 : 1;
		fails += same("vfp", a[2], b[2], c[2], vfp_vmla(a[2], b[2], c[2])) ? 0 : 1;
	}
	return fails;
}

} // namespace

// clang-format off
describe vmla_parity("vmla.f32 against a + b·c", ${
	it("vmla.f32 equals a + b·c in the q, d and VFP forms", _ {
		expect(mismatches()).to_equal(static_cast<uint64_t>(0));
	});
});
// clang-format on

CPPSPEC_SPEC(vmla_parity);
