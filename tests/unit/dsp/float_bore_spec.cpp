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

// fp::Bore: the layered drum's tube, a two-section waveguide with a saturating driven end, a low-passed Kelly–Lochbaum
// junction and an inverting two-pole far end. It rings at about 2·fs/D; it always decays; a lower far-end cutoff leaves
// fewer partials; full-scale input and full-range period jumps stay bounded and inside the lines; a reused lane starts
// silent; NaN settings clamp; every Poly lane equals its Mono bit for bit; its output is pinned by digest.

#include "dsp/core/flush_to_zero.h"
#include "dsp/core/kernel.h"
#include "dsp/core/mono.h"
#include "dsp/core/poly_kernel.h"
#include "dsp/core/sample.h"
#include "dsp/float/delay/delay_line.h"
#include "dsp/float/physical/bore.h"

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

using Bore = fp::Bore<Layout::CONTIGUOUS>;
static_assert(processor_kernel<Bore> && has_memory<Bore> && poly_kernel<Bore>);

constexpr uint32_t kA = 2048; ///< Section A's lines: D/2 up to 2040.
constexpr uint32_t kB = 1024; ///< Section B's lines: D/4.
constexpr f32 kFs = 48000.f;

/// One bore's four lines per lane of V.
template <class V>
struct Lines {
	std::vector<f32> a_fwd = std::vector<f32>(fp::delay::storage_size<Layout::CONTIGUOUS, V>(kA), 0.f);
	std::vector<f32> a_back = std::vector<f32>(fp::delay::storage_size<Layout::CONTIGUOUS, V>(kA), 0.f);
	std::vector<f32> b_fwd = std::vector<f32>(fp::delay::storage_size<Layout::CONTIGUOUS, V>(kB), 0.f);
	std::vector<f32> b_back = std::vector<f32>(fp::delay::storage_size<Layout::CONTIGUOUS, V>(kB), 0.f);
	[[nodiscard]] Bore::Memory memory() {
		return {.a_fwd = {.data = a_fwd.data(), .length = kA},
		        .a_back = {.data = a_back.data(), .length = kA},
		        .b_fwd = {.data = b_fwd.data(), .length = kB},
		        .b_back = {.data = b_back.data(), .length = kB}};
	}
	void fill(f32 x) {
		for (auto* v : {&a_fwd, &a_back, &b_fwd, &b_back}) {
			std::ranges::fill(*v, x);
		}
	}
};

/// The physical settings the voicing gives for BODY @p body (0…1) at 48 kHz, period @p d, reflection @p
/// reflection.
[[nodiscard]] Bore::Settings body_settings(f32 body, f32 d, f32 reflection = 0.993f) {
	const double b = body;
	const double r = 0.001 + (0.02 * (1.0 - b));
	const double omega = 343.0 * ((2.1393 / (0.01 + (0.49 * (1.0 - b)))) - 0.5);
	const double p = std::exp(-omega / kFs);
	return {.period = d,
	        .reflection = reflection,
	        .drive_pole = 0.767f,
	        .junction_pole = static_cast<f32>(std::exp(-(1.0 - r) * 343.0 / (2.0 * r) / kFs)),
	        .far_pole = static_cast<f32>(p),
	        .far_gain = static_cast<f32>(-0.9577 * (omega / kFs) * (omega / kFs) * p),
	        .glide_samples = 7680.f,
	        .line_length = static_cast<f32>(kA)};
}

/// @p x through a Mono bore with settings @p s, in blocks of @p block, over lines filled with @p garbage.
[[nodiscard]] std::vector<f32> run(const Bore::Settings& s, const std::vector<f32>& x, std::size_t block = 128,
                                   f32 garbage = 0.f) {
	Lines<f32> lines;
	lines.fill(garbage);
	Mono<Bore> mono{s};
	mono.set_memory(lines.memory());
	return process(mono, x, block);
}

/// The energy of @p y in [@p from, @p to).
[[nodiscard]] double energy(const std::vector<f32>& y, std::size_t from, std::size_t to) {
	double e = 0.0;
	for (std::size_t i = from; i < to; ++i) {
		e += static_cast<double>(y[i]) * static_cast<double>(y[i]);
	}
	return e;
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
describe float_bore_spec_body("fp::Bore", ${
	fp::FlushToZero ftz;
#ifndef DSP_SPEC_ON_QEMU
	it("the bore rings at about 2·fs/D", _ {
		// The tube's fundamental sits near 2·fs/D (about 2.07·fs/D across BODY).
		for (const f32 d : {480.f, 1200.f}) {
			for (const f32 body : {0.25f, 0.5f, 0.75f}) {
				const auto y = run(body_settings(body, d), impulse(24000));
				const double f = peak_near(y, 2.0 / d, 0.2, 2400, 19200);
				expect(std::fabs((f * d / 2.0) - 1.0)).to_be_less_than(0.03);
			}
		}
	});
	it("it always decays", _ {
		// Full reflection and the voicing's least losses at any rate up to 192 kHz (the driven end's 0.767 and the
		// junction's 0.846 at 48 kHz are 0.936 and 0.959 there; the far pole at the kernel's bound), the far end's gain
		// at its bound: down 60 dB within 4 s.
		Bore::Settings s{.period = 480.f, .reflection = 1.f, .drive_pole = 0.94f, .junction_pole = 0.96f,
		                 .far_pole = 1.f, .far_gain = -1.f, .glide_samples = 7680.f,
		                 .line_length = static_cast<f32>(kA)};
		std::vector<f32> x = noise(4800, 3);
		x.resize(static_cast<std::size_t>(kFs) * 5, 0.f);
		auto y = run(s, x);
		expect(macro::bounded(y, 100.f)).to_be_true();
		const double first = energy(y, 0, 4800);
		const double tail = energy(y, static_cast<std::size_t>(kFs) * 4 + 4800, static_cast<std::size_t>(kFs) * 5);
		expect(10.0 * std::log10((tail / first) + 1e-300)).to_be_less_than(-60.0);
		// Every pole at the kernel's bound: slower (a T60 near a minute), but falling and bounded.
		s.drive_pole = 1.f;
		s.junction_pole = 1.f;
		y = run(s, x);
		expect(macro::bounded(y, 100.f)).to_be_true();
		const auto second = [&](std::size_t k) {
			return energy(y, static_cast<std::size_t>(kFs) * k, static_cast<std::size_t>(kFs) * (k + 1));
		};
		expect(second(4)).to_be_less_than(second(2));
		expect(second(2)).to_be_less_than(second(1));
	});
	it("a lower far-end cutoff (a higher far_pole) leaves fewer partials", _ {
		// The far end's DC reflection held at −0.9, so only its cutoff moves, and kept above the fundamental (200 Hz):
		// below it (p 0.98, 154 Hz) the far end reflects nothing of the bore's series and section A rings on its own.
		constexpr f32 kD = 480.f;
		double last = 1e300;
		for (const f32 p : {0.5f, 0.8f, 0.9f, 0.95f}) {
			Bore::Settings s = body_settings(0.5f, kD);
			s.far_pole = p;
			s.far_gain = -0.9f * (1.f - p) * (1.f - p);
			const auto y = run(s, impulse(24000));
			double above = 0.0;
			double all = 0.0;
			for (int k = 1; k <= 20; ++k) {
				const double level = std::pow(10.0, level_db_near(y, 2.0 * k / kD, 2400, 9600) / 10.0);
				all += level;
				above += k > 4 ? level : 0.0;
			}
			expect(above / all).to_be_less_than(last);
			last = above / all;
		}
	});
#endif
	it("held full-scale input stays bounded and decays after", _ {
		std::vector<f32> x(96000, 1.f);
		std::fill(x.begin() + 48000, x.end(), -1.f);
		x.resize(96000 + 192000, 0.f);
		const auto y = run(body_settings(1.f, 480.f, 0.99f), x);
		expect(macro::bounded(y, 20.f)).to_be_true();
		const double held = energy(y, 90000, 96000);
		const double after = energy(y, 96000 + 186000, 96000 + 192000);
		expect(10.0 * std::log10((after / held) + 1e-300)).to_be_less_than(-60.0);
	});
	it("a full-range period jump stays bounded and in the line", _ {
		for (const f32 glide : {7680.f, 1.f}) {
			Lines<f32> lines;
			Bore::Settings s = body_settings(0.7f, 24.f, 1.f);
			s.glide_samples = glide;
			s.line_length = 1208.f; // D up to 2·(1208 − 4) = 2408
			Mono<Bore> mono{s};
			mono.set_memory(lines.memory());
			const auto x = noise(128, 4);
			for (const f32 d : {24.f, 2400.f, 24.f, 2400.f, 8.f, 1e9f}) {
				s.period = d;
				mono.configure(s);
				const auto y = process(mono, x);
				expect(macro::bounded(y, 20.f)).to_be_true();
				to_be_at_most(expect(mono.state().period), 2408.f);
				to_be_at_least(expect(mono.state().period), 8.f);
			}
		}
	});
	it("stays inside lines shorter than its settings promise", _ {
		for (const f32 glide : {7680.f, 1.f}) {
			Fenced a_fwd{16}, a_back{16}, b_fwd{8}, b_back{8};
			Bore::Settings s = body_settings(0.5f, 1e9f, 1.f);
			s.line_length = 1e9f;
			s.glide_samples = glide;
			Mono<Bore> mono{s};
			mono.set_memory({.a_fwd = a_fwd.line(), .a_back = a_back.line(), .b_fwd = b_fwd.line(), .b_back = b_back.line()});
			const auto y = process(mono, noise(4096, 5));
			expect(macro::bounded(y, 20.f)).to_be_true();
			expect(a_fwd.fences_intact()).to_be_true();
			expect(a_back.fences_intact()).to_be_true();
			expect(b_fwd.fences_intact()).to_be_true();
			expect(b_back.fences_intact()).to_be_true();
		}
	});
	it("never reads line memory it has not written", _ {
		const auto x = impulse(4096);
		expect(std::ranges::equal(run(body_settings(0.5f, 777.7f), x), run(body_settings(0.5f, 777.7f), x, 128, 1e6f)))
		    .to_be_true();
	});
	it("a reused lane starts silent", _ {
		expect(reused_lane_peak<Bore, Lines>(body_settings(0.5f, 2000.f, 1.f), body_settings(0.5f, 100.f, 1.f)))
		    .to_equal(0.f);
	});
	it("a NaN or infinite input sample is heard as silence, not latched", _ {
		auto x = noise(4096, 21);
		x[100] = std::numeric_limits<f32>::quiet_NaN();
		x[200] = std::numeric_limits<f32>::infinity();
		const auto y = run(body_settings(0.5f, 480.f, 0.99f), x);
		expect(macro::bounded(y, 20.f)).to_be_true();
	});
	it("NaN settings clamp", _ {
		const f32 nan = std::numeric_limits<f32>::quiet_NaN();
		const Bore::Settings s{.period = nan, .reflection = nan, .drive_pole = nan, .junction_pole = nan,
		                       .far_pole = nan, .far_gain = nan, .glide_samples = nan, .line_length = nan};
		expect(macro::bounded(run(s, noise(4096, 6)), 100.f)).to_be_true();
	});
	it("steps each Poly lane exactly as Mono", _ {
		expect_memory_lanes_equal_mono<Bore, 4, Lines>(
		    self,
		    [](std::size_t l, std::size_t b) {
			    Bore::Settings s = body_settings(0.25f * static_cast<f32>(l), 30.f + (700.f * static_cast<f32>(l))
			                                                                     + (90.f * static_cast<f32>(b)));
			    s.glide_samples = 40.f;
			    return s;
		    },
		    [](std::size_t l, std::size_t i) { return std::sin(0.017f * static_cast<f32>((l + 1) * i)); }, 64, 8);
	});
	it("matches its records", _ {
		Lines<f32> lines;
		Bore::Settings s = body_settings(0.6f, 301.3f);
		Mono<Bore> mono{s};
		mono.set_memory(lines.memory());
		const auto x = noise(512, 9);
		std::vector<f32> y = process(mono, x);
		s.period = 450.f; // and a glide
		s.glide_samples = 300.f;
		mono.configure(s);
		const auto z = process(mono, x);
		y.insert(y.end(), z.begin(), z.end());
		expect(digest(y)).to_equal(records::kBore);
	});
});
// clang-format on

DELUGE_SPEC(float_bore_spec, float_bore_spec_body)
