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

// fp::EventOscillator: MI's event-BLEP oscillators as one kernel. Each mode has MI's character (the harmonic
// levels and the alias floor of the vendored reference, at the same relative pitch); parameter jumps ramp without
// blowing up; the pitch holds; every Poly lane equals its Mono bit for bit; NaN settings clamp; and each mode's output
// is pinned by a digest record.

#include "dsp/core/flush_to_zero.h"
#include "dsp/core/kernel.h"
#include "dsp/core/mono.h"
#include "dsp/core/poly_kernel.h"
#include "dsp/core/sample.h"
#include "dsp/float/osc/event_oscillator.h"

#include "float_kernel_records.h"
#include "reference_mi_macro.h"
#include "spectrum.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <span>
#include <utility>
#include <vector>

#include "macro_spec_helpers.h"
#include "support/matchers/value_matchers.h" // IWYU pragma: keep — host: use of undeclared identifier 'to_be_at_most'
#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;
namespace ref = deluge::dsp::test::mi_macro_ref;
namespace spectrum = deluge::dsp::test::spectrum;
namespace macro = deluge::dsp::test::macro;
using Osc = fp::EventOscillator;
using Mode = fp::EventOscillator::Mode;

// The spec's own float arithmetic (and the reference's) rounds as written under every twin.
#pragma clang fp contract(off) reassociate(off) reciprocal(off)

namespace {

constexpr std::size_t kN = 8192;
constexpr std::size_t kWarm = 4800;

/// A fundamental of about @p hz at 48 kHz, rounded to a whole bin of an 8192-point DFT.
[[nodiscard]] double bins_for(double hz) {
	return std::round(hz * static_cast<double>(kN) / 48000.0);
}

[[nodiscard]] std::vector<f32> ours(const Osc::Settings& s) {
	fp::FlushToZero ftz;
	Mono<Osc> osc{s};
	static_cast<void>(macro::render(osc, kWarm));
	return macro::render(osc, kN);
}

/// MI's reference rendered in its 12-sample blocks, after the same warm-up.
template <class Render>
[[nodiscard]] std::vector<f32> theirs(Render render) {
	std::vector<f32> warm(kWarm);
	for (std::size_t i = 0; i < kWarm; i += 12) {
		render(warm.data() + i, std::min<std::size_t>(12, kWarm - i));
	}
	std::vector<f32> out(kN);
	for (std::size_t i = 0; i < kN; i += 12) {
		render(out.data() + i, std::min<std::size_t>(12, kN - i));
	}
	return out;
}

/// Ours and MI's share a character, read in dB re full scale (a synced wave's fundamental can vanish, so nothing is
/// read relative to it): every harmonic below Nyquist that MI puts above −60 dBFS is within @p tolerance_db of
/// it, the rest stay below −50 dBFS in ours too, and the alias floors are within 3 dB where MI's is above −100 dBFS.
void expect_same_character(auto& self, const std::vector<f32>& a, const std::vector<f32>& b, double f0_bins,
                           double tolerance_db, std::size_t harmonics = 20) {
	const std::vector<double> ma = spectrum::magnitude_spectrum(a);
	const std::vector<double> mb = spectrum::magnitude_spectrum(b);
	for (std::size_t h = 1; h <= harmonics && static_cast<double>(h) * f0_bins < static_cast<double>(kN / 2) - 4.0;
	     ++h) {
		const double la = spectrum::harmonic_db(ma, f0_bins, h);
		const double lb = spectrum::harmonic_db(mb, f0_bins, h);
		if (lb > -60.0) {
			expect(std::fabs(la - lb)).to_be_less_than(tolerance_db);
		}
		else {
			expect(la).to_be_less_than(-50.0);
		}
	}
	const double alias_a = spectrum::alias_floor_db(ma, f0_bins) + spectrum::harmonic_db(ma, f0_bins, 1);
	const double alias_b = spectrum::alias_floor_db(mb, f0_bins) + spectrum::harmonic_db(mb, f0_bins, 1);
	if (alias_b > -100.0) {
		expect(std::fabs(alias_a - alias_b)).to_be_less_than(3.0);
	}
	else {
		expect(alias_a).to_be_less_than(-90.0);
	}
}

[[nodiscard]] Osc::Settings settings(Mode mode, f32 frequency, f32 pw = 0.5f, f32 waveshape = 0.f) {
	return {.frequency = frequency, .pw = pw, .waveshape = waveshape, .mode = mode};
}

/// Test-only event: replaces a lane's whole state.
void set_state(Osc::State& s, const Osc::State& to) {
	s = to;
}

/// A starting point for ours and MI's alike: the phases, the carried sample and flag, and the settings.
struct Start {
	f32 master_phase = 0.f;
	f32 phase = 0.f;
	f32 next_sample = 0.f;
	bool high = false;
	f32 master_frequency = 0.01f;
	f32 frequency = 0.01f;
	f32 pw = 0.5f;
	f32 waveshape = 0.f;
	f32 phase_mod = 0.f;
};

/// Ours from @p start with flat ramps (each ramp already at its clamped target): @p n samples in 12-sample blocks.
[[nodiscard]] std::vector<f32> ours_from(Mode mode, const Start& start, std::size_t n) {
	fp::FlushToZero ftz;
	const Osc::Settings settings{.frequency = start.frequency,
	                             .master_frequency = start.master_frequency,
	                             .pw = start.pw,
	                             .waveshape = start.waveshape,
	                             .phase_mod = start.phase_mod,
	                             .mode = mode};
	const Osc::Coefficients c = Osc::coefficients(settings);
	Mono<Osc> osc{settings};
	Osc::State s{};
	s.frequency = c.frequency;
	s.master_frequency = c.master_frequency;
	s.pw = c.pw;
	s.waveshape = c.waveshape;
	s.phase_mod = c.phase_mod;
	s.phase = start.phase;
	s.master_phase = start.master_phase;
	s.next_sample = start.next_sample;
	s.high = start.high ? 1.f : 0.f;
	s.previous_pw = c.pw;
	osc.on<&set_state>(s);
	return macro::render(osc, n, 12);
}

/// MI's VariableShapeOscillator from @p start, flat ramps, @p n samples in 12-sample blocks.
template <bool kSync, bool kPhase>
[[nodiscard]] std::vector<f32> shape_from(const Start& start, std::size_t n) {
	ref::VariableShapeOscillator r{};
	r.Init();
	r.SetState(start.master_phase, start.phase, start.next_sample, start.pw, start.high, start.master_frequency,
	           start.frequency, start.pw, start.waveshape, start.phase_mod);
	std::vector<f32> out(n);
	for (std::size_t i = 0; i < n; i += 12) {
		r.Render<kSync, kPhase>(start.master_frequency, start.frequency, start.pw, start.waveshape, start.phase_mod,
		                        out.data() + i, std::min<std::size_t>(12, n - i));
	}
	return out;
}

[[nodiscard]] f32 worst_difference(const std::vector<f32>& a, const std::vector<f32>& b) {
	f32 worst = 0.f;
	for (std::size_t i = 0; i < a.size(); ++i) {
		worst = std::max(worst, std::fabs(a[i] - b[i]));
	}
	return worst;
}

} // namespace

// clang-format off
// NOLINTNEXTLINE(cert-err58-cpp,cppcoreguidelines-avoid-non-const-global-variables)
describe float_event_oscillator_spec_body("fp::EventOscillator", ${
	it("is a Poly-ready generator", _ {
		expect(generator_kernel<Osc>).to_be_true();
		expect(poly_kernel<Osc>).to_be_true();
	});

#ifndef DSP_SPEC_ON_QEMU
	it("SAW matches MI's character", _ {
		for (const double hz : {440.0, 4000.0}) {
			const double f0_bins = bins_for(hz);
			const auto f0 = static_cast<f32>(f0_bins / static_cast<double>(kN));
			ref::Oscillator reference{};
			reference.Init();
			const auto b = theirs([&](f32* out, std::size_t n) {
				reference.Render<ref::OSCILLATOR_SHAPE_SAW>(f0, 0.5f, out, n);
			});
			expect_same_character(self, ours(settings(Mode::SAW, f0)), b, f0_bins, 0.5);
		}
	});
#endif

#ifndef DSP_SPEC_ON_QEMU
	it("SHAPE morphs triangle to saw to square", _ {
		for (const double hz : {440.0, 4000.0}) {
			for (const f32 pw : {0.5f, 0.8f}) {
				for (const f32 shape : {0.f, 0.5f, 1.f}) {
					const double f0_bins = bins_for(hz);
					const auto f0 = static_cast<f32>(f0_bins / static_cast<double>(kN));
					ref::VariableShapeOscillator reference{};
					reference.Init();
					const auto b = theirs([&](f32* out, std::size_t n) { reference.Render(f0, pw, shape, out, n); });
					expect_same_character(self, ours(settings(Mode::SHAPE, f0, pw, shape)), b, f0_bins, 0.5);
				}
			}
		}
	});
#endif

#ifndef DSP_SPEC_ON_QEMU
	it("SLOPE matches MI's slope", _ {
		for (const double hz : {440.0, 4000.0}) {
			for (const f32 pw : {0.5f, 0.9f}) {
				const double f0_bins = bins_for(hz);
				const auto f0 = static_cast<f32>(f0_bins / static_cast<double>(kN));
				ref::Oscillator reference{};
				reference.Init();
				const auto b = theirs([&](f32* out, std::size_t n) {
					reference.Render<ref::OSCILLATOR_SHAPE_SLOPE>(f0, pw, out, n);
				});
				expect_same_character(self, ours(settings(Mode::SLOPE, f0, pw)), b, f0_bins, 0.5);
			}
		}
	});
#endif

#ifndef DSP_SPEC_ON_QEMU
	it("SHAPE_SYNC matches MI's hard sync", _ {
		const double master_bins = bins_for(110.0);
		const auto master = static_cast<f32>(master_bins / static_cast<double>(kN));
		for (const int k : {7, 19, 36}) {
			for (const f32 shape : {0.f, 0.5f, 1.f}) {
				const auto slave = static_cast<f32>(static_cast<double>(master) * std::pow(2.0, k / 12.0));
				ref::VariableShapeOscillator reference{};
				reference.Init();
				const auto b = theirs([&](f32* out, std::size_t n) {
					reference.Render(master, slave, 0.5f, shape, out, n);
				});
				const Osc::Settings s{.frequency = slave, .master_frequency = master, .pw = 0.5f, .waveshape = shape,
				                      .mode = Mode::SHAPE_SYNC};
				expect_same_character(self, ours(s), b, master_bins, 1.0, 40);
			}
		}
	});
#endif

	it("every event ordering", _ {
		// Each case puts the master's reset, the pw edge and the slave's wrap in one order within the first sample;
		// the 64 samples from there cover further resets, edges and wraps.
		const std::vector<Start> cases{
		    // The reset alone: the slave reaches neither its edge nor its wrap before it.
		    {.master_phase = 0.99f, .phase = 0.1f, .master_frequency = 0.02f, .frequency = 0.05f},
		    // The edge, then the reset (a transition during the reset).
		    {.master_phase = 0.99f, .phase = 0.49f, .master_frequency = 0.02f, .frequency = 0.05f},
		    // The reset, then where the edge would have been (skipped, as MI skips it).
		    {.master_phase = 0.99f, .phase = 0.46f, .master_frequency = 0.02f, .frequency = 0.05f},
		    // The wrap, then the reset.
		    {.master_phase = 0.99f, .phase = 0.98f, .high = true, .master_frequency = 0.02f, .frequency = 0.05f},
		    // The reset, then where the wrap would have been.
		    {.master_phase = 0.99f, .phase = 0.97f, .high = true, .master_frequency = 0.02f, .frequency = 0.05f},
		    // The edge alone, then the wrap alone, no reset near.
		    {.master_phase = 0.1f, .phase = 0.49f, .master_frequency = 0.02f, .frequency = 0.05f},
		    {.master_phase = 0.1f, .phase = 0.98f, .high = true, .master_frequency = 0.02f, .frequency = 0.05f},
		    // A transition during the reset at the highest slave frequency, pw at its clamp.
		    {.master_phase = 0.9f, .phase = 0.45f, .master_frequency = 0.2f, .frequency = 0.25f},
		    {.master_phase = 0.95f, .phase = 0.79f, .master_frequency = 0.1f, .frequency = 0.1f, .pw = 0.8f},
		};
		for (Start start : cases) {
			for (const f32 shape : {0.3f, 0.8f}) {
				start.waveshape = shape;
				to_be_at_most(expect(worst_difference(ours_from(Mode::SHAPE_SYNC, start, 64), shape_from<true, false>(start, 64))), 1e-5f);
			}
		}
	});

	it("extreme settings stay bounded", _ {
		fp::FlushToZero ftz;
		for (const Mode mode : {Mode::SHAPE_SYNC, Mode::PHASE, Mode::PHASE_SYNC, Mode::SAW_NOTCH}) {
			for (const auto [master, slave] : {std::pair{0.25f, 1e-6f}, std::pair{1e-6f, 0.25f}, std::pair{0.25f, 0.25f}}) {
				for (const f32 pw : {0.f, 1.f}) {
					Mono<Osc> osc{};
					std::vector<f32> out;
					for (int b = 0; b < 8; ++b) {
						// Jump between the corners every block, so the ramps cross the whole range mid-block.
						const bool odd = (b % 2) == 1;
						osc.configure({.frequency = odd ? master : slave,
						               .master_frequency = odd ? slave : master,
						               .pw = odd ? 1.f - pw : pw,
						               .waveshape = odd ? 1.f : 0.f,
						               .phase_mod = 1.f,
						               .mode = mode});
						const std::vector<f32> block = macro::render(osc, 128);
						out.insert(out.end(), block.begin(), block.end());
					}
					expect(macro::bounded(out, 2.f)).to_be_true();
				}
			}
		}
	});

	it("PHASE output is MI's phasor plus shaped term", _ {
		for (const f32 pm : {0.f, 0.5f, 1.f}) {
			Start start{.master_phase = 0.3f, .phase = 0.2f, .master_frequency = 0.0123f, .frequency = 0.0377f,
			            .pw = 0.7f, .phase_mod = pm};
			to_be_at_most(expect(worst_difference(ours_from(Mode::PHASE, start, 4096), shape_from<false, true>(start, 4096))), 1e-4f);
			to_be_at_most(expect(worst_difference(ours_from(Mode::PHASE_SYNC, start, 4096), shape_from<true, true>(start, 4096))), 1e-4f);
		}
	});

	it("SAW_NOTCH matches MI's variable saw", _ {
		for (const f32 pw : {0.2f, 0.8f}) {
			for (const f32 shape : {0.f, 1.f}) {
				const Start start{.phase = 0.1f, .frequency = 0.0213f, .pw = pw, .waveshape = shape};
				ref::VariableSawOscillator r{};
				r.Init();
				r.SetState(start.phase, 0.f, pw, false, start.frequency, pw, shape);
				std::vector<f32> b(4096);
				for (std::size_t i = 0; i < b.size(); i += 12) {
					r.Render(start.frequency, pw, shape, b.data() + i, std::min<std::size_t>(12, b.size() - i));
				}
				to_be_at_most(expect(worst_difference(ours_from(Mode::SAW_NOTCH, start, 4096), b)), 1e-4f);
#ifndef DSP_SPEC_ON_QEMU
				// And its spectrum, at 4 kHz, from the usual warm-up.
				const double f0_bins = bins_for(4000.0);
				const auto f0 = static_cast<f32>(f0_bins / static_cast<double>(kN));
				ref::VariableSawOscillator r2{};
				r2.Init();
				const auto theirs_4k = theirs([&](f32* out, std::size_t n) { r2.Render(f0, pw, shape, out, n); });
				expect_same_character(self, ours(settings(Mode::SAW_NOTCH, f0, pw, shape)), theirs_4k, f0_bins, 0.5);
#endif
			}
		}
	});

	it("a full-range jump ramps cleanly", _ {
		fp::FlushToZero ftz;
		for (const Mode mode : {Mode::SAW, Mode::SLOPE, Mode::SHAPE}) {
			for (const f32 shape : {0.f, 0.5f, 1.f}) {
				Mono<Osc> osc{settings(mode, 1e-6f, 0.f, shape)};
				std::vector<f32> out = macro::render(osc, 256);
				// Up to the highest frequency with pw at its other clamp, across one block, and back.
				osc.configure(settings(mode, 0.25f, 1.f, shape));
				const std::vector<f32> up = macro::render(osc, 128);
				osc.configure(settings(mode, 1e-6f, 1.f, shape));
				const std::vector<f32> down = macro::render(osc, 384);
				out.insert(out.end(), up.begin(), up.end());
				out.insert(out.end(), down.begin(), down.end());
				expect(macro::bounded(out, 1.5f)).to_be_true();
				to_be_at_most(expect(macro::largest_step(out)), 2.5f);
				// Once the ramp down has settled, the 1e-6 waveform barely moves: no DC step, no ringing.
				to_be_at_most(expect(macro::largest_step(std::span<const f32>{down}.subspan(128))), 0.05f);
			}
		}
	});

#ifndef DSP_SPEC_ON_QEMU
	it("pitch holds over 10 s", _ {
		fp::FlushToZero ftz;
		for (const Mode mode : {Mode::SAW, Mode::SLOPE, Mode::SHAPE}) {
			constexpr std::size_t kSamples = 480000;
			const f32 f = 0.0123f;
			Mono<Osc> osc{settings(mode, f, 0.5f, 0.25f)};
			const std::vector<f32> out = macro::render(osc, kSamples);
			// Rising crossings of the waveform's mean, one per cycle.
			double mean = 0.0;
			for (const f32 x : out) {
				mean += static_cast<double>(x);
			}
			mean /= static_cast<double>(kSamples);
			std::size_t crossings = 0;
			for (std::size_t i = 1; i < kSamples; ++i) {
				crossings += (static_cast<double>(out[i - 1]) < mean && static_cast<double>(out[i]) >= mean) ? 1 : 0;
			}
			const double want = static_cast<double>(f) * static_cast<double>(kSamples);
			to_be_at_most(expect(std::fabs(static_cast<double>(crossings) - want)), 1.5);
		}
	});
#endif

	it("a Poly lane equals Mono", _ {
		for (const Mode mode : {Mode::SAW, Mode::SLOPE, Mode::SHAPE, Mode::SHAPE_SYNC, Mode::PHASE, Mode::PHASE_SYNC,
		                        Mode::SAW_NOTCH}) {
			const auto settings_for = [mode](std::size_t l, std::size_t b) {
				const f32 lf = static_cast<f32>(l);
				const f32 bf = static_cast<f32>(b);
				Osc::Settings s = settings(mode, 0.003f + (0.031f * lf) + (0.017f * bf), 0.2f + (0.13f * lf) + (0.05f * bf),
				                           0.1f + (0.2f * lf) + (0.15f * bf));
				s.master_frequency = 0.011f + (0.023f * lf) + (0.007f * bf);
				s.phase_mod = 0.3f + (0.5f * lf) + (0.25f * bf);
				return s;
			};
			for (const std::size_t block : {128uz, 7uz}) {
				macro::expect_generator_lanes_equal_mono<Osc, 2>(self, settings_for, block);
				macro::expect_generator_lanes_equal_mono<Osc, 4>(self, settings_for, block);
			}
		}
	});

	it("NaN settings clamp", _ {
		fp::FlushToZero ftz;
		constexpr f32 kNaN = std::numeric_limits<f32>::quiet_NaN();
		for (const Mode mode : {Mode::SAW, Mode::SLOPE, Mode::SHAPE, Mode::SHAPE_SYNC, Mode::PHASE, Mode::PHASE_SYNC,
		                        Mode::SAW_NOTCH}) {
			Mono<Osc> nan{Osc::Settings{.frequency = kNaN, .master_frequency = kNaN, .pw = kNaN, .waveshape = kNaN,
			                            .phase_mod = kNaN, .mode = mode}};
			Mono<Osc> low{Osc::Settings{.frequency = 1e-6f, .master_frequency = 1e-6f, .pw = 0.f, .waveshape = 0.f,
			                            .phase_mod = 0.f, .mode = mode}};
			const std::vector<f32> a = macro::render(nan, 1024);
			const std::vector<f32> b = macro::render(low, 1024);
			expect(macro::bounded(a, 1.5f)).to_be_true();
			expect(macro::digest(a)).to_equal(macro::digest(b));
			Mono<Osc> inf{Osc::Settings{.frequency = std::numeric_limits<f32>::infinity(), .pw = -1.f, .waveshape = 9.f,
			                            .mode = mode}};
			expect(macro::bounded(macro::render(inf, 1024), 1.5f)).to_be_true();
		}
	});

	it("matches its digest records", _ {
		fp::FlushToZero ftz;
		const auto run = [](Mode mode) {
			Osc::Settings first = settings(mode, 0.0137f, 0.3f, 0.35f);
			first.master_frequency = 0.0051f;
			first.phase_mod = 0.6f;
			Mono<Osc> osc{first};
			std::vector<f32> out = macro::render(osc, 512);
			Osc::Settings second = settings(mode, 0.071f, 0.6f, 0.8f);
			second.master_frequency = 0.033f;
			second.phase_mod = 2.f;
			osc.configure(second);
			const std::vector<f32> more = macro::render(osc, 512, 100);
			out.insert(out.end(), more.begin(), more.end());
			return macro::digest(out);
		};
		expect(run(Mode::SAW)).to_equal(records::kEventSaw);
		expect(run(Mode::SLOPE)).to_equal(records::kEventSlope);
		expect(run(Mode::SHAPE)).to_equal(records::kEventShape);
		expect(run(Mode::SHAPE_SYNC)).to_equal(records::kEventShapeSync);
		expect(run(Mode::PHASE)).to_equal(records::kEventPhase);
		expect(run(Mode::PHASE_SYNC)).to_equal(records::kEventPhaseSync);
		expect(run(Mode::SAW_NOTCH)).to_equal(records::kEventSawNotch);
	});
});
// clang-format on

DELUGE_SPEC(float_event_oscillator_spec, float_event_oscillator_spec_body)
