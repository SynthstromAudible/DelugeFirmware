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

// fp::SaturatingLoop: the layered drum's string loop, a line read at D through cubic_clip and written back with the
// input, and an inverted tap at D/2. It rings at fs/D across the voicing's range; the tap notches the even harmonics;
// near-unity loop gain sustains; full-scale input and full-range period jumps stay bounded and inside the line; a
// reused lane starts silent; NaN settings clamp; every Poly lane equals its Mono bit for bit; its output is pinned by
// digest.

#include "dsp/core/flush_to_zero.h"
#include "dsp/core/kernel.h"
#include "dsp/core/mono.h"
#include "dsp/core/poly_kernel.h"
#include "dsp/core/sample.h"
#include "dsp/float/delay/delay_line.h"
#include "dsp/float/physical/saturating_loop.h"

#include "float_kernel_records.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

#include "layered_drum_spec_helpers.h"
#include "macro_spec_helpers.h"
#include "support/matchers/value_matchers.h" // IWYU pragma: keep — host: use of undeclared identifier 'to_be_at_most'
#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;
using namespace deluge::dsp::test::layered_drum;
using fp::delay::Layout;
namespace macro = deluge::dsp::test::macro;

#pragma clang fp contract(off) reassociate(off) reciprocal(off)

namespace {

using Loop = fp::SaturatingLoop<Layout::CONTIGUOUS>;
static_assert(processor_kernel<Loop> && has_memory<Loop> && poly_kernel<Loop>);

constexpr uint32_t kLength = 4096;
constexpr f32 kFs = 48000.f;

/// One loop's line per lane of V.
template <class V>
struct Lines {
	std::vector<f32> line = std::vector<f32>(fp::delay::storage_size<Layout::CONTIGUOUS, V>(kLength), 0.f);
	[[nodiscard]] Loop::Memory memory() { return {.line = {.data = line.data(), .length = kLength}}; }
};

/// Settings at period @p d samples, gains @p loop and @p tap, gliding as the voicing does at 48 kHz.
[[nodiscard]] Loop::Settings settings(f32 d, f32 loop = 0.998f, f32 tap = -0.5f) {
	return {.frequency = 1.f / d,
	        .loop_gain = loop,
	        .tap_gain = tap,
	        .period_glide_samples = 7680.f,
	        .gain_glide_samples = 480.f,
	        .line_length = static_cast<f32>(kLength)};
}

/// @p x through a Mono loop with settings @p s, in blocks of @p block, over a line filled with @p garbage.
[[nodiscard]] std::vector<f32> run(const Loop::Settings& s, const std::vector<f32>& x, std::size_t block = 128,
                                   f32 garbage = 0.f) {
	Lines<f32> lines;
	std::ranges::fill(lines.line, garbage);
	Mono<Loop> mono{s};
	mono.set_memory(lines.memory());
	return process(mono, x, block);
}

/// A line of @p length samples (one lane, contiguous) with 64 sentinels on each side that no access may touch.
struct Fenced {
	static constexpr f32 kSentinel = 12345.f;
	std::vector<f32> storage;
	uint32_t length;
	explicit Fenced(uint32_t n)
	    : storage(fp::delay::storage_size<Layout::CONTIGUOUS, f32>(n) + 128, kSentinel), length(n) {
		std::fill(storage.begin() + 64, storage.end() - 64, 0.f);
	}
	[[nodiscard]] fp::delay::Line line() { return {.data = storage.data() + 64, .length = length}; }
	[[nodiscard]] bool fences_intact() const {
		return std::all_of(storage.begin(), storage.begin() + 64, [](f32 v) { return v == kSentinel; })
		       && std::all_of(storage.end() - 64, storage.end(), [](f32 v) { return v == kSentinel; });
	}
};

} // namespace

// clang-format off
// NOLINTNEXTLINE(cert-err58-cpp,cppcoreguidelines-avoid-non-const-global-variables)
describe float_saturating_loop_spec_body("fp::SaturatingLoop", ${
	fp::FlushToZero ftz;
#ifndef DSP_SPEC_ON_QEMU
	it("the loop rings at fs·frequency within 0.5 %", _ {
		for (const f32 d : {2400.f, 1001.2f, 480.f, 96.5f, 24.f}) {
			const auto y = run(settings(d), impulse(static_cast<std::size_t>(kFs)));
			const double f = peak_near(y, 1.0 / d, 0.2, 4800, 24000);
			expect(std::fabs((f * d) - 1.0)).to_be_less_than(0.005);
		}
	});
	it("tap_gain −0.5 notches the even harmonics", _ {
		// The tap reads the line half a period from the loop's read, so harmonic k gains g + tap·(−1)^k: the even ones
		// (g − |tap|) sit 20·log10((g + |tap|)/(g − |tap|)) below the odd, 9.5 dB at tap −0.5 and 16.9 dB at −0.75.
		constexpr f32 kD = 480.f;
		for (const f32 tap : {-0.5f, -0.75f}) {
			const auto y = run(settings(kD, 0.998f, tap), impulse(24000));
			const double h1 = level_db_near(y, 1.0 / kD, 4800, 9600);
			const double h2 = level_db_near(y, 2.0 / kD, 4800, 9600);
			const double h3 = level_db_near(y, 3.0 / kD, 4800, 9600);
			const double g = 0.998;
			const double expected = 20.0 * std::log10((g - tap) / (g + tap));
			expect(std::fabs((h1 - h2) - expected)).to_be_less_than(1.0);
			expect(std::fabs((h3 - h2) - expected)).to_be_less_than(1.0);
		}
	});
	it("t60_samples measures a known decay", _ {
		std::vector<f32> y(96000);
		for (std::size_t i = 0; i < y.size(); ++i) {
			// T60 = 1.5 s: the amplitude falls 60 dB (×1e-3) in 72000 samples.
			y[i] = static_cast<f32>(std::sin(0.05 * static_cast<double>(i)) * std::pow(1e-3, static_cast<double>(i) / 72000.0));
		}
		expect(std::fabs((t60_samples(y) / 72000.0) - 1.0)).to_be_less_than(0.02);
		std::vector<f32> held(96000);
		for (std::size_t i = 0; i < held.size(); ++i) {
			held[i] = static_cast<f32>(std::sin(0.05 * static_cast<double>(i)) * std::pow(1e-3, static_cast<double>(i) / 1.0e6));
		}
		expect(std::fabs((t60_samples(held) / 1.0e6) - 1.0)).to_be_less_than(0.05);
	});
	it("loop_gain 0.998 sustains past 5 s", _ {
		const auto y = run(settings(480.f), impulse(static_cast<std::size_t>(kFs) * 4));
		expect(t60_samples(y) / static_cast<double>(kFs)).to_be_greater_than(5.0);
	});
#endif
	it("held full-scale input stays within cubic_clip's range plus the input", _ {
		for (const f32 tap : {0.f, -0.5f, -1.f}) {
			std::vector<f32> x(96000, 1.f);
			std::fill(x.begin() + 48000, x.end(), -1.f);
			const auto y = run(settings(300.f, 1.f, tap), x);
			// |x| <= 0.875 and the tap reads input + x: |out| <= 0.875 + |tap|·(1 + 0.875).
			expect(macro::bounded(y, 0.875f + (std::fabs(tap) * 1.875f) + 1e-5f)).to_be_true();
		}
	});
	it("a full-range period jump stays bounded and in the line", _ {
		for (const f32 glide : {7680.f, 1.f}) {
			Lines<f32> lines;
			Loop::Settings s = settings(24.f, 1.f, -0.75f);
			s.period_glide_samples = glide;
			s.line_length = 2400.f + 8.f;
			Mono<Loop> mono{s};
			mono.set_memory(lines.memory());
			const auto x = noise(128, 4);
			for (const f32 d : {24.f, 2400.f, 24.f, 2400.f, 4.f, 1e9f}) {
				s.frequency = 1.f / d;
				mono.configure(s);
				const auto y = process(mono, x);
				expect(macro::bounded(y, 3.f)).to_be_true();
				to_be_at_most(expect(mono.state().period), 2400.f + 4.f);
				to_be_at_least(expect(mono.state().period), 4.f);
			}
		}
	});
	it("stays inside a line shorter than its settings promise", _ {
		for (const f32 glide : {7680.f, 1.f}) {
			Fenced line{8};
			Loop::Settings s = settings(1e9f, 1.f, -1.f);
			s.frequency = 1e-9f; // the longest period the settings allow: far past the line
			s.line_length = 1e9f;
			s.period_glide_samples = glide;
			Mono<Loop> mono{s};
			mono.set_memory({.line = line.line()});
			const auto y = process(mono, noise(4096, 5));
			expect(macro::bounded(y, 3.f)).to_be_true();
			expect(line.fences_intact()).to_be_true();
		}
	});
	it("never reads line memory it has not written", _ {
		const auto x = impulse(4096);
		expect(std::ranges::equal(run(settings(301.7f), x), run(settings(301.7f), x, 128, 1e6f))).to_be_true();
	});
	it("a reused lane starts silent", _ {
		expect(reused_lane_peak<Loop, Lines>(settings(2000.f, 1.f), settings(100.f, 1.f))).to_equal(0.f);
	});
	it("a NaN or infinite input sample is heard as silence, not latched", _ {
		auto x = noise(4096, 21);
		x[100] = std::numeric_limits<f32>::quiet_NaN();
		x[200] = std::numeric_limits<f32>::infinity();
		const auto y = run(settings(300.f, 1.f, -0.5f), x);
		expect(macro::bounded(y, 3.f)).to_be_true();
	});
	it("NaN settings clamp", _ {
		const f32 nan = std::numeric_limits<f32>::quiet_NaN();
		const Loop::Settings s{.frequency = nan, .loop_gain = nan, .tap_gain = nan, .period_glide_samples = nan,
		                       .gain_glide_samples = nan, .line_length = nan};
		expect(macro::bounded(run(s, noise(4096, 6)), 3.f)).to_be_true();
	});
	it("steps each Poly lane exactly as Mono", _ {
		expect_memory_lanes_equal_mono<Loop, 4, Lines>(
		    self,
		    [](std::size_t l, std::size_t b) {
			    Loop::Settings s = settings(30.f + (500.f * static_cast<f32>(l)) + (80.f * static_cast<f32>(b)), 0.99f,
			                                -0.25f * static_cast<f32>(l));
			    s.period_glide_samples = 50.f;
			    return s;
		    },
		    [](std::size_t l, std::size_t i) { return std::sin(0.013f * static_cast<f32>((l + 1) * i)); }, 64, 8);
	});
	it("matches its records", _ {
		Lines<f32> lines;
		Loop::Settings s = settings(97.3f, 0.995f, -0.6f);
		Mono<Loop> mono{s};
		mono.set_memory(lines.memory());
		const auto x = noise(512, 9);
		std::vector<f32> y = process(mono, x);
		s.frequency = 1.f / 150.f; // and a glide
		s.period_glide_samples = 300.f;
		mono.configure(s);
		const auto z = process(mono, x);
		y.insert(y.end(), z.begin(), z.end());
		expect(digest(y)).to_equal(records::kSaturatingLoop);
	});
});
// clang-format on

DELUGE_SPEC(float_saturating_loop_spec, float_saturating_loop_spec_body)
