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

// fp::FeedbackComb: y = x + g·y[n − D] over an owner-held line, D gliding. Its peaks sit on the harmonics of fs/D; with
// no feedback it passes its input; the delay glides with its time constant; a reused lane starts silent; NaN settings
// clamp; every Poly lane equals its Mono bit for bit; its output is pinned by digest.

#include "dsp/core/flush_to_zero.h"
#include "dsp/core/kernel.h"
#include "dsp/core/mono.h"
#include "dsp/core/poly.h"
#include "dsp/core/poly_kernel.h"
#include "dsp/core/sample.h"
#include "dsp/float/delay/delay_line.h"
#include "dsp/float/physical/feedback_comb.h"

#include "float_kernel_records.h"
#include "spectrum.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

#include "layered_drum_spec_helpers.h"
#include "macro_spec_helpers.h"
#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;
using namespace deluge::dsp::test::layered_drum;
using fp::delay::Layout;
namespace spectrum = deluge::dsp::test::spectrum;
namespace macro = deluge::dsp::test::macro;

#pragma clang fp contract(off) reassociate(off) reciprocal(off)

namespace {

using Comb = fp::FeedbackComb<Layout::CONTIGUOUS>;
static_assert(processor_kernel<Comb> && has_memory<Comb> && poly_kernel<Comb>);

constexpr uint32_t kLength = 256;

/// One comb's line per lane of V.
template <class V>
struct Lines {
	std::vector<f32> line = std::vector<f32>(fp::delay::storage_size<Layout::CONTIGUOUS, V>(kLength), 0.f);
	[[nodiscard]] Comb::Memory memory() { return {.line = {.data = line.data(), .length = kLength}}; }
};

/// @p x through a Mono comb with settings @p s, in blocks of @p block, over lines filled with @p garbage.
[[nodiscard]] std::vector<f32> run(const Comb::Settings& s, const std::vector<f32>& x, std::size_t block = 128,
                                   f32 garbage = 0.f) {
	Lines<f32> lines;
	std::ranges::fill(lines.line, garbage);
	Mono<Comb> mono{s};
	mono.set_memory(lines.memory());
	return process(mono, x, block);
}

[[nodiscard]] Comb::Settings settings(f32 delay, f32 feedback) {
	return {.delay = delay, .feedback = feedback, .glide_samples = 480.f, .line_length = static_cast<f32>(kLength)};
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
describe float_feedback_comb_spec_body("fp::FeedbackComb", ${
	fp::FlushToZero ftz;
#ifndef DSP_SPEC_ON_QEMU
	it("peaks sit at multiples of fs/delay", _ {
		constexpr std::size_t kN = 4096;
		// The impulse response, the comb's transfer function exactly (a noise spectrum scatters each peak by tens of Hz).
		const auto y = run(settings(100.f, 0.9f), impulse(kN));
		const std::vector<double> m = spectrum::magnitude_spectrum(y);
		const double fs = 48000.0;
		for (int k = 1; k <= 5; ++k) {
			const double expected = k * fs / 100.0;
			const double hz = spectrum::peak_hz_between(m, fs, expected - 150.0, expected + 150.0);
			expect(std::fabs(hz - expected)).to_be_less_than(fs / static_cast<double>(kN));
		}
	});
#endif
	it("feedback 0 passes the input", _ {
		const auto x = noise(1000, 2);
		const auto y = run(settings(37.5f, 0.f), x);
		bool same = true;
		for (std::size_t i = 0; i < x.size(); ++i) {
			same = same && bits(x[i]) == bits(y[i]);
		}
		expect(same).to_be_true();
	});
	it("the delay glides with time constant glide_samples", _ {
		// The per-block glide: each block steps (target − value)/τ per sample. Its time constant is τ when the
		// block is short beside τ, as here (32 against 4800).
		Lines<f32> lines;
		Comb::Settings s = settings(50.f, 0.5f);
		s.glide_samples = 4800.f;
		Mono<Comb> mono{s};
		mono.set_memory(lines.memory());
		static_cast<void>(process(mono, noise(256, 3), 32)); // written into, so not fresh
		expect(mono.state().delay).to_equal(50.f);
		s.delay = 150.f;
		mono.configure(s);
		static_cast<void>(process(mono, noise(4800, 4), 32));
		const double moved = (static_cast<double>(mono.state().delay) - 50.0) / 100.0;
		expect(std::fabs(moved - (1.0 - std::exp(-1.0))) / (1.0 - std::exp(-1.0))).to_be_less_than(0.01);
	});
	it("a fresh lane starts at its delay, not gliding to it", _ {
		Lines<f32> lines;
		Mono<Comb> mono{settings(120.f, 0.5f)};
		mono.set_memory(lines.memory());
		static_cast<void>(process(mono, noise(64, 3)));
		expect(mono.state().delay).to_equal(120.f);
	});
	it("reads the first pass of a fractional delay from the tap it has written", _ {
		// At delay 10.5 the impulse first returns half on sample 10 (the older tap not yet written) and half on 11.
		const auto y = run(settings(10.5f, 0.8f), impulse(64), 128, 1e6f);
		expect(y[9]).to_equal(0.f);
		expect(y[10]).to_equal(0.8f * 0.5f);
		expect(y[11]).to_equal(0.8f * 0.5f);
	});
	it("never reads line memory it has not written", _ {
		const auto x = impulse(1024);
		const auto clean = run(settings(100.f, 0.9f), x);
		const auto dirty = run(settings(100.f, 0.9f), x, 128, 1e6f);
		expect(std::ranges::equal(clean, dirty)).to_be_true();
	});
	it("a reused lane starts silent", _ {
		expect(reused_lane_peak<Comb, Lines>(settings(200.f, 0.99f), settings(30.f, 0.99f))).to_equal(0.f);
	});
	it("holds a delay beyond the given line inside it", _ {
		Comb::Settings s = settings(1e6f, 0.9f);
		s.line_length = 1e9f;
		const auto y = run(s, noise(4096, 5));
		expect(macro::bounded(y, 20.f)).to_be_true();
	});
	it("stays inside a line shorter than its settings promise", _ {
		Fenced line{8};
		Comb::Settings s = settings(1e6f, 0.9f);
		s.line_length = 1e9f;
		Mono<Comb> mono{s};
		mono.set_memory({.line = line.line()});
		const auto y = process(mono, noise(4096, 5));
		expect(macro::bounded(y, 20.f)).to_be_true();
		expect(line.fences_intact()).to_be_true();
	});
	it("a NaN or infinite input sample is heard as silence, not latched", _ {
		auto x = noise(4096, 21);
		x[100] = std::numeric_limits<f32>::quiet_NaN();
		x[200] = std::numeric_limits<f32>::infinity();
		const auto y = run(settings(100.f, 0.9f), x);
		expect(macro::bounded(y, 20.f)).to_be_true();
	});
	it("NaN settings clamp", _ {
		const f32 nan = std::numeric_limits<f32>::quiet_NaN();
		const Comb::Settings s{.delay = nan, .feedback = nan, .glide_samples = nan, .line_length = nan};
		const auto y = run(s, noise(4096, 6));
		expect(macro::bounded(y, 1e4f)).to_be_true();
	});
	it("steps each Poly lane exactly as Mono", _ {
		expect_memory_lanes_equal_mono<Comb, 4, Lines>(
		    self,
		    [](std::size_t l, std::size_t b) {
			    return settings(10.f + (37.3f * static_cast<f32>(l)) + (11.f * static_cast<f32>(b)),
			                    -0.9f + (0.55f * static_cast<f32>(l)));
		    },
		    [](std::size_t l, std::size_t i) { return std::sin(0.01f * static_cast<f32>((l + 1) * i)); }, 64, 6);
		expect_memory_lanes_equal_mono<Comb, 2, Lines>(
		    self, [](std::size_t l, std::size_t /*b*/) { return settings(3.f + static_cast<f32>(l), 0.7f); },
		    [](std::size_t l, std::size_t i) { return i == l ? 1.f : 0.f; }, 37, 5);
	});
	it("matches its records", _ {
		Comb::Settings s = settings(73.25f, 0.85f);
		const auto x = noise(512, 9);
		std::vector<f32> y = run(s, x);
		s.delay = 140.f; // and a glide
		Lines<f32> lines;
		Mono<Comb> mono{settings(73.25f, 0.85f)};
		mono.set_memory(lines.memory());
		y = process(mono, x);
		mono.configure(s);
		const auto z = process(mono, x);
		y.insert(y.end(), z.begin(), z.end());
		expect(digest(y)).to_equal(records::kFeedbackComb);
	});
});
// clang-format on

DELUGE_SPEC(float_feedback_comb_spec, float_feedback_comb_spec_body)
