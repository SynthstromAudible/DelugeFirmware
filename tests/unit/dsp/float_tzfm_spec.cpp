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

// fp::TzfmOscillator: a sine or band-limited saw whose phase accumulates a linear-FM input, through zero. At depth 0 it
// is the plain oscillator; sine FM puts its sidebands at Bessel levels; the depth is limited so the instantaneous
// frequency stays below Nyquist; a phase running backwards stays as band-limited as forwards; extreme depth stays
// finite; reset(offset) zeroes the phase on its sample; NaN settings clamp; every Poly lane equals its Mono bit for
// bit; its output is pinned by digest.

#include "dsp/core/flush_to_zero.h"
#include "dsp/core/kernel.h"
#include "dsp/core/mono.h"
#include "dsp/core/poly_kernel.h"
#include "dsp/core/sample.h"
#include "dsp/float/osc/saw_bands.h"
#include "dsp/float/osc/table_oscillator.h"
#include "dsp/float/osc/tzfm_oscillator.h"

#include "float_kernel_records.h"
#include "spectrum.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numbers>
#include <random>
#include <vector>

#include "layered_drum_spec_helpers.h"
#include "macro_spec_helpers.h"
#include "support/matchers/value_matchers.h" // IWYU pragma: keep — host: use of undeclared identifier 'to_be_at_least'
#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;
using namespace deluge::dsp::test::layered_drum;
namespace macro = deluge::dsp::test::macro;
namespace spectrum = deluge::dsp::test::spectrum;

#pragma clang fp contract(off) reassociate(off) reciprocal(off)

namespace {

using Tzfm = fp::TzfmOscillator;
using Mode = Tzfm::Mode;
static_assert(processor_kernel<Tzfm> && poly_kernel<Tzfm>);

/// @p m through a Mono oscillator in mode @p mode at @p frequency and @p depth, in blocks of @p block.
[[nodiscard]] std::vector<f32> run(Mode mode, f32 frequency, f32 depth, const std::vector<f32>& m,
                                   std::size_t block = 128) {
	Mono<Tzfm> mono{Tzfm::Settings{.frequency = frequency, .depth = depth, .mode = mode}};
	return process(mono, m, block);
}

/// The FM depth giving index β (radians) for a sine modulator at @p fm cycles per sample: the phase sums depth·m, so
/// its deviation is depth/(2·sin(π·fm)) cycles.
[[nodiscard]] double depth_for_index(double beta, double fm) {
	return beta * std::sin(std::numbers::pi * fm) / std::numbers::pi;
}

} // namespace

// clang-format off
// NOLINTNEXTLINE(cert-err58-cpp,cppcoreguidelines-avoid-non-const-global-variables)
describe float_tzfm_spec_body("fp::TzfmOscillator", ${
	fp::build_saw_bands();
	fp::FlushToZero ftz;

	it("depth 0 is the plain oscillator", _ {
		const std::vector<f32> m = noise(4096, 1);
		const auto sine = run(Mode::SINE, 0.0123f, 0.f, m);
		f32 phase = 0.f;
		f32 worst = 0.f;
		for (const f32 y : sine) {
			worst = std::max(worst, std::fabs(y - static_cast<f32>(std::sin(2.0 * std::numbers::pi * phase))));
			phase = phase + 0.0123f;
			phase = phase >= 1.f ? phase - 1.f : phase;
		}
		expect(worst).to_be_less_than(2e-6f);
		const auto saw = run(Mode::SAW, 0.0123f, 0.f, m);
		Mono<fp::TableOscillator> table{fp::TableOscillator::Settings{.frequency = 0.0123f}};
		const auto rising = macro::render(table, saw.size());
		bool falling = true;
		for (std::size_t i = 0; i < saw.size(); ++i) {
			falling = falling && bits(saw[i]) == bits(0.f - rising[i]);
		}
		expect(falling).to_be_true();
	});
#ifndef DSP_SPEC_ON_QEMU
	it("sine FM sidebands follow Bessel levels", _ {
		constexpr double kCarrier = 0.05;
		constexpr double kModulator = 0.01;
		constexpr double kBeta = 2.0;
		std::vector<f32> m(65536);
		for (std::size_t i = 0; i < m.size(); ++i) {
			m[i] = static_cast<f32>(std::sin(2.0 * std::numbers::pi * kModulator * static_cast<double>(i)));
		}
		const auto y = run(Mode::SINE, static_cast<f32>(kCarrier), static_cast<f32>(depth_for_index(kBeta, kModulator)), m);
		const double j1 = std::fabs(std::cyl_bessel_j(1.0, kBeta));
		const double ref = level_db_near(y, kCarrier + kModulator, 1000, 32768);
		for (const int k : {-3, -2, -1, 0, 2, 3}) {
			const double expected = 20.0 * std::log10(std::fabs(std::cyl_bessel_j(static_cast<double>(std::abs(k)), kBeta)) / j1);
			const double got = level_db_near(y, kCarrier + (k * kModulator), 1000, 32768) - ref;
			expect(std::fabs(got - expected)).to_be_less_than(1.0);
		}
	});
#endif
	it("depth is limited so f0 + depth < 0.5", _ {
		for (const f32 f : {0.f, 0.01f, 0.3f, 0.49f}) {
			for (const f32 depth : {-1.f, -0.2f, 0.f, 0.2f, 0.6f, 5.f}) {
				const auto c = Tzfm::coefficients({.frequency = f, .depth = depth, .mode = Mode::SINE});
				expect(c.frequency + c.depth).to_be_less_than(0.5f);
				to_be_at_least(expect(c.frequency + c.depth), 0.f);
				// At m = −1 too: a negative depth may not push f0 − depth past Nyquist.
				expect(c.frequency - c.depth).to_be_less_than(0.5f);
				if (f + depth >= 0.f && f + depth < 0.49f && f - depth < 0.49f) {
					expect(c.depth).to_equal(depth); // within the bound it passes untouched
				}
			}
		}
	});
#ifndef DSP_SPEC_ON_QEMU
	it("backwards phase stays band-limited", _ {
		// The same |instantaneous frequency| on a whole bin, 3200/8192, once forwards and once backwards (f0 1/128,
		// m −1), every value dyadic so each phase step is exact and the fundamental stays on its bin.
		constexpr std::size_t kN = 8192;
		constexpr f32 kInst = 3200.f / static_cast<f32>(kN);
		constexpr f32 kF0 = 1.f / 128.f;
		const std::vector<f32> minus(kN + 1024, -1.f);
		// Backwards: the phase falls by the instantaneous frequency each sample.
		Mono<Tzfm> probe{Tzfm::Settings{.frequency = kF0, .depth = kInst + kF0, .mode = Mode::SAW}};
		static_cast<void>(process(probe, std::vector<f32>(8, -1.f), 8));
		const f32 p0 = probe.state().phase;
		static_cast<void>(process(probe, std::vector<f32>(1, -1.f), 1));
		const f32 fell = p0 - probe.state().phase;
		expect((fell < 0.f ? fell + 1.f : fell)).to_equal(kInst);
		const auto b = run(Mode::SAW, kF0, kInst + kF0, minus);
		const auto f = run(Mode::SAW, kInst, 0.f, minus);
		const double fwd = spectrum::alias_floor_db(spectrum::magnitude_spectrum(std::span{f}.last(kN)), 3200.0);
		const double bwd = spectrum::alias_floor_db(spectrum::magnitude_spectrum(std::span{b}.last(kN)), 3200.0);
		expect(std::fabs(bwd - fwd)).to_be_less_than(1.0);
	});
#endif
	it("extreme depth stays finite", _ {
		std::mt19937 rng{5};
		std::uniform_real_distribution<f32> d{-1.f, 1.f};
		std::vector<f32> m(1000000);
		for (f32& x : m) {
			x = d(rng);
		}
		for (const Mode mode : {Mode::SINE, Mode::SAW}) {
			expect(macro::bounded(run(mode, 0.01f, 0.4899f, m), 1.2f)).to_be_true();
			expect(macro::bounded(run(mode, 0.3f, -0.3f, m), 1.2f)).to_be_true();
		}
	});
	it("restart(offset) zeroes the phase at that sample", _ {
		for (const uint32_t k : {0U, 9U, 127U, 300U}) {
			Mono<Tzfm> late{Tzfm::Settings{.frequency = 0.0123f, .depth = 0.f, .mode = Mode::SINE}};
			static_cast<void>(process(late, std::vector<f32>(77, 0.f)));
			late.on<&Tzfm::restart>(k);
			const auto y = process(late, std::vector<f32>(512, 0.f));
			const auto fresh = run(Mode::SINE, 0.0123f, 0.f, std::vector<f32>(512 - k, 0.f));
			bool same = true;
			for (std::size_t i = k; i < y.size(); ++i) {
				same = same && bits(y[i]) == bits(fresh[i - k]);
			}
			expect(same).to_be_true();
			if (k != 0) {
				expect(y[k - 1]).not_().to_equal(0.f);
			}
		}
	});
	it("NaN settings clamp", _ {
		const f32 nan = std::numeric_limits<f32>::quiet_NaN();
		for (const Mode mode : {Mode::SINE, Mode::SAW}) {
			expect(macro::bounded(run(mode, nan, nan, noise(4096, 2)), 1.2f)).to_be_true();
			expect(macro::bounded(run(mode, 0.1f, 0.1f, std::vector<f32>(512, nan)), 1.2f)).to_be_true();
		}
	});
	it("steps each Poly lane exactly as Mono", _ {
		for (const Mode mode : {Mode::SINE, Mode::SAW}) {
			macro::expect_processor_lanes_equal_mono<Tzfm, 4>(
			    self,
			    [mode](std::size_t l, std::size_t b) {
				    return Tzfm::Settings{.frequency = 0.003f + (0.05f * static_cast<f32>(l)) + (0.01f * static_cast<f32>(b)),
				                          .depth = -0.2f + (0.13f * static_cast<f32>(l)),
				                          .mode = mode};
			    },
			    [](std::size_t l, std::size_t i) { return std::sin(0.021f * static_cast<f32>((l + 1) * i)); }, 64, 6);
		}
	});
	it("matches its records", _ {
		std::vector<f32> m(1024);
		for (std::size_t i = 0; i < m.size(); ++i) {
			m[i] = std::sin(0.0371f * static_cast<f32>(i));
		}
		expect(digest(run(Mode::SINE, 0.021f, 0.15f, m))).to_equal(records::kTzfmSine);
		expect(digest(run(Mode::SAW, 0.021f, -0.05f, m))).to_equal(records::kTzfmSaw);
	});
});
// clang-format on

DELUGE_SPEC(float_tzfm_spec, float_tzfm_spec_body)
