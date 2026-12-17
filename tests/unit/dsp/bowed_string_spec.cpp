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

// The bowed string: a bowed note sustains at its pitch and level, rings out when the bow lifts, four samples a step as
// the scalar loop does, reads a dirty line as silence, glides, clamps its pitch and its settings, and stays bounded.

#include "dsp/core/flush_to_zero.h"
#include "dsp/core/sample.h"
#include "dsp/float/physical/bowed_string.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <span>
#include <vector>

#include "support/matchers/value_matchers.h" // IWYU pragma: keep — host: use of undeclared identifier 'to_be_at_most'
#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;

namespace {

constexpr f32 kRate = 44100.f;

/// What a bowed voice plays with, a block at a time.
struct Bow {
	f32 frequency = 220.f / kRate;
	f32 position = 0.12f;
	f32 pressure = 0.5f;
	f32 velocity = 0.1f;
	f32 contact = 1.f;
	f32 loss = 0.995f;
	f32 brightness = 0.15f;
};

/// One voice's lines and state, owned here as a pool slot and lane would own them; a view made afresh each block.
template <bool Neon>
struct Voice {
	using String = fp::BowedString<Neon>;
	alignas(16) std::array<f32, String::kLinesFloats> lines{};
	fp::BowedStringState state{};
	bool started = false;

	/// @p n samples of @p in bowed as @p b says into @p out.
	void block(const Bow& b, const f32* in, f32* out, std::size_t n) {
		if (!started) {
			state = String::start(b.frequency);
			started = true;
		}
		String string{std::span{lines}, state};
		string.set_tone(b.loss, b.brightness);
		string.set_bow(b.position, b.pressure, b.velocity, b.contact);
		string.glide_to(b.frequency);
		string.render(in, out, n);
	}
};

/// @p seconds of a bow held as @p b, then from @p lift_at seconds on lifted (contact 0), in blocks of @p block.
template <bool Neon>
[[nodiscard]] std::vector<f32> bowed(const Bow& b, f32 seconds, f32 lift_at = 1e9f, std::size_t block = 128) {
	Voice<Neon> voice;
	const auto n = static_cast<std::size_t>(seconds * kRate);
	std::vector<f32> in(n, 0.f);
	std::vector<f32> out(n);
	for (std::size_t at = 0; at < n; at += block) {
		Bow now = b;
		now.contact = static_cast<f32>(at) / kRate >= lift_at ? 0.f : b.contact;
		voice.block(now, in.data() + at, out.data() + at, std::min(block, n - at));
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

/// The period, in samples, of @p y over [from, from + span): the autocorrelation's peak near @p guess, refined by a
/// parabola through it and its neighbours, the window's mean taken off first.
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

[[nodiscard]] double cents(double want_period, double got_period) {
	return 1200.0 * std::log2(want_period / got_period);
}

} // namespace

// clang-format off
describe bowed_string_spec_body("BowedString", ${
	fp::FlushToZero ftz;

	it("sustains a bowed note at its pitch within a cent", _ {
		for (const f32 hz : {110.f, 220.f, 440.f}) {
			const std::vector<f32> y = bowed<true>({.frequency = hz / kRate}, 3.f);
			const double want = kRate / hz;
			to_be_at_most(expect(std::fabs(cents(want, period(y, 88200, 8192, want)))), 1.0);
		}
	});

	it("holds its level while bowed", _ {
		const std::vector<f32> y = bowed<true>({}, 3.f);
		const double second = rms(y, 44100, 88200);
		const double third = rms(y, 88200, 132300);
		to_be_at_least(expect(second), 1e-3);
		to_be_at_most(expect(std::fabs(20.0 * std::log10(third / second))), 1.0);
	});

	it("rings out when the bow lifts", _ {
		// A loss of 0.98 a pass at 220 Hz: a T60 of about 1.5 s, so 0.75–1 s after the lift it is ~30 dB down
		const std::vector<f32> y = bowed<true>({.loss = 0.98f}, 2.f, 1.f);
		const double before = rms(y, 44100 - 4410, 44100);
		to_be_at_most(expect(rms(y, 88200 - 11025, 88200)), before * 0.1);
	});

	it("steps four samples at a time as the scalar loop does, gliding or not", _ {
		for (const bool gliding : {false, true}) {
			const auto run = [&]<bool Neon>() {
				Voice<Neon> voice;
				std::vector<f32> in(127 * 60, 0.f);
				std::vector<f32> out(in.size());
				for (std::size_t at = 0, b = 0; at < in.size(); at += 127, ++b) {
					Bow now{};
					now.frequency = gliding ? (220.f + static_cast<f32>(b)) / kRate : 220.f / kRate;
					now.velocity = 0.1f * std::min(static_cast<f32>(b + 1) / 8.f, 1.f);
					voice.block(now, in.data() + at, out.data() + at, 127);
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
		}
	});

	it("reads a dirty line as silence", _ {
		Voice<true> voice;
		voice.lines.fill(1e3f);
		std::vector<f32> in(1024, 0.f);
		std::vector<f32> out(in.size());
		for (std::size_t at = 0; at < in.size(); at += 128) {
			voice.block({.velocity = 0.f, .contact = 0.f}, in.data() + at, out.data() + at, 128);
		}
		double worst = 0.0;
		for (const f32 v : out) {
			worst = std::max(worst, std::fabs(static_cast<double>(v)));
		}
		expect(worst).to_equal(0.0);
	});

	it("glides to its new pitch", _ {
		Voice<true> voice;
		const std::size_t n = 44100 * 2;
		std::vector<f32> in(n, 0.f);
		std::vector<f32> y(n);
		for (std::size_t at = 0, b = 0; at + 128 <= n; at += 128, ++b) {
			const f32 progress = std::clamp((static_cast<f32>(b) - 100.f) / 64.f, 0.f, 1.f);
			voice.block({.frequency = (220.f + (110.f * progress)) / kRate}, in.data() + at, y.data() + at, 128);
		}
		const double want = kRate / 330.0;
		to_be_at_most(expect(std::fabs(cents(want, period(y, n - 12000, 8192, want)))), 1.0);
	});

	it("clamps pitch below its lowest", _ {
		const std::vector<f32> y = bowed<true>({.frequency = 20.f / kRate}, 3.f);
		const double want = 1016.0;
		to_be_at_most(expect(std::fabs(cents(want, period(y, 88200, 16384, want)))), 1.0);
	});

	it("stays bounded at the top and at an extreme bow speed", _ {
		for (const Bow b : {Bow{.frequency = 1.f / 12.f, .position = 0.5f}, Bow{.velocity = 10.f}}) {
			const std::vector<f32> y = bowed<true>(b, 1.f);
			std::size_t finite = 0;
			double top = 0.0;
			for (const f32 v : y) {
				finite += std::isfinite(v) ? 1 : 0;
				top = std::max(top, std::fabs(static_cast<double>(v)));
			}
			expect(finite).to_equal(y.size());
			to_be_at_most(expect(top), 4.0);
		}
	});

	it("agrees NEON and scalar at the top note, the bow at either end", _ {
		for (const f32 position : {0.f, 0.5f, 1.f}) {
			const Bow b{.frequency = 1.f / 12.f, .position = position};
			const std::vector<f32> neon = bowed<true>(b, 0.25f, 1e9f, 127);
			const std::vector<f32> scalar = bowed<false>(b, 0.25f, 1e9f, 127);
			double worst = 0.0;
			double top = 0.0;
			for (std::size_t i = 0; i < neon.size(); ++i) {
				worst = std::max(worst, std::fabs(static_cast<double>(neon[i]) - scalar[i]));
				top = std::max(top, std::fabs(static_cast<double>(neon[i])));
			}
			to_be_at_most(expect(worst), 1e-5);
			to_be_at_most(expect(top), 4.0);
		}
	});

	it("clamps its settings, NaN included", _ {
		const f32 nan = std::numeric_limits<f32>::quiet_NaN();
		for (const f32 v : {-1.f, 2.f, nan}) {
			const std::vector<f32> y =
			    bowed<true>({.position = v, .pressure = v, .loss = v, .brightness = v}, 0.5f);
			std::size_t finite = 0;
			for (const f32 s : y) {
				finite += std::isfinite(s) ? 1 : 0;
			}
			expect(finite).to_equal(y.size());
		}
	});
});
// clang-format on

DELUGE_SPEC(bowed_string_spec, bowed_string_spec_body)
