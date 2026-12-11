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

// Look-ahead forms (four samples a step in closed form) against their kernels' exact steps, over long holds and across
// the parameter ranges. The SVF's is held against the same filter in double: no further from it than the exact steps
// are, plus Svf::kLookAheadBound. At high Q the exact steps' own rounding, which the resonance amplifies, is more than
// 2^-18 (measured to 8e-6 at Q 40 on full-scale noise), so a bound against the steps themselves would measure that.
// Measured 2026-12-11 (x86; the A9 under qemu passes the same examples): over the grid, look-ahead's outputs were the
// nearer to double in every cell (fc 0.3, Q 40: exact 8.3e-6, ahead 7.1e-6; fc 0.49, Q 40: 1.1e-5 against 3.7e-6).

#include "dsp/core/flush_to_zero.h"
#include "dsp/core/pack_f32.h"
#include "dsp/core/sample_lanes.h"
#include "dsp/float/filter/svf.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cppspec.hpp>
#include <cstddef>
#include <limits>
#include <random>
#include <span>
#include <utility>
#include <vector>

#include "support/spec_main.h"

namespace dsp = deluge::dsp;
namespace fp = deluge::dsp::fp;

#pragma clang fp contract(off) reassociate(off) reciprocal(off)

namespace {

using dsp::f32;
using P4 = dsp::Pack<f32, 4>;
using Svf = fp::Svf;

constexpr std::size_t kSecond = 48000;

/// Seeded noise in [-1, 1].
[[nodiscard]] std::vector<f32> noise(std::size_t n, unsigned seed) {
	std::mt19937 rng{seed};
	std::uniform_real_distribution<f32> d{-1.f, 1.f};
	std::vector<f32> x(n);
	for (f32& v : x) {
		v = d(rng);
	}
	return x;
}

/// How far each render of a filter is from the same filter in double precision (the same float coefficients): the
/// exact steps' and the look-ahead form's largest |difference|, over the outputs and the final state.
struct Errors {
	double exact = 0.;       ///< The outputs'.
	double ahead = 0.;       ///< The outputs'.
	double exact_state = 0.; ///< The final state's, over max(1, its magnitude).
	double ahead_state = 0.; ///< The final state's, over max(1, its magnitude).
	bool finite = true;
	/// Whether look-ahead is no further from double than the exact steps are, plus the form's bound: the outputs
	/// absolute, the state relative to its magnitude where that is over 1.
	[[nodiscard]] bool within() const {
		const auto bound = static_cast<double>(Svf::kLookAheadBound);
		return finite && ahead <= exact + bound && ahead_state <= exact_state + bound;
	}
};

/// @p x through Svf::step<M>, through look_ahead<M> and step4 in groups of four, and through the recurrence in double.
template <Svf::Mode M>
[[nodiscard]] Errors svf_errors(const Svf::Settings& settings, std::span<const f32> x) {
	const Svf::Coefficients c = Svf::coefficients(settings);
	const auto a1 = static_cast<double>(c.a1);
	const auto a2 = static_cast<double>(c.a2);
	const auto a3 = static_cast<double>(c.a3);
	const auto k = static_cast<double>(c.k);
	Svf::State exact{};
	Svf::State ahead{};
	double d1 = 0.;
	double d2 = 0.;
	const Svf::LookAhead l = Svf::look_ahead<M>(c);
	Errors e;
	const auto note = [&](double& worst, f32 got, double want) {
		e.finite = e.finite && std::isfinite(got);
		worst = std::max(worst, std::fabs(static_cast<double>(got) - want));
	};
	for (std::size_t i = 0; i + 4 <= x.size(); i += 4) {
		const P4 y = Svf::step4(l, ahead, P4::load(&x[i]));
		for (std::size_t j = 0; j < 4; ++j) {
			const f32 got = Svf::step<M, f32>(c, {}, exact, x[i + j]);
			const auto in = static_cast<double>(x[i + j]);
			const double v3 = in - d2;
			const double v1 = (a1 * d1) + (a2 * v3);
			const double v2 = d2 + (a2 * d1) + (a3 * v3);
			d1 = (2. * v1) - d1;
			d2 = (2. * v2) - d2;
			double want = v2;
			if constexpr (M == Svf::Mode::BAND_PASS) {
				want = v1;
			}
			else if constexpr (M == Svf::Mode::HIGH_PASS) {
				want = in - (k * v1) - v2;
			}
			else if constexpr (M == Svf::Mode::NOTCH) {
				want = in - (k * v1);
			}
			note(e.exact, got, want);
			note(e.ahead, y.get(j), want);
		}
	}
	const auto state_error = [&](double& worst, const Svf::State& got) {
		for (const auto [g, want] : {std::pair{got.ic1, d1}, std::pair{got.ic2, d2}}) {
			e.finite = e.finite && std::isfinite(g);
			worst = std::max(worst, std::fabs(static_cast<double>(g) - want) / std::max(1., std::fabs(want)));
		}
	};
	state_error(e.exact_state, exact);
	state_error(e.ahead_state, ahead);
	return e;
}

/// The (cutoff, Q) cells, by cutoff then Q, where look-ahead is further from double than the exact steps plus the
/// bound; empty when it holds in every cell.
template <Svf::Mode M>
[[nodiscard]] std::vector<std::array<f32, 2>> cells_over_bound(std::span<const f32> x) {
	std::vector<std::array<f32, 2>> over;
	for (const f32 fc : {1.f / 48000.f, 0.0005f, 0.002f, 0.02f, 0.1f, 0.3f, 0.49f}) {
		for (const f32 q : {0.5f, 0.707f, 2.f, 8.f, 40.f}) {
			if (!svf_errors<M>({.cutoff = fc, .q = q, .mode = M}, x).within()) {
				over.push_back({fc, q});
			}
		}
	}
	return over;
}

} // namespace

// clang-format off
describe look_ahead_spec_body("Look-ahead forms", ${
	dsp::fp::FlushToZero ftz;
	const std::vector<f32> held = noise(10 * kSecond, 7);
	const std::vector<f32> second = noise(kSecond, 11);

	it("declares the SVF a look-ahead kernel", _ {
		expect(dsp::look_ahead_kernel<Svf>).to_equal(true);
	});

	it("steps the SVF's low-pass four samples at a time no further from double than its steps, for 10 s, cutoff by Q", _ {
		expect(cells_over_bound<Svf::Mode::LOW_PASS>(held).size()).to_equal(std::size_t{0});
	});

	it("steps the SVF's band-pass, high-pass and notch four at a time no further from double than their steps", _ {
		expect(cells_over_bound<Svf::Mode::BAND_PASS>(second).size()).to_equal(std::size_t{0});
		expect(cells_over_bound<Svf::Mode::HIGH_PASS>(second).size()).to_equal(std::size_t{0});
		expect(cells_over_bound<Svf::Mode::NOTCH>(second).size()).to_equal(std::size_t{0});
	});

	it("is finite and no further from double than its steps at NaN and infinite cutoff and Q", _ {
		constexpr f32 kNan = std::numeric_limits<f32>::quiet_NaN();
		constexpr f32 kInf = std::numeric_limits<f32>::infinity();
		std::size_t over = 0;
		for (const f32 fc : {kNan, kInf, -kInf, 0.02f}) {
			for (const f32 q : {kNan, kInf, -kInf, 2.f}) {
				over += svf_errors<Svf::Mode::LOW_PASS>({.cutoff = fc, .q = q}, second).within() ? 0 : 1;
			}
		}
		expect(over).to_equal(std::size_t{0});
	});
});
// clang-format on

DELUGE_SPEC(look_ahead_spec, look_ahead_spec_body)
