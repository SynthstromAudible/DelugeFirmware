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
// The envelope's is held the same way, each run against its map stepped in double: within a run of 128 the exact
// steps drift to 3.6e-6 (a slope near 1 keeps every rounding), the closed form to 3.7e-7.
// The stages that wrap them (SvfStage, AmpStage, FilterAmpStage on SvfAmp) are held the same way, against their chain
// stepped in double.
// Measured 2026-12-11 (x86; the A9 under qemu passes the same examples): over the grid, look-ahead's outputs were the
// nearer to double in every cell (fc 0.3, Q 40: exact 8.3e-6, ahead 7.1e-6; fc 0.49, Q 40: 1.1e-5 against 3.7e-6).

#include "dsp/core/flush_to_zero.h"
#include "dsp/core/pack_f32.h"
#include "dsp/core/sample.h"
#include "dsp/core/sample_lanes.h"
#include "dsp/float/envelope/envelope.h"
#include "dsp/float/filter/svf.h"
#include "synth/pool/blep_voice.h"
#include "synth/pool/filter_amp_stage.h"
#include "synth/pool/stage.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <random>
#include <span>
#include <utility>
#include <vector>

#include "support/spec_main.h"
#include <cppspec.hpp>

namespace dsp = deluge::dsp;
namespace fp = deluge::dsp::fp;
namespace pool = deluge::synth::fp;

#pragma clang fp contract(off) reassociate(off) reciprocal(off)

namespace {

using dsp::f32;
using P4 = dsp::Pack<f32, 4>;
using Svf = fp::Svf;

constexpr std::size_t kSecond = 48000;
constexpr std::size_t kGroup = 4;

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

using Envelope = fp::Envelope;

/// What an envelope's two renders came to: each one's largest |difference| from its runs in double (each run's map,
/// from where its prepare_run anchored it), and the block ends where their stage (index, pending gates) differed.
struct EnvelopeErrors {
	double exact = 0.;
	double ahead = 0.;
	std::size_t stage_mismatches = 0;
	std::size_t compared = 0;
	/// Whether look-ahead is no further from double than the exact steps are, plus the form's bound.
	[[nodiscard]] bool within() const { return ahead <= exact + static_cast<double>(Envelope::kLookAheadBound); }
};

[[nodiscard]] bool same_bits(f32 a, f32 b) {
	return std::bit_cast<uint32_t>(a) == std::bit_cast<uint32_t>(b);
}

/// One block of @p n samples as a pool takes it (run_length, prepare_run, the run's samples), looking ahead or not;
/// returns its largest |difference| from each run's map stepped in double.
[[nodiscard]] double envelope_block(const Envelope::Coefficients& c, Envelope::State& s, std::size_t n, bool ahead) {
	double worst = 0.;
	for (std::size_t i = 0; i < n;) {
		const std::size_t m = Envelope::run_length(c, s, n - i);
		Envelope::prepare_run(c, s, m);
		auto v = static_cast<double>(s.v);
		auto b = static_cast<double>(s.b);
		const auto a = static_cast<double>(s.a);
		const auto dc = static_cast<double>(s.c);
		const auto against = [&](f32 got) {
			b += dc;
			v = b + (v * a);
			worst = std::max(worst, std::fabs(static_cast<double>(got) - v));
		};
		std::size_t j = 0;
		if (ahead) {
			const Envelope::LookAhead l = Envelope::look_ahead(s);
			for (; j + 4 <= m; j += 4) {
				const P4 y = Envelope::step4(l, s);
				for (std::size_t k = 0; k < 4; ++k) {
					against(y.get(k));
				}
			}
		}
		for (; j < m; ++j) {
			against(Envelope::step<f32>(c, {}, s));
		}
		i += m;
	}
	return worst;
}

/// @p program for @p seconds through blocks cycling over @p blocks, exactly and looking ahead (each run's groups of
/// four through look_ahead and step4, its m mod 4 samples through step). The gate goes off at 40% of the hold, on
/// again at 60% (an attack from the level reached), and a fade starts at 85%.
[[nodiscard]] EnvelopeErrors envelope_errors(const fp::Program& program, std::span<const std::size_t> blocks,
                                             std::size_t seconds) {
	const Envelope::Coefficients c = Envelope::coefficients({.program = program});
	Envelope::State exact{};
	Envelope::State ahead{};
	Envelope::gate_on(c, exact);
	Envelope::gate_on(c, ahead);
	const std::size_t total = seconds * kSecond;
	EnvelopeErrors d;
	bool off = false;
	bool on_again = false;
	bool faded = false;
	std::size_t at = 0;
	for (std::size_t b = 0; at < total; ++b) {
		if (!off && at >= total * 4 / 10) {
			Envelope::gate_off(c, exact);
			Envelope::gate_off(c, ahead);
			off = true;
		}
		if (!on_again && at >= total * 6 / 10) {
			Envelope::gate_on(c, exact);
			Envelope::gate_on(c, ahead);
			on_again = true;
		}
		if (!faded && at >= total * 85 / 100) {
			Envelope::fade(exact, 2400.f);
			Envelope::fade(ahead, 2400.f);
			faded = true;
		}
		const std::size_t n = blocks[b % blocks.size()];
		d.exact = std::max(d.exact, envelope_block(c, exact, n, false));
		d.ahead = std::max(d.ahead, envelope_block(c, ahead, n, true));
		d.stage_mismatches +=
		    (same_bits(exact.index, ahead.index) && same_bits(exact.gate, ahead.gate)
		     && same_bits(exact.release_gate, ahead.release_gate) && same_bits(exact.fade_gate, ahead.fade_gate))
		        ? 0
		        : 1;
		d.compared += n;
		at += n;
	}
	return d;
}

/// The chain a pool stage computes, stepped in double from the same float coefficients: the SVF (its block's gains,
/// the sound's response) and the envelope (each run's map, from where its prepare_run anchored it), then the gain.
/// One per render, since a render's runs are anchored from its own levels.
struct DoubleChain {
	bool svf = false;
	bool envelope = false;
	Svf::Mode mode = Svf::Mode::LOW_PASS;
	double a1 = 0., a2 = 0., a3 = 0., k = 0.;
	double ic1 = 0., ic2 = 0.;
	double v = 0., b = 0., a = 1., c = 0.;
	double gain = 1.;

	void filter(const Svf::Coefficients& coefficients, Svf::Mode response) {
		svf = true;
		mode = response;
		a1 = coefficients.a1;
		a2 = coefficients.a2;
		a3 = coefficients.a3;
		k = coefficients.k;
	}
	void run(const Envelope::State& s) {
		envelope = true;
		v = s.v;
		b = s.b;
		a = s.a;
		c = s.c;
	}
	[[nodiscard]] double operator()(f32 in) {
		double y = in;
		if (svf) {
			const double v3 = y - ic2;
			const double v1 = (a1 * ic1) + (a2 * v3);
			const double v2 = ic2 + (a2 * ic1) + (a3 * v3);
			ic1 = (2. * v1) - ic1;
			ic2 = (2. * v2) - ic2;
			switch (mode) {
			case Svf::Mode::LOW_PASS:
				y = v2;
				break;
			case Svf::Mode::BAND_PASS:
				y = v1;
				break;
			case Svf::Mode::HIGH_PASS:
				y = y - (k * v1) - v2;
				break;
			default:
				y = y - (k * v1);
				break;
			}
		}
		if (envelope) {
			b += c;
			v = b + (v * a);
			y = (y * v) * gain;
		}
		return y;
	}
};

/// What a stage's double chain reads from its block, sound and run (an overload per stage).
void block_into(DoubleChain& d, const pool::SvfStage::Shared& shared, const pool::SvfStage::BlockT<f32>& block) {
	d.filter(block, shared.mode);
}
void block_into(DoubleChain& d, const pool::AmpStage::Shared& /*shared*/, const pool::AmpStage::BlockT<f32>& block) {
	d.gain = block.gain;
}
void block_into(DoubleChain& d, const pool::FilterAmpStage::Shared& shared,
                const pool::FilterAmpStage::BlockT<f32>& block) {
	d.filter(block.svf, shared.svf);
	d.gain = block.gain;
}
void run_into(DoubleChain& /*d*/, const pool::SvfStage::StateT<f32>& /*state*/) {
}
void run_into(DoubleChain& d, const pool::AmpStage::StateT<f32>& state) {
	d.run(state);
}
void run_into(DoubleChain& d, const pool::FilterAmpStage::StateT<f32>& state) {
	d.run(state.envelope);
}

/// One block of @p io through stage S as render_block steps it (begin, each run on a loop copy of the state), or as a
/// Mono bank's look-ahead tail does (@p ahead: the stepper's look once a block, look_run after each prepare_run, a
/// run's groups of four through step4 and its m mod 4 samples through step); returns the largest |difference| from
/// @p d. False in `stepped` when the sound's stepper has no look-ahead form.
template <class S>
double stage_block(const typename S::Shared& shared, const typename S::template CoefficientsT<f32>& c,
                   const typename S::template BlockT<f32>& b, typename S::template StateT<f32>& s, std::span<f32> io,
                   bool ahead, DoubleChain& d, bool& stepped) {
	const std::size_t n = io.size();
	const auto p = S::begin(shared, c, b, s, n);
	block_into(d, shared, b);
	double worst = 0.;
	stepped = !ahead;
	S::with_stepper(shared, [&]<class St>(const St& /*stepper*/) {
		if constexpr (pool::look_ahead_stepper<St, S>) {
			typename St::LookT l = St::look(c, b, p);
			for (std::size_t i = 0; i < n;) {
				const std::size_t m = S::run_length(shared, c, s, n - i);
				S::prepare_run(shared, c, s, m);
				St::look_run(l, c, s);
				run_into(d, s);
				std::array<double, kGroup> want{};
				auto looped = dsp::detail::looped(s);
				std::size_t j = 0;
				if (ahead) {
					stepped = true;
					for (; j + 4 <= m; j += 4) {
						for (std::size_t q = 0; q < 4; ++q) {
							want[q] = d(io[i + j + q]);
						}
						St::step4(l, c, b, p, looped, P4::load(&io[i + j])).store(&io[i + j]);
						for (std::size_t q = 0; q < 4; ++q) {
							worst = std::max(worst, std::fabs(static_cast<double>(io[i + j + q]) - want[q]));
						}
					}
				}
				for (; j < m; ++j) {
					const double w = d(io[i + j]);
					io[i + j] = St::template step<f32>(c, b, p, looped, io[i + j]);
					worst = std::max(worst, std::fabs(static_cast<double>(io[i + j]) - w));
				}
				dsp::detail::copy_stepped(s, looped);
				i += m;
			}
		}
	});
	return worst;
}

/// How far a stage's two renders are from its chain in double over 10 s of noise in blocks of 1…128, the part
/// released at 40% of the hold; and the samples where the exact render (stage_block) was not render_block's bits.
struct StageErrors {
	double exact = 0.;
	double ahead = 0.;
	std::size_t render_block_mismatches = 0;
	bool stepped = true;
	/// Whether look-ahead is no further from double than the exact steps are, plus 2^-18.
	[[nodiscard]] bool within() const { return stepped && ahead <= exact + 0x1p-18; }
};

template <class S>
[[nodiscard]] StageErrors stage_errors(const typename S::Shared& shared,
                                       const typename S::template CoefficientsT<f32>& c,
                                       const typename S::template BlockT<f32>& b,
                                       const typename S::template StateT<f32>& start, std::span<const f32> x) {
	constexpr std::array<std::size_t, 8> kBlocks{1, 2, 3, 4, 5, 7, 33, 128};
	auto exact = start;
	auto ahead = start;
	auto reference = start;
	DoubleChain de;
	DoubleChain da;
	StageErrors r;
	bool released = false;
	std::size_t at = 0;
	for (std::size_t k = 0; at + 128 <= x.size(); ++k) {
		if constexpr (pool::has_release<S>) {
			if (!released && at >= x.size() * 4 / 10) {
				S::release(shared, c, exact, 0);
				S::release(shared, c, ahead, 0);
				S::release(shared, c, reference, 0);
				released = true;
			}
		}
		const std::size_t n = kBlocks[k % kBlocks.size()];
		const auto from = x.begin() + static_cast<std::ptrdiff_t>(at);
		std::vector<f32> e(from, from + static_cast<std::ptrdiff_t>(n));
		std::vector<f32> a = e;
		std::vector<f32> rb = e;
		bool stepped = false;
		r.exact = std::max(r.exact, stage_block<S>(shared, c, b, exact, std::span{e}, false, de, stepped));
		r.ahead = std::max(r.ahead, stage_block<S>(shared, c, b, ahead, std::span{a}, true, da, stepped));
		r.stepped = r.stepped && stepped;
		S::render_block(shared, c, b, reference, std::span{rb});
		for (std::size_t i = 0; i < n; ++i) {
			r.render_block_mismatches += same_bits(e[i], rb[i]) ? 0 : 1;
		}
		at += n;
	}
	return r;
}

/// Names a LookAhead and a bound but has no step4: not a look-ahead kernel.
struct NamesOnly {
	struct State {};
	struct LookAhead {};
	static constexpr f32 kLookAheadBound = 0x1p-18f;
};

} // namespace

// clang-format off
describe look_ahead_spec_body("Look-ahead forms", ${
	dsp::fp::FlushToZero ftz;
	const std::vector<f32> held = noise(10 * kSecond, 7);
	const std::vector<f32> second = noise(kSecond, 11);

	it("declares the SVF a look-ahead kernel", _ {
		expect(dsp::look_ahead_kernel<Svf>).to_equal(true);
	});

	it("does not take a kernel that names the forms' types without step4 for a look-ahead kernel", _ {
		expect(dsp::look_ahead_kernel<NamesOnly>).to_equal(false);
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
	it("steps the envelope four samples at a time no further from its runs in double than its steps, every stage", _ {
		constexpr std::array<std::size_t, 8> kBlocks{1, 2, 3, 4, 5, 7, 33, 128};
		const std::array<fp::Program, 4> programs{
		    fp::adsr(4800.f, 24000.f, 0.5f, 9600.f, {}),
		    fp::adsr(4800.f, 24000.f, 0.5f, 9600.f, {.attack = 0.f, .decay = 0.f, .release = 0.f}),
		    fp::adsr(9.f, 80.f, 0.3f, 110.f, {.attack = -6.f, .decay = 12.f, .release = 24.f}),
		    fp::ad(1.f, 400000.f, {.attack = 0.f, .decay = 4.f})};
		std::size_t over = 0;
		std::size_t stage = 0;
		std::size_t compared = 0;
		for (const fp::Program& p : programs) {
			const EnvelopeErrors d = envelope_errors(p, kBlocks, 10);
			over += d.within() ? 0 : 1;
			stage += d.stage_mismatches;
			compared += d.compared;
		}
		expect(compared).to_be_greater_than(std::size_t{(4 * 10 * kSecond) - 1});
		expect(over).to_equal(std::size_t{0});
		expect(stage).to_equal(std::size_t{0});
	});

	it("leaves the envelope's offset where four steps leave it, bit for bit, whatever its map", _ {
		std::mt19937 rng{3};
		std::uniform_real_distribution<f32> unit{0.f, 1.f};
		std::size_t mismatches = 0;
		for (int t = 0; t < 10000; ++t) {
			Envelope::State s{};
			s.v = unit(rng);
			s.a = t % 3 == 0 ? 1.f : 1.f - (unit(rng) * 0.01f);
			s.b = unit(rng) - 0.5f;
			s.c = t % 3 == 2 ? 0.f : (unit(rng) - 0.5f) * 1e-4f;
			Envelope::State stepped = s;
			const Envelope::LookAhead l = Envelope::look_ahead(s);
			static_cast<void>(Envelope::step4(l, s));
			for (int k = 0; k < 4; ++k) {
				static_cast<void>(Envelope::step<f32>({}, {}, stepped));
			}
			mismatches += same_bits(s.b, stepped.b) ? 0 : 1;
		}
		expect(mismatches).to_equal(std::size_t{0});
	});

	it("declares the envelope a look-ahead kernel", _ {
		expect(dsp::look_ahead_kernel<Envelope>).to_equal(true);
	});
	it("steps SvfStage, AmpStage and FilterAmpStage's SvfAmp four at a time no further from double than their steps", _ {
		const pool::NoteOn on{.note = 57.f, .velocity = 0.9f};
		const pool::AmpStage::SettingsT amp{
		    .program = Envelope::coefficients({.program = fp::adsr(480.f, 24000.f, 0.5f, 9600.f, {})})};
		std::size_t over = 0;
		std::size_t mismatches = 0;
		const auto tally = [&](const StageErrors& r) {
			over += r.within() ? 0 : 1;
			mismatches += r.render_block_mismatches;
		};
		for (const f32 q : {0.9f, 8.f, 40.f}) {
			for (const Svf::Mode mode : {Svf::Mode::LOW_PASS, Svf::Mode::HIGH_PASS}) {
				const Svf::Coefficients svf = Svf::coefficients({.cutoff = 0.02f, .q = q});
				tally(stage_errors<pool::SvfStage>({.mode = mode}, {}, svf, {}, held));
				pool::FilterAmpStage::BlockT<f32> block{};
				block.gain = 0.8f;
				block.svf = svf;
				const pool::FilterAmpStage::Shared shared{.svf = mode};
				tally(stage_errors<pool::FilterAmpStage>(shared, pool::FilterAmpStage::coefficients(shared, amp, on),
				                                         block, pool::FilterAmpStage::start(shared, amp, on), held));
			}
		}
		tally(stage_errors<pool::AmpStage>({}, pool::AmpStage::coefficients({}, amp, on), {.gain = 0.8f},
		                                   pool::AmpStage::start({}, amp, on), held));
		expect(over).to_equal(std::size_t{0});
		expect(mismatches).to_equal(std::size_t{0});
	});

	it("holds SvfStage and SvfAmp to double at the lowest cutoffs, Q 40, rung by an A0 square, where the exact pool drifts", _ {
		// The pool's 2^-17 against the exact pool cannot hold here: the exact render drifts from double by ~6e-4 at
		// fc 1/48000 (the owner's ruling, 2026-12-11: the double-reference criterion governs this corner).
		std::vector<f32> square(10 * kSecond);
		for (std::size_t i = 0; i < square.size(); ++i) {
			square[i] = (i % 1746) < 873 ? 0.5f : -0.5f; // 27.5 Hz at 48 kHz
		}
		const pool::NoteOn on{.note = 21.f, .velocity = 1.f};
		const pool::AmpStage::SettingsT amp{
		    .program = Envelope::coefficients({.program = fp::adsr(480.f, 24000.f, 0.5f, 9600.f, {})})};
		std::size_t over = 0;
		double exact_worst = 0.;
		const auto tally = [&](const StageErrors& r) {
			over += r.within() ? 0 : 1;
			exact_worst = std::max(exact_worst, r.exact);
		};
		for (const f32 fc : {1.f / 48000.f, 0.0005f}) {
			for (const Svf::Mode mode : {Svf::Mode::LOW_PASS, Svf::Mode::HIGH_PASS}) {
				const Svf::Coefficients svf = Svf::coefficients({.cutoff = fc, .q = 40.f});
				tally(stage_errors<pool::SvfStage>({.mode = mode}, {}, svf, {}, square));
				pool::FilterAmpStage::BlockT<f32> block{};
				block.gain = 0.8f;
				block.svf = svf;
				const pool::FilterAmpStage::Shared shared{.svf = mode};
				tally(stage_errors<pool::FilterAmpStage>(shared, pool::FilterAmpStage::coefficients(shared, amp, on),
				                                         block, pool::FilterAmpStage::start(shared, amp, on), square));
			}
		}
		expect(over).to_equal(std::size_t{0});
		expect(exact_worst).to_be_greater_than(0x1p-17); // the corner is one: the exact render is off double here
	});

	it("has look-ahead steppers on SvfAmp, and none on the LPG paths", _ {
		using pool::FilterAmpPath;
		using pool::FilterAmpStage;
		expect(pool::look_ahead_stepper<FilterAmpStage::Stepper<FilterAmpPath::SvfAmp, Svf::Mode::NOTCH>, FilterAmpStage>)
		    .to_equal(true);
		expect(pool::look_ahead_stepper<FilterAmpStage::Stepper<FilterAmpPath::LpgFollow, Svf::Mode::LOW_PASS>,
		                                FilterAmpStage>)
		    .to_equal(false);
		expect(pool::look_ahead_stepper<FilterAmpStage::Stepper<FilterAmpPath::LpgStrike, Svf::Mode::LOW_PASS>,
		                                FilterAmpStage>)
		    .to_equal(false);
		expect(pool::look_ahead_stepper<pool::AmpStage::Stepper, pool::AmpStage>).to_equal(true);
		expect(pool::look_ahead_stepper<pool::SvfStage::Stepper<Svf::Mode::BAND_PASS>, pool::SvfStage>).to_equal(true);
	});
});
// clang-format on

DELUGE_SPEC(look_ahead_spec, look_ahead_spec_body)
