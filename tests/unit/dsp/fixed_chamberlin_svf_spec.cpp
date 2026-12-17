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

// fixed::ChamberlinSvf: its resonance, its two passes, punch and the clamp; per sample against MI's Svf in exact
// arithmetic (tier 1), and against MI's own Svf by ring pitch, decay and band spectrum (tier 2), on the bass drum's
// resonator, the snare's bodies and noise filter, and the hat's filters, each driven as the MI original drives it.

#include "dsp/core/fixed_point.h"
#include "dsp/core/kernel.h"
#include "dsp/core/sample.h"
#include "dsp/fixed/filter/chamberlin_svf.h"

#include "analog_drum_exact_models.h"
#include "analog_drum_kernel_records.h"
#include "analog_drum_spec_helpers.h"
#include "dsp/core/mono.h"
#include "reference_mi_drums.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <span>
#include <type_traits>
#include <vector>

#include "support/matchers/value_matchers.h" // IWYU pragma: keep — host: use of undeclared identifier 'to_be_at_most'
#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;
using namespace deluge::dsp::fixed;
using namespace deluge::dsp::test::analog_drum;
namespace ref = deluge::dsp::test::mi_drums_ref;

namespace {

static_assert(processor_kernel<ChamberlinSvf<1>>);
static_assert(processor_kernel<ChamberlinSvf<2>>);
static_assert(!std::is_polymorphic_v<ChamberlinSvf<1>>);

constexpr f32 kRate = 48000.F;
using Mode = ChamberlinSvfMode;

/// @brief @p in through a Mono of ChamberlinSvf<P> in blocks of 128.
template <int P>
std::vector<Q<27>> run(const typename ChamberlinSvf<P>::Settings& s, const std::vector<Q<27>>& in,
                       Mono<ChamberlinSvf<P>>* keep = nullptr) {
	Mono<ChamberlinSvf<P>> local{s};
	Mono<ChamberlinSvf<P>>& m = keep != nullptr ? *keep : local;
	if (keep != nullptr) {
		m.configure(s);
	}
	std::vector<Q<27>> out(in.size());
	for (std::size_t i = 0; i < in.size(); i += 128) {
		const std::size_t n = std::min<std::size_t>(128, in.size() - i);
		m.render_block(std::span<const Q<27>>{in}.subspan(i, n), std::span{out}.subspan(i, n));
	}
	return out;
}

std::vector<Q<27>> impulse(std::size_t n, Q<27> height) {
	std::vector<Q<27>> x(n, Q<27>{});
	x[0] = height;
	return x;
}

std::vector<Q<27>> to_q27(std::span<const int32_t> words) {
	std::vector<Q<27>> out(words.size());
	for (std::size_t i = 0; i < words.size(); ++i) {
		out[i] = from_mi(words[i]);
	}
	return out;
}

std::vector<double> to_units(std::span<const Q<27>> x) {
	std::vector<double> out(x.size());
	for (std::size_t i = 0; i < x.size(); ++i) {
		out[i] = mi_units(x[i]);
	}
	return out;
}

/// @brief One filter as the MI original drives it: its input in MI units, its MI settings, its passes and tap.
struct Drive {
	std::vector<int32_t> input;
	int32_t frequency; ///< MI's frequency_, 1/128 semitone.
	int32_t resonance; ///< MI's resonance_.
	int32_t punch;     ///< MI's punch_ (0..255).
	int passes;
	ref::SvfMode mode;
	const char* name;
};

std::vector<int32_t> bass_drum_excitation(std::size_t n) {
	ref::Excitation up;
	ref::Excitation down;
	up.Init();
	up.set_delay(0);
	up.set_decay(3340);
	down.Init();
	down.set_delay(48);
	down.set_decay(3072);
	up.Trigger(12 * 32768 * 0.7);
	down.Trigger(-19662 * 0.7);
	std::vector<int32_t> x(n);
	for (int32_t& v : x) {
		v = up.Process();
		v += !down.done() ? 16384 : 0;
		v += down.Process();
	}
	return x;
}

std::vector<int32_t> snare_excitation(int which, std::size_t n) {
	ref::Excitation a;
	ref::Excitation b;
	a.Init();
	b.Init();
	if (which == 1) {
		a.set_delay(0);
		a.set_decay(1536);
		b.set_delay(48);
		b.set_decay(3072);
		a.Trigger(15 * 32768);
		b.Trigger(-1 * 32768);
	}
	else {
		b.set_delay(48);
		b.set_decay(1200);
		b.Trigger(13107);
	}
	std::vector<int32_t> x(n);
	for (int32_t& v : x) {
		v = which == 1 ? a.Process() : 0;
		v += b.Process();
		v += !b.done() ? (which == 1 ? 2621 : 13107) : 0;
	}
	return x;
}

std::vector<int32_t> stmlib_noise(std::size_t n) {
	ref::StmlibRandom r;
	std::vector<int32_t> x(n);
	for (int32_t& v : x) {
		v = r.next();
	}
	return x;
}

std::vector<int32_t> hat_squares(std::size_t n) {
	std::array<uint32_t, 6> phase{};
	std::vector<int32_t> x(n);
	for (int32_t& v : x) {
		int32_t sum = 0;
		for (std::size_t k = 0; k < 6; ++k) {
			phase[k] += ref::HighHat::kIncrements[k];
			sum += static_cast<int32_t>(phase[k] >> 31);
		}
		v = sum << 12;
	}
	return x;
}

/// @brief Every filter of the four drums' grid, as the MI original drives it, over @p n samples.
std::vector<Drive> drives(std::size_t n) {
	std::vector<Drive> out;
	const std::vector<int32_t> bd = bass_drum_excitation(n);
	for (const uint16_t freq : {uint16_t{0}, uint16_t{32768}, uint16_t{65535}}) {
		for (const uint16_t punch : {uint16_t{0}, uint16_t{65535}}) {
			for (const uint16_t decay : {uint16_t{0}, uint16_t{65535}}) {
				ref::BassDrum d;
				d.Init();
				const std::array<uint16_t, 4> knobs{freq, punch, 32768, decay};
				d.Configure(knobs.data(), ref::CONTROL_MODE_FULL);
				out.push_back({bd, d.frequency(), d.resonator().resonance(), d.resonator().punch(), 1, ref::SVF_MODE_BP,
				               "bass drum"});
			}
		}
	}
	ref::StmlibRandom unused;
	for (const uint16_t freq : {uint16_t{0}, uint16_t{32768}, uint16_t{65535}}) {
		for (const uint16_t decay : {uint16_t{0}, uint16_t{65535}}) {
			ref::SnareDrum d{unused};
			d.Init();
			const std::array<uint16_t, 4> knobs{freq, 0, 32768, decay};
			d.Configure(knobs.data(), ref::CONTROL_MODE_FULL);
			out.push_back({snare_excitation(1, n), d.body_1().frequency(), d.body_1().resonance(), 0, 1,
			               ref::SVF_MODE_BP, "snare body 1"});
			out.push_back({snare_excitation(2, n), d.body_2().frequency(), d.body_2().resonance(), 0, 1,
			               ref::SVF_MODE_BP, "snare body 2"});
			out.push_back(
			    {stmlib_noise(n), d.noise().frequency(), d.noise().resonance(), 0, 1, ref::SVF_MODE_BP, "snare noise"});
		}
	}
	out.push_back({hat_squares(n), 105 << 7, 24000, 0, 2, ref::SVF_MODE_BP, "hat noise"});
	out.push_back({hat_squares(n), 110 << 7, 0, 0, 2, ref::SVF_MODE_HP, "hat coloration"});
	return out;
}

Mode mode_of(ref::SvfMode m) {
	return m == ref::SVF_MODE_BP ? Mode::BAND : (m == ref::SVF_MODE_HP ? Mode::HIGH : Mode::LOW);
}

template <int P>
typename ChamberlinSvf<P>::Settings settings_of(const Drive& d, uint8_t truncate_bits = 0, f32 rate = kRate) {
	return {.cutoff_hz = static_cast<f32>(note_hz(d.frequency)),
	        .resonance = static_cast<f32>(resonance_of(d.resonance)),
	        .punch = static_cast<f32>(d.punch) / 256.F,
	        .sample_rate = rate,
	        .mode = mode_of(d.mode),
	        .truncate_bits = truncate_bits};
}

/// @brief The kernel on @p d's input, in MI units: at full precision, or truncated to @p truncate_bits.
std::vector<double> kernel_on(const Drive& d, uint8_t truncate_bits = 0) {
	const std::vector<Q<27>> in = to_q27(d.input);
	return to_units(d.passes == 2 ? run<2>(settings_of<2>(d, truncate_bits), in)
	                              : run<1>(settings_of<1>(d, truncate_bits), in));
}

/// @brief MI's Svf, exact, on @p d's input.
std::vector<double> exact_on(const Drive& d) {
	ExactSvf svf = ExactSvf::make(note_hz(d.frequency), resonance_of(d.resonance), d.punch / 256.0, kRate);
	const ExactSvf::Mode mode =
	    d.mode == ref::SVF_MODE_BP ? ExactSvf::BAND : (d.mode == ref::SVF_MODE_HP ? ExactSvf::HIGH : ExactSvf::LOW);
	std::vector<double> out(d.input.size());
	for (std::size_t i = 0; i < out.size(); ++i) {
		const auto x = static_cast<double>(d.input[i]);
		out[i] = svf.process(x, mode);
		if (d.passes == 2) {
			out[i] += svf.process(x, mode);
		}
	}
	return out;
}

/// @brief MI's own Svf on @p d's input.
std::vector<double> mi_on(const Drive& d) {
	ref::Svf svf;
	svf.Init();
	svf.set_frequency(static_cast<int16_t>(d.frequency));
	svf.set_resonance(static_cast<int16_t>(d.resonance));
	// set_punch squares and shifts by 24: feed it the word whose square gives punch_ back.
	svf.set_punch(static_cast<uint16_t>(std::lround(std::sqrt(static_cast<double>(d.punch) * 16777216.0))));
	std::vector<double> out(d.input.size());
	for (std::size_t i = 0; i < out.size(); ++i) {
		int32_t y = 0;
		for (int p = 0; p < d.passes; ++p) {
			y += d.mode == ref::SVF_MODE_BP   ? svf.Process<ref::SVF_MODE_BP>(d.input[i])
			     : d.mode == ref::SVF_MODE_HP ? svf.Process<ref::SVF_MODE_HP>(d.input[i])
			                                  : svf.Process<ref::SVF_MODE_LP>(d.input[i]);
		}
		out[i] = y;
	}
	return out;
}

bool within(double a, double b, double fraction, double floor_abs = 0.0) {
	return std::fabs(a - b) <= std::max(fraction * std::fabs(b), floor_abs);
}

} // namespace

// clang-format off
describe fixed_chamberlin_svf_spec_body("fixed::ChamberlinSvf, MI's clamped SVF with punch", ${
	it("the band-pass peaks at its cutoff", _ {
		for (const f32 hz : {200.F, 1000.F, 5000.F}) {
			const std::vector<Q<27>> out =
			    run<1>({.cutoff_hz = hz, .resonance = 0.99F, .sample_rate = kRate, .mode = Mode::BAND}, impulse(9600, q<27>(1.0)));
			const double measured = ring_hz<double>(to_units(out), 0, out.size(), kRate);
			expect(within(measured, hz, 0.02)).to_be_true();
		}
	});

	it("two passes reach past fs/8", _ {
		const f32 hz = static_cast<f32>(note_hz(110 << 7));
		const std::vector<Q<27>> one =
		    run<1>({.cutoff_hz = hz, .resonance = 0.99F, .sample_rate = kRate, .mode = Mode::BAND}, impulse(4800, q<27>(1.0)));
		const std::vector<Q<27>> two =
		    run<2>({.cutoff_hz = hz, .resonance = 0.99F, .sample_rate = kRate, .mode = Mode::BAND}, impulse(4800, q<27>(1.0)));
		const double f1 = ring_hz<double>(to_units(one), 0, one.size(), kRate);
		const double f2 = ring_hz<double>(to_units(two), 0, two.size(), kRate);
		expect(f1).to_be_less_than(kRate / 8.0);
		expect(f2).to_be_greater_than(kRate / 8.0);
		expect(within(f2, 2.0 * f1, 0.03)).to_be_true();
	});

	it("punch raises the cutoff with level", _ {
		for (const f32 punch : {0.F, 1.F}) {
			const ChamberlinSvf<1>::Settings s{.cutoff_hz = 60.F, .resonance = 0.99F, .punch = punch, .sample_rate = kRate, .mode = Mode::BAND};
			// A 1 ms pulse, as the bass drum's: loud enough that low passes 1/8, where punch starts to follow it.
			std::vector<Q<27>> soft_in(4800, Q<27>{});
			std::vector<Q<27>> loud_in(4800, Q<27>{});
			std::fill_n(soft_in.begin(), 48, q<27>(0.01));
			std::fill_n(loud_in.begin(), 48, q<27>(4.0));
			const std::vector<Q<27>> soft = run<1>(s, soft_in);
			const std::vector<Q<27>> loud = run<1>(s, loud_in);
			const double f_soft = ring_hz<double>(to_units(soft), 0, 2400, kRate);
			const double f_loud = ring_hz<double>(to_units(loud), 0, 2400, kRate);
			if (punch > 0.F) {
				expect(f_loud).to_be_greater_than(1.05 * f_soft);
			}
			else {
				expect(within(f_loud, f_soft, 0.005)).to_be_true();
			}
		}
	});

	it("the integrators clamp at the rail", _ {
		const Q<27> rail = q<27>(32767.0 / 32768.0);
		Mono<ChamberlinSvf<1>> m;
		const std::vector<Q<27>> in(4800, q<27>(8.0));
		run<1>({.cutoff_hz = 2000.F, .resonance = 0.9F, .sample_rate = kRate, .mode = Mode::LOW}, in, &m);
		to_be_at_most(expect(m.state().low), rail);
		to_be_at_least(expect(m.state().low), neg_sat(rail));
		to_be_at_most(expect(m.state().band), rail);
		to_be_at_least(expect(m.state().band), neg_sat(rail));
		expect(m.state().low).to_equal(rail);
	});

	it("held 8× input at full punch and resonance stays within the rail", _ {
		const Q<27> rail = q<27>(32767.0 / 32768.0);
		for (const Q<27> level : {q<27>(8.0), q<27>(-8.0)}) {
			Mono<ChamberlinSvf<2>> m{{.cutoff_hz = 20000.F, .resonance = 0.999F, .punch = 1.F, .sample_rate = 44100.F, .mode = Mode::HIGH}};
			std::vector<Q<27>> in(1000, level);
			std::vector<Q<27>> out(in.size());
			bool bounded = true;
			for (int block = 0; block < 1000; ++block) {
				for (std::size_t i = 0; i < in.size(); i += 128) {
					const std::size_t n = std::min<std::size_t>(128, in.size() - i);
					m.render_block(std::span<const Q<27>>{in}.subspan(i, n), std::span{out}.subspan(i, n));
				}
				const auto& s = m.state();
				bounded = bounded && s.low <= rail && s.low >= neg_sat(rail) && s.band <= rail && s.band >= neg_sat(rail);
				for (const Q<27> y : out) {
					// HIGH is x − band·damp − low per pass, two passes: within 2 × (8 + 4 + 1).
					bounded = bounded && y <= q<27>(15.99) && y >= q<27>(-15.99);
				}
			}
			expect(bounded).to_be_true();
		}
	});

	it("matches an exact model of MI's Svf within 2 LSB", _ {
		for (const Drive& d : drives(24000)) {
			const double gap = max_gap<double, double>(kernel_on(d), exact_on(d));
			if (gap > 2.0) {
				std::printf("%s f=%d r=%d p=%d gap %.2f\n", d.name, d.frequency, d.resonance, d.punch, gap);
			}
			to_be_at_most(expect(gap), 2.0);
		}
	});

	it("truncated to MI's word, rings at MI's pitch and decays in MI's time", _ {
		for (const Drive& d : drives(48000)) {
			if (d.name[0] == 'h' || d.name[6] == 'n') {
				continue; // The noise filters are judged by their spectrum.
			}
			const std::vector<double> k = kernel_on(d, 12);
			const std::vector<double> p = mi_on(d);
			for (const double db : {20.0, 40.0}) {
				const auto tk = static_cast<double>(decay_point<double>(k, db));
				const auto tp = static_cast<double>(decay_point<double>(p, db));
				if (!within(tk, tp, 0.02, 1.0)) {
					std::printf("%s f=%d r=%d p=%d −%.0f dB at %.0f vs %.0f\n", d.name, d.frequency, d.resonance, d.punch, db, tk, tp);
				}
				expect(within(tk, tp, 0.02, 1.0)).to_be_true();
			}
			const std::size_t end = decay_point<double>(p, 40.0);
			const double fk = ring_hz<double>(k, 480, end, kRate);
			const double fp = ring_hz<double>(p, 480, end, kRate);
			if (!within(fk, fp, 0.01)) {
				std::printf("%s f=%d r=%d p=%d pitch %.2f vs %.2f\n", d.name, d.frequency, d.resonance, d.punch, fk, fp);
			}
			expect(within(fk, fp, 0.01)).to_be_true();
		}
	});

	it("truncated to MI's word, filters noise to MI's spectrum within 1 dB per octave band", _ {
		for (const Drive& d : drives(4096 + 480)) {
			if (!(d.name[0] == 'h' || d.name[6] == 'n')) {
				continue;
			}
			const std::vector<double> k = kernel_on(d, 12);
			const std::vector<double> p = mi_on(d);
			const std::vector<double> bk = octave_bands_db<double>(std::span{k}.subspan(480), kRate, 187.5);
			const std::vector<double> bp = octave_bands_db<double>(std::span{p}.subspan(480), kRate, 187.5);
			for (std::size_t b = 0; b < bk.size(); ++b) {
				if (std::fabs(bk[b] - bp[b]) > 1.0) {
					std::printf("%s band %zu: %.2f vs %.2f dB\n", d.name, b, bk[b], bp[b]);
				}
				to_be_at_most(expect(std::fabs(bk[b] - bp[b])), 1.0);
			}
		}
	});

	it("records", _ {
		const std::vector<Q<27>> in = to_q27(bass_drum_excitation(4800));
		const std::vector<Q<27>> band = run<1>({.cutoff_hz = 52.F, .resonance = 0.97F, .punch = 0.6F, .sample_rate = 44100.F, .mode = Mode::BAND}, in);
		expect(digest(raws<27>(band))).to_equal(records::kChamberlinSvfBand1);
		const std::vector<Q<27>> sq = to_q27(hat_squares(4800));
		const std::vector<Q<27>> high = run<2>({.cutoff_hz = 4700.F, .resonance = 0.5F, .sample_rate = 44100.F, .mode = Mode::HIGH}, sq);
		expect(digest(raws<27>(high))).to_equal(records::kChamberlinSvfHigh2);
	});
});
// clang-format on

DELUGE_SPEC(fixed_chamberlin_svf_spec, fixed_chamberlin_svf_spec_body)
