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

// fp::Vactrol and fp::LowPassGate, MI's low-pass gate per sample: the vactrol's attack and decay times match MI's
// 12-sample original in milliseconds; LEVEL follows its input; a trigger fires at its sample offset on any lane; a
// retrigger mid-decay is click-free; the gate is silent closed, opens its top end with colour, matches MI at a
// fixed vactrol state; tails stay finite; every Poly lane equals its Mono; NaN settings clamp; digests pin both.

#include "dsp/core/flush_to_zero.h"
#include "dsp/core/kernel.h"
#include "dsp/core/mono.h"
#include "dsp/core/poly.h"
#include "dsp/core/poly_kernel.h"
#include "dsp/core/sample.h"
#include "dsp/float/envelope/vactrol.h"
#include "dsp/float/filter/low_pass_gate.h"

#include "float_kernel_records.h"
#include "reference_mi_macro.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <random>
#include <vector>

#include "macro_spec_helpers.h"
#include "support/matchers/value_matchers.h" // IWYU pragma: keep — host: use of undeclared identifier 'to_be_at_most'
#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;
namespace ref = deluge::dsp::test::mi_macro_ref;
namespace macro = deluge::dsp::test::macro;
using Vactrol = fp::Vactrol;
using Lpg = fp::LowPassGate;

#pragma clang fp contract(off) reassociate(off) reciprocal(off)

namespace {

constexpr f32 kSampleRate = 48000.f;

/// MI's voice.cc rates for a vactrol at @p note_hz, decay knob @p decay and colour @p hf, for a block of
/// @p block samples (12 in MI; 1 for ours, per sample).
[[nodiscard]] Vactrol::Settings rates(f32 note_hz, f32 decay, f32 hf, f32 block, Vactrol::Mode mode) {
	const f32 short_decay = (200.f * block) / kSampleRate * std::pow(2.f, (-96.f * decay) / 12.f);
	const f32 decay_tail =
	    ((20.f * block) / kSampleRate * std::pow(2.f, ((-72.f * decay) + (12.f * hf)) / 12.f)) - short_decay;
	return {.attack = (note_hz / kSampleRate) * block * 2.f,
	        .short_decay = short_decay,
	        .decay_tail = decay_tail,
	        .mode = mode};
}

/// The first sample at which @p x reaches @p level from below, and the first after its peak at which it falls under
/// @p low.
struct Times {
	double rise = -1.0;
	double fall = -1.0;
};

[[nodiscard]] Times times(const std::vector<f32>& x, f32 level, f32 low) {
	Times t;
	std::size_t peak = 0;
	for (std::size_t i = 0; i < x.size(); ++i) {
		if (t.rise < 0.0 && x[i] >= level) {
			t.rise = static_cast<double>(i);
		}
		peak = x[i] > x[peak] ? i : peak;
	}
	for (std::size_t i = peak; i < x.size(); ++i) {
		if (x[i] < low) {
			t.fall = static_cast<double>(i);
			break;
		}
	}
	return t;
}

[[nodiscard]] std::vector<f32> noise(std::size_t n, uint32_t seed) {
	std::mt19937 rng{seed};
	std::uniform_real_distribution<f32> d{-1.f, 1.f};
	std::vector<f32> v(n);
	for (f32& x : v) {
		x = d(rng);
	}
	return v;
}

void set_lpg(Lpg::State& s, const Lpg::State& to);

/// @p in through a LowPassGate at colour @p hf (its ramp already there), its vactrol input @p s.
[[nodiscard]] std::vector<f32> gate(const std::vector<f32>& in, const std::vector<f32>& s, f32 hf) {
	Mono<Lpg> lpg{{.colour = hf}};
	lpg.on<&set_lpg>(Lpg::State{.colour = Lpg::coefficients({.colour = hf}).colour});
	std::vector<f32> out(in.size());
	for (std::size_t i = 0; i < in.size(); i += 128) {
		const std::size_t n = std::min<std::size_t>(128, in.size() - i);
		lpg.render_block(fp::Signal{in}.subspan(i, n), fp::Signal{s}.subspan(i, n), fp::Buffer{out}.subspan(i, n));
	}
	return out;
}

void set_lpg(Lpg::State& s, const Lpg::State& to) {
	s = to;
}

} // namespace

// clang-format off
// NOLINTNEXTLINE(cert-err58-cpp,cppcoreguidelines-avoid-non-const-global-variables)
describe float_lpg_spec_body("fp::Vactrol and fp::LowPassGate", ${
	it("are a Poly-ready processor and mixer", _ {
		expect(processor_kernel<Vactrol>).to_be_true();
		expect(poly_kernel<Vactrol>).to_be_true();
		expect(mixer_kernel<Lpg>).to_be_true();
		expect(poly_kernel<Lpg>).to_be_true();
	});

	it("PING's attack and decay match MI in milliseconds", _ {
		fp::FlushToZero ftz;
		for (const f32 decay : {0.2f, 0.5f, 0.6f}) {
			constexpr std::size_t kN = 96000;
			ref::LPGEnvelope reference{};
			reference.Init();
			reference.Trigger();
			const Vactrol::Settings theirs = rates(55.f, decay, 0.5f, 12.f, Vactrol::Mode::PING);
			std::vector<f32> b(kN);
			for (std::size_t i = 0; i < kN; i += 12) {
				reference.ProcessPing(theirs.attack, theirs.short_decay, theirs.decay_tail, 0.5f);
				for (std::size_t j = 0; j < 12; ++j) {
					b[i + j] = reference.gain();
				}
			}
			Mono<Vactrol> ours{rates(55.f, decay, 0.5f, 1.f, Vactrol::Mode::PING)};
			ours.on<&Vactrol::trigger>(0U);
			const std::vector<f32> a = macro::process(ours, std::vector<f32>(kN));
			const Times ta = times(a, 0.9f, 0.1f);
			const Times tb = times(b, 0.9f, 0.1f);
			expect(ta.rise).to_be_greater_than(0.0);
			expect(tb.rise).to_be_greater_than(0.0);
			expect(ta.fall).to_be_greater_than(0.0);
			expect(tb.fall).to_be_greater_than(0.0);
			to_be_at_most(expect(std::fabs(ta.rise - tb.rise)), 0.05 * tb.rise);
			to_be_at_most(expect(std::fabs(ta.fall - tb.fall)), 0.05 * tb.fall);
		}
	});

	it("LEVEL follows its input", _ {
		fp::FlushToZero ftz;
		Mono<Vactrol> ours{rates(55.f, 0.3f, 0.5f, 1.f, Vactrol::Mode::LEVEL)};
		const std::vector<f32> up = macro::process(ours, std::vector<f32>(4800, 0.7f));
		to_be_at_most(expect(std::fabs(up.back() - 0.7f)), 1e-3f);
		const std::vector<f32> down = macro::process(ours, std::vector<f32>(96000, 0.2f));
		to_be_at_most(expect(std::fabs(down.back() - 0.2f)), 1e-3f);
		// Out-of-range levels clamp to [0, 1].
		const std::vector<f32> over = macro::process(ours, std::vector<f32>(4800, 3.f));
		to_be_at_most(expect(over.back()), 1.f);
	});

	it("a trigger fires at its offset", _ {
		fp::FlushToZero ftz;
		Poly<Vactrol, 4> poly;
		const std::array<uint32_t, 4> offsets{0U, 5U, 127U, 300U};
		for (std::size_t l = 0; l < 4; ++l) {
			poly.configure(l, rates(55.f, 0.5f, 0.5f, 1.f, Vactrol::Mode::PING));
			poly.on<&Vactrol::trigger>(l, offsets[l]);
		}
		std::array<std::vector<f32>, 4> out{};
		std::vector<f32> zero(128);
		for (auto& o : out) {
			o.resize(512);
		}
		for (std::size_t b = 0; b < 4; ++b) {
			std::array<fp::Signal, 4> is{};
			std::array<fp::Buffer, 4> os{};
			for (std::size_t l = 0; l < 4; ++l) {
				is[l] = fp::Signal{zero};
				os[l] = fp::Buffer{out[l]}.subspan(b * 128, 128);
			}
			poly.render_block(is, os);
		}
		for (std::size_t l = 0; l < 4; ++l) {
			std::size_t first = out[l].size();
			for (std::size_t i = 0; i < out[l].size(); ++i) {
				if (out[l][i] > 0.f) {
					first = i;
					break;
				}
			}
			expect(first).to_equal(static_cast<std::size_t>(offsets[l]));
		}
	});

	it("retrigger mid-decay is click-free", _ {
		fp::FlushToZero ftz;
		Mono<Vactrol> vactrol{rates(220.f, 0.4f, 0.5f, 1.f, Vactrol::Mode::PING)};
		vactrol.on<&Vactrol::trigger>(0U);
		std::vector<f32> s = macro::process(vactrol, std::vector<f32>(6000));
		vactrol.on<&Vactrol::trigger>(37U); // mid-decay
		const std::vector<f32> more = macro::process(vactrol, std::vector<f32>(6000));
		s.insert(s.end(), more.begin(), more.end());
		std::vector<f32> in(s.size());
		for (std::size_t i = 0; i < in.size(); ++i) {
			in[i] = std::sin(0.02f * static_cast<f32>(i));
		}
		const std::vector<f32> out = gate(in, s, 0.5f);
		// The gain x·s moves by at most |dx| + |x|·|ds| a sample, and the low-pass only smooths: a retrigger that
		// restarts the rise from where s is adds no step beyond the attack's own.
		to_be_at_most(expect(macro::largest_step(out)), macro::largest_step(in) + vactrol.coefficients().attack);
	});

	it("LPG at s = 0 is silent", _ {
		fp::FlushToZero ftz;
		const std::vector<f32> out = gate(noise(4096, 1), std::vector<f32>(4096), 1.f);
		bool silent = true;
		for (const f32 x : out) {
			silent = silent && std::bit_cast<uint32_t>(x) == 0U;
		}
		expect(silent).to_be_true();
	});

	it("colour opens the gate's top end", _ {
		fp::FlushToZero ftz;
		const std::vector<f32> in = noise(8192, 2);
		const std::vector<f32> s(in.size(), 0.5f);
		const auto hf_energy = [](const std::vector<f32>& x) {
			double e = 0.0;
			for (std::size_t i = 1; i < x.size(); ++i) {
				const double d = static_cast<double>(x[i]) - static_cast<double>(x[i - 1]);
				e += d * d;
			}
			return e;
		};
		expect(hf_energy(gate(in, s, 1.f))).to_be_greater_than(2.0 * hf_energy(gate(in, s, 0.f)));
	});

	it("matches MI's low-pass gate at a fixed vactrol state", _ {
		fp::FlushToZero ftz;
		const std::vector<f32> in = noise(4096, 3);
		for (const f32 level : {0.1f, 0.5f, 0.9f}) {
			for (const f32 hf : {0.f, 0.6f}) {
				ref::LPGEnvelope envelope{};
				envelope.Init();
				for (int i = 0; i < 2000; ++i) {
					envelope.ProcessLP(level, 0.01f, 0.01f, hf);
				}
				const f32 s_fixed = envelope.gain();
				ref::LowPassGate reference{};
				reference.Init();
				reference.set_previous_gain(s_fixed);
				std::vector<f32> b = in;
				for (std::size_t i = 0; i < b.size(); i += 12) {
					reference.Process(s_fixed, envelope.frequency(), envelope.hf_bleed(), b.data() + i,
					                  std::min<std::size_t>(12, b.size() - i));
				}
				const std::vector<f32> a = gate(in, std::vector<f32>(in.size(), s_fixed), hf);
				f32 worst = 0.f;
				for (std::size_t i = 0; i < a.size(); ++i) {
					worst = std::max(worst, std::fabs(a[i] - b[i]));
				}
				to_be_at_most(expect(worst), 1e-4f);
			}
		}
	});

#ifndef DSP_SPEC_ON_QEMU
	it("long tails stay finite", _ {
		fp::FlushToZero ftz;
		Mono<Vactrol> vactrol{rates(55.f, 1.f, 1.f, 1.f, Vactrol::Mode::PING)};
		vactrol.on<&Vactrol::trigger>(0U);
		Mono<Lpg> lpg{{.colour = 1.f}};
		const std::vector<f32> in = noise(4096, 4);
		std::vector<f32> s(4096);
		std::vector<f32> out(4096);
		bool finite = true;
		for (std::size_t b = 0; b < 10'000'000 / 4096; ++b) {
			vactrol.render_block(fp::Signal{in}, fp::Buffer{s});
			lpg.render_block(fp::Signal{in}, fp::Signal{s}, fp::Buffer{out});
			finite = finite && macro::bounded(s, 1.f) && macro::bounded(out, 4.f);
		}
		expect(finite).to_be_true();
		to_be_at_least(expect(vactrol.state().level), 0.f);
	});
#endif

	it("a Poly lane equals Mono", _ {
		const auto vactrol_for = [](std::size_t l, std::size_t b) {
			return rates(55.f * static_cast<f32>(l + 1), 0.1f + (0.2f * static_cast<f32>(l)), 0.3f * static_cast<f32>(b), 1.f,
			             l % 2 == 0 ? Vactrol::Mode::LEVEL : Vactrol::Mode::LEVEL);
		};
		const auto level_for = [](std::size_t l, std::size_t i) { return 0.5f + (0.5f * std::sin(0.003f * static_cast<f32>(i * (l + 1)))); };
		const auto lpg_for = [](std::size_t l, std::size_t b) {
			return Lpg::Settings{.colour = std::fmod(0.2f + (0.3f * static_cast<f32>(l)) + (0.25f * static_cast<f32>(b)), 1.f)};
		};
		const auto audio_for = [](std::size_t l, std::size_t i) { return std::sin(0.05f * static_cast<f32>(i * (l + 2))); };
		for (const std::size_t block : {128uz, 7uz}) {
			macro::expect_processor_lanes_equal_mono<Vactrol, 2>(self, vactrol_for, level_for, block);
			macro::expect_processor_lanes_equal_mono<Vactrol, 4>(self, vactrol_for, level_for, block);
			macro::expect_mixer_lanes_equal_mono<Lpg, 2>(self, lpg_for, audio_for, level_for, block);
			macro::expect_mixer_lanes_equal_mono<Lpg, 4>(self, lpg_for, audio_for, level_for, block);
		}
	});

	it("Mono's block loop equals a loop of step, bit for bit, in place too", _ {
		fp::FlushToZero ftz;
		const std::vector<f32> x = noise(4000, 11);
		std::vector<f32> s(x.size());
		for (std::size_t i = 0; i < s.size(); ++i) {
			s[i] = 0.5f + (0.7f * std::sin(0.001f * static_cast<f32>(i))); // sweeps past both clamps
		}
		Mono<Lpg> mono{};
		Mono<Lpg> in_place{};
		Lpg::State st{};
		std::vector<f32> a(x.size());
		std::vector<f32> b(x.size());
		std::vector<f32> c = x; // rendered over its own audio
		const std::array<std::size_t, 6> sizes{37, 128, 1, 64, 3, 100};
		std::size_t at = 0;
		for (std::size_t k = 0; at < x.size(); ++k) {
			const std::size_t n = std::min(sizes[k % sizes.size()], x.size() - at);
			const Lpg::Settings settings{.colour = (k % 2 == 0) ? 0.9f : 0.1f}; // a ramp every block
			mono.configure(settings);
			in_place.configure(settings);
			mono.render_block(fp::Signal{x.data() + at, n}, fp::Signal{s.data() + at, n}, fp::Buffer{a.data() + at, n});
			in_place.render_block(fp::Signal{c.data() + at, n}, fp::Signal{s.data() + at, n},
			                      fp::Buffer{c.data() + at, n});
			const Lpg::Coefficients co = Lpg::coefficients(settings);
			const Lpg::Block block = Lpg::prepare(co, st, n);
			for (std::size_t i = at; i < at + n; ++i) {
				b[i] = Lpg::step<f32>(co, block, st, x[i], s[i]);
			}
			at += n;
		}
		bool same = true;
		for (std::size_t i = 0; i < a.size(); ++i) {
			same = same && std::bit_cast<uint32_t>(a[i]) == std::bit_cast<uint32_t>(b[i]) &&
			       std::bit_cast<uint32_t>(c[i]) == std::bit_cast<uint32_t>(b[i]);
		}
		expect(same).to_equal(true);
	});

	it("the vactrol's Mono block loop equals a loop of step, bit for bit, in place too", _ {
		fp::FlushToZero ftz;
		std::vector<f32> x = noise(4000, 12);
		for (std::size_t i = 0; i < x.size(); i += 97) {
			x[i] = std::numeric_limits<f32>::quiet_NaN(); // the clamp's NaN rule, in the packs and the tail
		}
		for (const Vactrol::Mode mode : {Vactrol::Mode::LEVEL, Vactrol::Mode::PING}) {
			const Vactrol::Settings settings = rates(110.f, 0.4f, 0.5f, 1.f, mode);
			Mono<Vactrol> mono{settings};
			Mono<Vactrol> in_place{settings};
			const Vactrol::Coefficients co = Vactrol::coefficients(settings);
			Vactrol::State st{};
			mono.on<&Vactrol::trigger>(5U);
			in_place.on<&Vactrol::trigger>(5U);
			Vactrol::trigger(st, 5U);
			std::vector<f32> a(x.size());
			std::vector<f32> b(x.size());
			std::vector<f32> c = x;
			const std::array<std::size_t, 6> sizes{37, 128, 1, 64, 3, 100};
			std::size_t at = 0;
			for (std::size_t k = 0; at < x.size(); ++k) {
				const std::size_t n = std::min(sizes[k % sizes.size()], x.size() - at);
				mono.render_block(fp::Signal{x.data() + at, n}, fp::Buffer{a.data() + at, n});
				in_place.render_block(fp::Signal{c.data() + at, n}, fp::Buffer{c.data() + at, n});
				for (std::size_t i = at; i < at + n; ++i) {
					b[i] = (mode == Vactrol::Mode::LEVEL) ? Vactrol::step<Vactrol::Mode::LEVEL, f32>(co, {}, st, x[i])
					                                      : Vactrol::step<Vactrol::Mode::PING, f32>(co, {}, st, x[i]);
				}
				at += n;
			}
			bool same = true;
			for (std::size_t i = 0; i < a.size(); ++i) {
				same = same && std::bit_cast<uint32_t>(a[i]) == std::bit_cast<uint32_t>(b[i]) &&
				       std::bit_cast<uint32_t>(c[i]) == std::bit_cast<uint32_t>(b[i]);
			}
			expect(same).to_equal(true);
		}
	});

	it("NaN settings clamp", _ {
		fp::FlushToZero ftz;
		constexpr f32 kNaN = std::numeric_limits<f32>::quiet_NaN();
		Mono<Vactrol> nan{{.attack = kNaN, .short_decay = kNaN, .decay_tail = kNaN, .mode = Vactrol::Mode::LEVEL}};
		Mono<Vactrol> low{{.attack = 0.f, .short_decay = 0.f, .decay_tail = 0.f, .mode = Vactrol::Mode::LEVEL}};
		const std::vector<f32> level(1024, 0.6f);
		expect(macro::digest(macro::process(nan, level))).to_equal(macro::digest(macro::process(low, level)));
		const std::vector<f32> in = noise(1024, 5);
		std::vector<f32> a(1024);
		std::vector<f32> b(1024);
		Mono<Lpg> lpg_nan{{.colour = kNaN}};
		Mono<Lpg> lpg_low{{.colour = 0.f}};
		lpg_nan.render_block(fp::Signal{in}, fp::Signal{level}, fp::Buffer{a});
		lpg_low.render_block(fp::Signal{in}, fp::Signal{level}, fp::Buffer{b});
		expect(macro::digest(a)).to_equal(macro::digest(b));
		const std::vector<f32> wild{kNaN, std::numeric_limits<f32>::infinity(), -3.f, 2.f};
		std::vector<f32> w(4);
		lpg_low.render_block(fp::Signal{wild}, fp::Signal{wild}, fp::Buffer{w});
		expect(macro::bounded(w, 32.f)).to_be_true();
	});

	it("a PING with no attack rate still falls (NaN or zero attack does not hold the gate open)", _ {
		fp::FlushToZero ftz;
		for (const f32 attack : {std::numeric_limits<f32>::quiet_NaN(), 0.f, -1.f}) {
			Mono<Vactrol> vactrol{rates(55.f, 0.3f, 0.5f, 1.f, Vactrol::Mode::PING)};
			vactrol.on<&Vactrol::trigger>(0U);
			static_cast<void>(macro::process(vactrol, std::vector<f32>(6000)));
			Vactrol::Settings none = rates(55.f, 0.3f, 0.5f, 1.f, Vactrol::Mode::PING);
			none.attack = attack;
			vactrol.configure(none);
			vactrol.on<&Vactrol::trigger>(0U);
			const std::vector<f32> after = macro::process(vactrol, std::vector<f32>(48000));
			expect(vactrol.state().rising).to_equal(0.f);
			expect(after.back()).to_be_less_than(0.1f);
			// And restoring an attack rate without a trigger starts no rise.
			vactrol.configure(rates(55.f, 0.3f, 0.5f, 1.f, Vactrol::Mode::PING));
			const std::vector<f32> later = macro::process(vactrol, std::vector<f32>(4800));
			to_be_at_most(expect(later.back()), after.back());
		}
	});

	it("a PING Poly lane equals Mono, triggers and all", _ {
		for (const std::size_t block : {128uz, 7uz}) {
			fp::FlushToZero ftz;
			Poly<Vactrol, 4> poly;
			std::array<Mono<Vactrol>, 4> mono{};
			std::array<std::vector<f32>, 4> out{};
			std::array<std::vector<f32>, 4> ref{};
			const std::vector<f32> zero(block);
			for (std::size_t l = 0; l < 4; ++l) {
				out[l].resize(block * 8);
				ref[l].resize(block * 8);
			}
			for (std::size_t b = 0; b < 8; ++b) {
				std::array<fp::Signal, 4> is{};
				std::array<fp::Buffer, 4> os{};
				for (std::size_t l = 0; l < 4; ++l) {
					const auto settings = rates(110.f * static_cast<f32>(l + 1), 0.2f + (0.1f * static_cast<f32>(b)), 0.5f, 1.f, Vactrol::Mode::PING);
					poly.configure(l, settings);
					mono[l].configure(settings);
					if ((b + l) % 3 == 0) {
						const auto offset = static_cast<uint32_t>((l * 37) + b) % static_cast<uint32_t>(2 * block);
						poly.on<&Vactrol::trigger>(l, offset);
						mono[l].on<&Vactrol::trigger>(offset);
					}
					is[l] = fp::Signal{zero};
					os[l] = fp::Buffer{out[l]}.subspan(b * block, block);
					mono[l].render_block(fp::Signal{zero}, fp::Buffer{ref[l]}.subspan(b * block, block));
				}
				poly.render_block(is, os);
			}
			for (std::size_t l = 0; l < 4; ++l) {
				bool same = true;
				for (std::size_t i = 0; i < out[l].size(); ++i) {
					same = same && std::bit_cast<uint32_t>(out[l][i]) == std::bit_cast<uint32_t>(ref[l][i]);
				}
				expect(same).to_be_true();
				const auto ps = poly.state(l);
				const auto ms = mono[l].state();
				expect(std::bit_cast<std::array<uint8_t, sizeof(ps)>>(ps)).to_equal(std::bit_cast<std::array<uint8_t, sizeof(ms)>>(ms));
			}
		}
	});

	it("a NaN audio input is silence, not a full-scale step", _ {
		fp::FlushToZero ftz;
		const std::vector<f32> s(64, 1.f);
		std::vector<f32> nan_in(64, 0.f);
		nan_in[10] = std::numeric_limits<f32>::quiet_NaN();
		const std::vector<f32> a = gate(nan_in, s, 0.5f);
		const std::vector<f32> b = gate(std::vector<f32>(64, 0.f), s, 0.5f);
		expect(macro::digest(a)).to_equal(macro::digest(b));
	});

	it("matches its digest records", _ {
		fp::FlushToZero ftz;
		Mono<Vactrol> vactrol{rates(110.f, 0.4f, 0.5f, 1.f, Vactrol::Mode::PING)};
		vactrol.on<&Vactrol::trigger>(17U);
		const std::vector<f32> s = macro::process(vactrol, std::vector<f32>(2048), 100);
		expect(macro::digest(s)).to_equal(records::kVactrolPing);
		const std::vector<f32> out = gate(noise(2048, 6), s, 0.4f);
		expect(macro::digest(out)).to_equal(records::kLowPassGate);
	});
});
// clang-format on

DELUGE_SPEC(float_lpg_spec, float_lpg_spec_body)
