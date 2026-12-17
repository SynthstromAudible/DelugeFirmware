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
// The libm-free coefficient math (float/math/detail.h) against the library, over dense sweeps of its domains.

#include "dsp/core/flush_to_zero.h"
#include "dsp/core/pack_f32.h"
#include "dsp/core/sample.h"
#include "dsp/float/math/blep.h"
#include "dsp/float/math/countdown.h"
#include "dsp/float/math/detail.h"
#include "dsp/float/math/param_ramp.h"
#include "dsp/float/math/sine.h"
#include <cstddef>

// The reference polyBLEP (and the spec's own arithmetic) round in their written order under the unsafe-math twin too.
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
#include "reference_mi_macro.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <random>
#include <utility>
#include <vector>

#include "support/matchers/value_matchers.h" // IWYU pragma: keep — host: use of undeclared identifier 'to_be_at_most'
#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;

namespace {
/// The largest relative error of exp_negative against std::exp(-x) for x = lo, lo*ratio, ... below hi.
double worst_exp_error(double lo, double hi, double ratio) {
	double worst = 0.0;
	for (double x = lo; x < hi; x *= ratio) {
		const double want = std::exp(-x);
		worst = std::max(worst, std::fabs(fp::detail::exp_negative(x) - want) / want);
	}
	return worst;
}
} // namespace

// clang-format off
describe float_math_spec_body("float math", ${
	context("exp_negative", _ {
		it("matches std::exp within 1e-14 relative on (0, 1]", _ {
			expect(worst_exp_error(1e-9, 1.0, 1.0007)).to_be_less_than(1e-14);
			expect(std::fabs(fp::detail::exp_negative(1.0) - std::exp(-1.0)) / std::exp(-1.0)).to_be_less_than(1e-14);
		});
		it("matches std::exp within 1e-14 relative on (1, 700)", _ {
			expect(worst_exp_error(1.0000001, 699.9999, 1.0007)).to_be_less_than(1e-14);
		});
		it("is exactly 1 at 0 and 0 from 700", _ {
			expect(fp::detail::exp_negative(0.0)).to_equal(1.0);
			expect(fp::detail::exp_negative(700.0)).to_equal(0.0);
			expect(fp::detail::exp_negative(1e30)).to_equal(0.0);
		});
		it("serves every time a Smoother can hold, down to the smallest positive f32", _ {
			for (double time = 1e-30; time < 1e6; time *= 1.31) {
				const double want = 1.0 - std::exp(-1.0 / time);
				expect(1.0 - fp::detail::exp_negative(1.0 / time)).to_be_within(std::nextafter(1e-14, 0.0)).of(want);
			}
		});
	});
	context("tan_pi", _ {
		it("matches std::tan within 1e-14 relative on (0, 0.49]", _ {
			double worst = 0.0;
			for (double fc = 1.0 / 48000.0; fc <= 0.49; fc += 1.0 / 48000.0 / 7.0) {
				const double want = std::tan(std::numbers::pi * fc);
				worst = std::max(worst, std::fabs(fp::detail::tan_pi(fc) - want) / want);
			}
			for (double fc = 1e-9; fc <= 0.49; fc *= 1.003) {
				const double want = std::tan(std::numbers::pi * fc);
				worst = std::max(worst, std::fabs(fp::detail::tan_pi(fc) - want) / want);
			}
			expect(worst).to_be_less_than(1e-14);
		});
		it("matches at the ends of its domain", _ {
			for (const double fc : {0.25, 0.49, static_cast<double>(0.49f), 0.2500001, 0.2499999}) {
				const double want = std::tan(std::numbers::pi * fc);
				expect(std::fabs(fp::detail::tan_pi(fc) - want) / want).to_be_less_than(1e-14);
			}
		});
	});
	context("fast_tan_pi", _ {
		it("is within 3.6e-7 relative of tan_pi on (1e-5, 0.49]", _ {
			fp::FlushToZero ftz;
			double worst = 0.0;
			for (int i = 1; i <= 20000; ++i) {
				// A log sweep from 1e-5 and a linear one to 0.49, so both ends are dense.
				const double t = static_cast<double>(i) / 20000.0;
				for (const double fc : {1e-5 * std::pow(0.49 / 1e-5, t), 0.49 * t}) {
					const auto f = static_cast<f32>(fc);
					if (f <= 1e-5f || f > 0.49f) {
						continue;
					}
					const double want = fp::detail::tan_pi(static_cast<double>(f));
					const double got = fp::detail::fast_tan_pi(f);
					worst = std::max(worst, std::fabs(got - want) / want);
				}
			}
			expect(worst).to_be_less_than(0x1.8p-22); // measured 2026-12-04: 4 ulps at most
		});
		it("takes each lane as the scalar does", _ {
			fp::FlushToZero ftz;
			for (int i = 0; i < 4096; ++i) {
				Pack<f32, 4> fc{};
				for (std::size_t l = 0; l < 4; ++l) {
					fc.set(l, 0.49f * static_cast<f32>((i * 4) + static_cast<int>(l) + 1) / 16385.f);
				}
				const Pack<f32, 4> got = fp::detail::fast_tan_pi(fc);
				const Pack<f32, 2> got2 = fp::detail::fast_tan_pi(Pack<f32, 2>{fc.get(1)});
				for (std::size_t l = 0; l < 4; ++l) {
					expect(std::bit_cast<uint32_t>(got.get(l)))
					    .to_equal(std::bit_cast<uint32_t>(fp::detail::fast_tan_pi(fc.get(l))));
				}
				expect(std::bit_cast<uint32_t>(got2.get(0))).to_equal(std::bit_cast<uint32_t>(got.get(1)));
			}
		});
		it("clamps NaN, zero, negative and too-high frequencies into its domain", _ {
			fp::FlushToZero ftz;
			const f32 lowest = fp::detail::fast_tan_pi(0.f);
			expect(std::isfinite(lowest)).to_be_true();
			expect(lowest).to_be_greater_than(0.f);
			expect(fp::detail::fast_tan_pi(std::numeric_limits<f32>::quiet_NaN())).to_equal(lowest);
			expect(fp::detail::fast_tan_pi(-1.f)).to_equal(lowest);
			expect(fp::detail::fast_tan_pi(0.7f)).to_equal(fp::detail::fast_tan_pi(0.49f));
			expect(fp::detail::fast_tan_pi(std::numeric_limits<f32>::infinity())).to_equal(fp::detail::fast_tan_pi(0.49f));
		});
	});
	context("ParamRamp", _ {
		it("a ramp reaches its target at the block end", _ {
			for (const auto [from, to] : {std::pair{0.f, 1.f}, std::pair{0.25f, 1e-6f}, std::pair{-3.f, 7.5f}}) {
				constexpr std::size_t kN = 128;
				f32 value = from;
				const f32 step = fp::ramp_step(to, value, 1.f / static_cast<f32>(kN));
				f32 first = 0.f;
				for (std::size_t i = 0; i < kN; ++i) {
					const f32 v = fp::ramp_next(value, step);
					if (i == 0) {
						first = v;
					}
				}
				expect(first).to_equal(from); // sample 0 reads the value before the first step
				const f32 ulp = std::nextafter(std::fabs(to), std::numeric_limits<f32>::infinity()) - std::fabs(to);
				to_be_at_most(expect(std::fabs(value - to)), static_cast<f32>(kN) * std::max(ulp, std::fabs(from) * 1.2e-7f));
			}
		});
		it("n = 0 leaves the value and steps nothing", _ {
			f32 value = 0.3f;
			const f32 step = fp::ramp_step(0.9f, value, fp::ramp_inverse(0));
			expect(step).to_equal(0.f);
			expect(fp::ramp_next(value, step)).to_equal(0.3f);
			expect(value).to_equal(0.3f);
			expect(fp::ramp_inverse(4)).to_equal(0.25f);
		});
		it("subsample interpolates within a sample", _ {
			expect(fp::ramp_subsample(1.f, 0.5f, 0.f)).to_equal(1.f);
			expect(fp::ramp_subsample(1.f, 0.5f, 0.5f)).to_equal(1.25f);
			expect(fp::ramp_subsample(1.f, 0.5f, 1.f)).to_equal(1.5f);
		});
		it("takes each lane as the scalar does", _ {
			std::mt19937 rng{7};
			std::uniform_real_distribution<f32> d{-2.f, 2.f};
			Pack<f32, 4> value{};
			Pack<f32, 4> target{};
			std::array<f32, 4> scalar{};
			for (std::size_t l = 0; l < 4; ++l) {
				scalar[l] = d(rng);
				value.set(l, scalar[l]);
				target.set(l, d(rng));
			}
			const Pack<f32, 4> step = fp::ramp_step(target, value, 1.f / 7.f);
			for (int i = 0; i < 7; ++i) {
				const Pack<f32, 4> got = fp::ramp_next(value, step);
				const Pack<f32, 4> sub = fp::ramp_subsample(got, step, Pack<f32, 4>{0.3f});
				for (std::size_t l = 0; l < 4; ++l) {
					const f32 want = fp::ramp_next(scalar[l], step.get(l));
					expect(std::bit_cast<uint32_t>(got.get(l))).to_equal(std::bit_cast<uint32_t>(want));
					expect(std::bit_cast<uint32_t>(sub.get(l)))
					    .to_equal(std::bit_cast<uint32_t>(fp::ramp_subsample(want, step.get(l), 0.3f)));
				}
			}
		});
	});
	context("Countdown", _ {
		it("a countdown fires at exactly its offset", _ {
			for (const uint32_t offset : {0U, 1U, 127U, 200U}) {
				fp::Countdown<f32> c{};
				fp::Countdown<f32>::arm(c.remaining, offset);
				std::vector<uint32_t> fired;
				for (uint32_t i = 0; i < 2 * 128; ++i) {
					if (fp::Countdown<f32>::fires(c.remaining)) {
						fired.push_back(i);
					}
				}
				expect(fired.size()).to_equal(std::size_t{1});
				expect(fired[0]).to_equal(offset);
			}
		});
		it("a newer, earlier trigger replaces a pending one", _ {
			fp::Countdown<f32> c{};
			fp::Countdown<f32>::arm(c.remaining, 50);
			for (int i = 0; i < 10; ++i) {
				expect(fp::Countdown<f32>::fires(c.remaining)).to_be_false();
			}
			fp::Countdown<f32>::arm(c.remaining, 5);
			std::vector<int> fired;
			for (int i = 0; i < 100; ++i) {
				if (fp::Countdown<f32>::fires(c.remaining)) {
					fired.push_back(i);
				}
			}
			expect(fired.size()).to_equal(std::size_t{1});
			expect(fired[0]).to_equal(5);
		});
		it("of two pending triggers, the earlier fires", _ {
			fp::Countdown<f32> c{};
			fp::Countdown<f32>::arm(c.remaining, 5);
			fp::Countdown<f32>::arm(c.remaining, 100);
			std::vector<int> fired;
			for (int i = 0; i < 200; ++i) {
				if (fp::Countdown<f32>::fires(c.remaining)) {
					fired.push_back(i);
				}
			}
			expect(fired.size()).to_equal(std::size_t{1});
			expect(fired[0]).to_equal(5);
		});
		it("an offset past 2^24 is held to 2^24, where the count is still exact", _ {
			fp::Countdown<f32> c{};
			fp::Countdown<f32>::arm(c.remaining, 1U << 30U);
			expect(c.remaining).to_equal(16777216.f);
			static_cast<void>(fp::Countdown<f32>::fires(c.remaining));
			expect(c.remaining).to_equal(16777215.f);
		});
		it("an idle countdown never fires", _ {
			fp::Countdown<f32> c{};
			expect(c.remaining).to_equal(fp::kCountdownIdle);
			for (int i = 0; i < 1000; ++i) {
				expect(fp::Countdown<f32>::fires(c.remaining)).to_be_false();
			}
			expect(c.remaining).to_equal(fp::kCountdownIdle);
		});
		it("takes each lane as the scalar does", _ {
			std::array<f32, 4> scalar{};
			fp::Countdown<Pack<f32, 4>> packed{};
			const std::array<uint32_t, 4> offsets{0U, 3U, 9U, 0U};
			for (std::size_t l = 0; l < 3; ++l) {
				fp::Countdown<f32>::arm(scalar[l], offsets[l]);
				packed.remaining.set(l, scalar[l]);
			}
			scalar[3] = fp::kCountdownIdle;
			packed.remaining.set(3, scalar[3]);
			for (int i = 0; i < 20; ++i) {
				const auto m = fp::Countdown<Pack<f32, 4>>::fires(packed.remaining);
				for (std::size_t l = 0; l < 4; ++l) {
					expect(m.get(l)).to_equal(fp::Countdown<f32>::fires(scalar[l]));
					expect(packed.remaining.get(l)).to_equal(scalar[l]);
				}
			}
		});
	});
	context("sine_unit", _ {
		it("is within 2e-6 of std::sin over [-4, 4]", _ {
			fp::FlushToZero ftz;
			double worst = 0.0;
			for (int i = 0; i <= 1'000'000; ++i) {
				const f32 phase = -4.f + (8.f * static_cast<f32>(i) / 1'000'000.f);
				const double want = std::sin(2.0 * std::numbers::pi * static_cast<double>(phase));
				worst = std::max(worst, std::fabs(static_cast<double>(fp::sine_unit(phase)) - want));
			}
			to_be_at_most(expect(worst), 2e-6);
		});
		it("sine_unit_nowrap agrees with it on [0, 1)", _ {
			fp::FlushToZero ftz;
			double worst = 0.0;
			for (int i = 0; i < 100'000; ++i) {
				const f32 phase = static_cast<f32>(i) / 100'000.f;
				const double want = std::sin(2.0 * std::numbers::pi * static_cast<double>(phase));
				worst = std::max(worst, std::fabs(static_cast<double>(fp::sine_unit_nowrap(phase)) - want));
			}
			to_be_at_most(expect(worst), 2e-6);
		});
		it("takes each lane as the scalar does", _ {
			fp::FlushToZero ftz;
			std::mt19937 rng{5};
			std::uniform_real_distribution<f32> d{-4.f, 4.f};
			for (int i = 0; i < 4096; ++i) {
				Pack<f32, 4> p{};
				for (std::size_t l = 0; l < 4; ++l) {
					p.set(l, d(rng));
				}
				const Pack<f32, 4> got = fp::sine_unit(p);
				const Pack<f32, 2> got2 = fp::sine_unit(Pack<f32, 2>{p.get(2)});
				const Pack<f32, 4> nowrap = fp::sine_unit_nowrap(abs(p) * Pack<f32, 4>{0.2499f});
				for (std::size_t l = 0; l < 4; ++l) {
					expect(std::bit_cast<uint32_t>(got.get(l))).to_equal(std::bit_cast<uint32_t>(fp::sine_unit(p.get(l))));
					expect(std::bit_cast<uint32_t>(nowrap.get(l)))
					    .to_equal(std::bit_cast<uint32_t>(fp::sine_unit_nowrap(std::fabs(p.get(l)) * 0.2499f)));
				}
				expect(std::bit_cast<uint32_t>(got2.get(0))).to_equal(std::bit_cast<uint32_t>(got.get(2)));
			}
		});
	});
	context("cubic_clip", _ {
		it("cubic_clip peaks at 0.875 and is odd", _ {
			expect(fp::detail::cubic_clip(1.f)).to_equal(0.875f);
			expect(fp::detail::cubic_clip(-1.f)).to_equal(-0.875f);
			expect(fp::detail::cubic_clip(7.f)).to_equal(0.875f);
			expect(fp::detail::cubic_clip(-1e30f)).to_equal(-0.875f);
			expect(fp::detail::cubic_clip(0.f)).to_equal(0.f);
			f32 last = -1.f;
			bool odd = true;
			bool rising = true;
			for (int i = -1000; i <= 1000; ++i) {
				const f32 x = static_cast<f32>(i) * 0.001f;
				const f32 y = fp::detail::cubic_clip(x);
				odd = odd && fp::detail::cubic_clip(-x) == -y; // by value: −0 and +0 are both odd at 0
				rising = rising && y >= last;
				last = y;
				// x − x³/8.
				expect(y).to_equal(x - ((x * x) * 0.125f) * x);
			}
			expect(odd).to_be_true();
			expect(rising).to_be_true();
		});
		it("each lane equals the scalar bit for bit", _ {
			Pack<f32, 4> x{};
			constexpr std::array<f32, 4> kX{-3.f, -0.3f, 0.7f, 1.5f};
			for (std::size_t l = 0; l < 4; ++l) {
				x.set(l, kX[l]);
			}
			const auto y = fp::detail::cubic_clip(x);
			for (std::size_t l = 0; l < 4; ++l) {
				expect(std::bit_cast<uint32_t>(y.get(l))).to_equal(std::bit_cast<uint32_t>(fp::detail::cubic_clip(x.get(l))));
			}
		});
	});
	context("BLEP residuals", _ {
		it("match stmlib's polyblep within 1 ulp", _ {
			namespace ref = deluge::dsp::test::mi_macro_ref;
			const auto ulps = [](f32 a, f32 b) {
				const auto ia = static_cast<int64_t>(std::bit_cast<int32_t>(a));
				const auto ib = static_cast<int64_t>(std::bit_cast<int32_t>(b));
				return ia > ib ? ia - ib : ib - ia;
			};
			int64_t worst = 0;
			for (int i = 0; i < 4096; ++i) {
				const f32 t = static_cast<f32>(i) / 4096.f;
				worst = std::max(worst, ulps(fp::this_blep(t), ref::ThisBlepSample(t)));
				worst = std::max(worst, ulps(fp::next_blep(t), ref::NextBlepSample(t)));
				worst = std::max(worst, ulps(fp::this_integrated_blep(t), ref::ThisIntegratedBlepSample(t)));
				worst = std::max(worst, ulps(fp::next_integrated_blep(t), ref::NextIntegratedBlepSample(t)));
				const Pack<f32, 4> tp{t};
				expect(std::bit_cast<uint32_t>(fp::next_integrated_blep(tp).get(3)))
				    .to_equal(std::bit_cast<uint32_t>(fp::next_integrated_blep(t)));
				expect(std::bit_cast<uint32_t>(fp::this_integrated_blep(tp).get(1)))
				    .to_equal(std::bit_cast<uint32_t>(fp::this_integrated_blep(t)));
			}
			to_be_at_most(expect(worst), 1);
		});
	});
});
// clang-format on
DELUGE_SPEC(float_math_spec, float_math_spec_body)
