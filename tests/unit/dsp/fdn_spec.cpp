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

// The FDN: it rings at the note and transposes with it, falls in its decay, keeps its energy through the mix at every
// density, steps four samples at a time as the scalar network does, reads a dirty line as silence, glides, clamps the
// note to fit its longest line, sweeps its macros without jumps, and clamps its settings.

#include "dsp/core/flush_to_zero.h"
#include "dsp/core/sample.h"
#include "dsp/float/physical/fdn.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numbers>
#include <random>
#include <span>
#include <vector>

#include "support/matchers/value_matchers.h" // IWYU pragma: keep — host: use of undeclared identifier 'to_be_at_most'
#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;

namespace {

constexpr f32 kRate = 44100.f;

/// What a body plays with, a block at a time.
struct Shape {
	f32 frequency = 220.f / kRate;
	f32 structure = 0.4f;
	f32 character = 0.5f;
	f32 position = 0.5f;
	f32 decay = 2.f * kRate; ///< Samples.
	f32 brightness = 0.1f;   ///< The damping FIR's b.
};

/// One voice's lines and state, owned here as a pool slot would own them; a view made afresh each block.
template <bool Neon>
struct Voice {
	using Body = fp::Fdn<Neon>;
	alignas(16) std::array<f32, Body::kLinesFloats> lines{};
	fp::FdnState state{};
	bool started = false;

	void block(const Shape& s, const f32* in, f32* out, std::size_t n) {
		if (!started) {
			state = Body::start(s.frequency, s.structure, s.character, s.position);
			started = true;
		}
		Body body{std::span{lines}, state};
		body.set_tone(s.decay, s.brightness);
		body.set_shape(s.structure, s.character, s.position);
		body.glide_to(s.frequency);
		body.render(in, out, n);
	}
};

/// A 200-sample noise burst, then silence, @p n samples.
[[nodiscard]] std::vector<f32> burst(std::size_t n) {
	std::mt19937 rng{0xB0D1};
	std::uniform_real_distribution<f32> d{-0.5f, 0.5f};
	std::vector<f32> x(n, 0.f);
	for (std::size_t i = 0; i < std::min<std::size_t>(200, n); ++i) {
		x[i] = d(rng);
	}
	return x;
}

/// @p in through a body held at @p s, in blocks of @p block.
template <bool Neon>
[[nodiscard]] std::vector<f32> rung(const Shape& s, const std::vector<f32>& in, std::size_t block = 128) {
	Voice<Neon> voice;
	std::vector<f32> out(in.size());
	for (std::size_t at = 0; at < in.size(); at += block) {
		voice.block(s, in.data() + at, out.data() + at, std::min(block, in.size() - at));
	}
	return out;
}

[[nodiscard]] double rms(const std::vector<f32>& x, std::size_t from, std::size_t to) {
	double e = 0.0;
	for (std::size_t i = from; i < to; ++i) {
		e += static_cast<double>(x[i]) * x[i];
	}
	return std::sqrt(e / static_cast<double>(to - from));
}

/// The magnitude of @p y's component at @p f cycles a sample over [from, from + n), Hann-windowed.
[[nodiscard]] double bin(const std::vector<f32>& y, std::size_t from, std::size_t n, double f) {
	double re = 0.0;
	double im = 0.0;
	for (std::size_t k = 0; k < n; ++k) {
		const double w =
		    0.5 - (0.5 * std::cos(2.0 * std::numbers::pi * static_cast<double>(k) / static_cast<double>(n)));
		const double a = 2.0 * std::numbers::pi * f * static_cast<double>(k);
		re += w * y[from + k] * std::cos(a);
		im -= w * y[from + k] * std::sin(a);
	}
	return std::hypot(re, im);
}

/// The frequency (cycles a sample) of @p y's strongest component in [lo, hi] over [from, from + n): a scan at the
/// window's resolution, then 0.05-cent steps around the best.
[[nodiscard]] double peak(const std::vector<f32>& y, std::size_t from, std::size_t n, double lo, double hi) {
	double best = lo;
	double top = 0.0;
	for (double f = lo; f <= hi; f += 0.5 / static_cast<double>(n)) {
		const double m = bin(y, from, n, f);
		best = m > top ? f : best;
		top = std::max(top, m);
	}
	double fine = best;
	top = 0.0;
	for (double c = -60.0; c <= 60.0; c += 0.05) {
		const double f = best * std::exp2(c / 1200.0);
		const double m = bin(y, from, n, f);
		fine = m > top ? f : fine;
		top = std::max(top, m);
	}
	return fine;
}

/// The period of @p y over [from, from + span) by autocorrelation near @p guess, the mean off, a parabola at the peak.
[[nodiscard]] double period(const std::vector<f32>& y, std::size_t from, std::size_t span, double guess) {
	const std::size_t reach = span + static_cast<std::size_t>(guess * 1.2) + 2;
	double mean = 0.0;
	for (std::size_t i = from; i < from + reach; ++i) {
		mean += y[i];
	}
	mean /= static_cast<double>(reach);
	const auto corr = [&](std::size_t lag) {
		double s = 0.0;
		for (std::size_t i = from; i < from + span; ++i) {
			s += (static_cast<double>(y[i]) - mean) * (static_cast<double>(y[i + lag]) - mean);
		}
		return s;
	};
	const auto lo = static_cast<std::size_t>(guess * 0.9);
	const auto hi = static_cast<std::size_t>(guess * 1.1) + 2;
	std::size_t best = lo;
	double top = corr(lo);
	for (std::size_t lag = lo + 1; lag <= hi; ++lag) {
		const double c = corr(lag);
		best = c > top ? lag : best;
		top = std::max(top, c);
	}
	const double a = corr(best - 1);
	const double c = corr(best + 1);
	return static_cast<double>(best) + (0.5 * (a - c) / (a - (2.0 * top) + c));
}

[[nodiscard]] double cents(double a, double b) {
	return 1200.0 * std::log2(a / b);
}

/// The largest block RMS of @p y's first difference over [first, blocks): a click's step stands out in it.
[[nodiscard]] double edge(const std::vector<f32>& y, std::size_t block, std::size_t first) {
	double worst = 0.0;
	for (std::size_t b = first; b < y.size() / block; ++b) {
		double e = 0.0;
		for (std::size_t i = std::max<std::size_t>(b * block, 1); i < (b + 1) * block; ++i) {
			const double d = static_cast<double>(y[i]) - y[i - 1];
			e += d * d;
		}
		worst = std::max(worst, std::sqrt(e / static_cast<double>(block)));
	}
	return worst;
}

/// Noise through a body for 3 s; with @p moving, after the first second structure (@p structure) or character and
/// position sweep 0 to 1 over 50 blocks; otherwise they hold at 0.
[[nodiscard]] std::vector<f32> swept(bool structure, bool moving) {
	std::mt19937 rng{9};
	std::uniform_real_distribution<f32> d{-0.1f, 0.1f};
	std::vector<f32> in(44100 * 3);
	for (f32& x : in) {
		x = d(rng);
	}
	Voice<true> voice;
	std::vector<f32> y(in.size());
	for (std::size_t at = 0, b = 0; at + 128 <= in.size(); at += 128, ++b) {
		const f32 t = moving ? std::clamp((static_cast<f32>(b) - 345.f) / 50.f, 0.f, 1.f) : 0.f;
		Shape s{};
		if (structure) {
			s.structure = t;
		}
		else {
			s.character = t;
			s.position = t;
		}
		voice.block(s, in.data() + at, y.data() + at, 128);
	}
	return y;
}

} // namespace

// clang-format off
describe fdn_spec_body("Fdn", ${
	fp::FlushToZero ftz;

	it("rings at the note's pitch at structure 0", _ {
		const std::vector<f32> y = rung<true>({.structure = 0.f, .brightness = 0.02f}, burst(44100));
		const double want = kRate / 220.0;
		to_be_at_most(expect(std::fabs(cents(want, period(y, 8192, 8192, want)))), 1.0);
	});

	it("transposes its whole spectrum with the note", _ {
		const std::vector<f32> low = rung<true>({.frequency = 220.f / kRate}, burst(16384));
		const std::vector<f32> high = rung<true>({.frequency = 440.f / kRate}, burst(16384));
		// The low note's strongest mode, found again at twice its frequency an octave up
		const double a = peak(low, 2048, 8192, 40.0 / kRate, 1500.0 / kRate);
		const double b = peak(high, 2048, 8192, 2.0 * a * std::exp2(-30.0 / 1200.0), 2.0 * a * std::exp2(30.0 / 1200.0));
		to_be_at_most(expect(std::fabs(cents(b / a, 2.0))), 1.0);
	});

	it("falls 60 dB in its decay", _ {
		const std::vector<f32> y = rung<true>({.decay = kRate, .brightness = 0.f}, burst(66150));
		// From 0.1 s, the time to fall 30 dB, twice, in 1,024-sample windows
		const double start = rms(y, 4410, 4410 + 1024);
		std::size_t down = 0;
		for (std::size_t at = 4410; at + 1024 <= y.size() && down == 0; at += 256) {
			down = rms(y, at, at + 1024) <= start * 0.0316 ? at - 4410 : 0;
		}
		to_be_at_most(expect(std::fabs((2.0 * static_cast<double>(down) / kRate) - 1.0)), 0.1);
	});

	it("keeps its energy through the mix at every character", _ {
		for (const f32 character : {0.f, 0.5f, 1.f}) {
			Voice<true> voice;
			const Shape s{.frequency = 0.01f, .structure = 0.f, .character = character, .decay = 1e30f, .brightness = 0.f};
			std::vector<f32> in(100, 0.f);
			in[0] = 1.f;
			std::vector<f32> out(100);
			const auto energy = [&] {
				// The newest 100 samples of each line: a period of every line, which the mix only rotates
				double e = 0.0;
				for (std::size_t l = 0; l < 4; ++l) {
					for (std::size_t k = 1; k <= 100; ++k) {
						const std::size_t at = (voice.state.write - k) & (fp::Fdn<true>::kLength - 1);
						const double v = voice.lines[(l * fp::Fdn<true>::kLineFloats) + at];
						e += v * v;
					}
				}
				return e;
			};
			voice.block(s, in.data(), out.data(), 100);
			std::fill(in.begin(), in.end(), 0.f);
			voice.block(s, in.data(), out.data(), 100);
			const double first = energy();
			for (int p = 0; p < 50; ++p) {
				voice.block(s, in.data(), out.data(), 100);
			}
			to_be_at_least(expect(first), 1e-3);
			to_be_at_most(expect(std::fabs((energy() / first) - 1.0)), 1e-4);
		}
	});

	it("steps four samples at a time as the scalar network does", _ {
		const std::vector<f32> in = burst(127 * 60);
		const auto run = [&]<bool Neon>() {
			Voice<Neon> voice;
			std::vector<f32> out(in.size());
			for (std::size_t at = 0, b = 0; at < in.size(); at += 127, ++b) {
				const f32 t = static_cast<f32>(b) / 60.f;
				const Shape s{.frequency = (200.f + (40.f * t)) / kRate, .structure = t, .character = 1.f - t, .position = t};
				voice.block(s, in.data() + at, out.data() + at, 127);
			}
			return out;
		};
		const std::vector<f32> neon = run.template operator()<true>();
		const std::vector<f32> scalar = run.template operator()<false>();
		double worst = 0.0;
		for (std::size_t i = 0; i < neon.size(); ++i) {
			worst = std::max(worst, std::fabs(static_cast<double>(neon[i]) - scalar[i]));
		}
		to_be_at_most(expect(worst), 1e-5);
	});

	it("reads a dirty line as silence", _ {
		Voice<true> voice;
		voice.lines.fill(1e3f);
		std::vector<f32> in(1024, 0.f);
		std::vector<f32> out(in.size());
		for (std::size_t at = 0; at < in.size(); at += 128) {
			voice.block({}, in.data() + at, out.data() + at, 128);
		}
		double worst = 0.0;
		for (const f32 v : out) {
			worst = std::max(worst, std::fabs(static_cast<double>(v)));
		}
		expect(worst).to_equal(0.0);
	});

	it("glides to its new pitch", _ {
		Voice<true> voice;
		const std::vector<f32> in = burst(44100 * 2);
		std::vector<f32> y(in.size());
		for (std::size_t at = 0, b = 0; at + 128 <= in.size(); at += 128, ++b) {
			const f32 progress = std::clamp(static_cast<f32>(b) / 64.f, 0.f, 1.f);
			voice.block({.frequency = (220.f + (110.f * progress)) / kRate, .structure = 0.f, .decay = 10.f * kRate,
			             .brightness = 0.02f},
			            in.data() + at, y.data() + at, 128);
		}
		const double want = kRate / 330.0;
		to_be_at_most(expect(std::fabs(cents(want, period(y, y.size() - 12000, 8192, want)))), 1.0);
	});

	it("clamps the note so the longest line fits", _ {
		const std::vector<f32> in = burst(8192);
		const std::vector<f32> low = rung<true>({.frequency = 30.f / kRate, .structure = 1.f}, in);
		const f32 floor = 1.f / (1016.f / std::exp2(0.936f));
		const std::vector<f32> lowest = rung<true>({.frequency = floor, .structure = 1.f}, in);
		double worst = 0.0;
		for (std::size_t i = 0; i < low.size(); ++i) {
			worst = std::max(worst, std::fabs(static_cast<double>(low[i]) - lowest[i]));
		}
		to_be_at_most(expect(worst), 1e-6);
	});

	it("doesn't click as character or position sweeps", _ {
		const std::vector<f32> moving = swept(false, true);
		const std::vector<f32> still = swept(false, false);
		to_be_at_most(expect(edge(moving, 128, 345)), edge(still, 128, 345) * 1.41);
	});

	it("holds a moving structure finite and unclicked", _ {
		const std::vector<f32> moving = swept(true, true);
		const std::vector<f32> still = swept(true, false);
		std::size_t finite = 0;
		for (const f32 v : moving) {
			finite += std::isfinite(v) ? 1 : 0;
		}
		expect(finite).to_equal(moving.size());
		to_be_at_most(expect(edge(moving, 128, 345)), edge(still, 128, 345) * 1.41);
	});

	it("stays bounded at the longest decay at structure 0", _ {
		std::vector<f32> in(44100 * 10, 0.f);
		in[0] = 1.f;
		const std::vector<f32> y =
		    rung<true>({.structure = 0.f, .character = 1.f, .decay = 30.f * kRate, .brightness = 0.f}, in);
		std::size_t finite = 0;
		for (const f32 v : y) {
			finite += std::isfinite(v) ? 1 : 0;
		}
		const auto top = [&](std::size_t from, std::size_t to) {
			double p = 0.0;
			for (std::size_t i = from; i < to; ++i) {
				p = std::max(p, std::fabs(static_cast<double>(y[i])));
			}
			return p;
		};
		expect(finite).to_equal(y.size());
		to_be_at_most(expect(top(y.size() - 44100, y.size())), top(0, 44100));
	});

	it("keeps sounding as position reaches its top", _ {
		// Four identical, unmixed combs: the level is the in and out taps' overlap, which must not fall away at the end
		const std::vector<f32> in = burst(22050);
		const auto level = [&](f32 position) {
			return rms(rung<true>({.structure = 0.f, .character = 0.f, .position = position}, in), 2048, 22050);
		};
		const double near = level(0.999f);
		const double top = level(1.f);
		to_be_at_least(expect(near), 1e-4);
		to_be_at_most(expect(std::fabs(20.0 * std::log10(top / near))), 1.0);
	});

	it("hears the ring at the mirrored point, apart from the strike", _ {
		const fp::FdnState apart = fp::Fdn<true>::start(220.f / kRate, 0.4f, 0.5f, 0.2f);
		double differ = 0.0;
		for (std::size_t l = 0; l < 4; ++l) {
			differ = std::max(differ, std::fabs(static_cast<double>(apart.in[l]) - apart.out[l]));
		}
		to_be_at_least(expect(differ), 0.1);
		const fp::FdnState middle = fp::Fdn<true>::start(220.f / kRate, 0.4f, 0.5f, 0.5f);
		for (std::size_t l = 0; l < 4; ++l) {
			to_be_at_most(expect(std::fabs(static_cast<double>(middle.in[l]) - middle.out[l])), 1e-6);
		}
	});

	it("plays its top note at a period of 6 samples", _ {
		const fp::FdnState top = fp::Fdn<true>::start(1.f / 6.f, 0.f, 0.5f, 0.5f);
		expect(top.period).to_equal(6.f);
		const std::vector<f32> in = burst(127 * 8);
		const std::vector<f32> neon = rung<true>({.frequency = 1.f / 6.f, .structure = 0.f}, in, 127);
		const std::vector<f32> scalar = rung<false>({.frequency = 1.f / 6.f, .structure = 0.f}, in, 127);
		double worst = 0.0;
		std::size_t finite = 0;
		for (std::size_t i = 0; i < neon.size(); ++i) {
			worst = std::max(worst, std::fabs(static_cast<double>(neon[i]) - scalar[i]));
			finite += std::isfinite(neon[i]) ? 1 : 0;
		}
		expect(finite).to_equal(neon.size());
		to_be_at_most(expect(worst), 1e-5);
	});

	it("clamps its settings, NaN included", _ {
		const f32 nan = std::numeric_limits<f32>::quiet_NaN();
		for (const f32 v : {-1.f, 2.f, nan}) {
			const std::vector<f32> y = rung<true>(
			    {.structure = v, .character = v, .position = v, .decay = v, .brightness = v}, burst(22050));
			std::size_t finite = 0;
			for (const f32 s : y) {
				finite += std::isfinite(s) ? 1 : 0;
			}
			expect(finite).to_equal(y.size());
		}
	});
});
// clang-format on

DELUGE_SPEC(fdn_spec, fdn_spec_body)
