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

// fixed::Strike: when it fires, its pedestal and decay, retriggers and block edges; against an exact model of MI's
// Excitation at full precision, and against MI's own Excitation truncated to MI's 16-bit word.

#include "dsp/core/fixed_point.h"
#include "dsp/core/kernel.h"
#include "dsp/core/sample.h"
#include "dsp/fixed/envelope/strike.h"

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
#include <span>
#include <type_traits>
#include <vector>

#include "support/matchers/value_matchers.h" // IWYU pragma: keep — host: use of undeclared identifier 'to_be_at_most'
#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;
using namespace deluge::dsp::fixed;
using namespace deluge::dsp::test::analog_drum;

namespace {

static_assert(generator_kernel<Strike>);
static_assert(!std::is_polymorphic_v<Strike>);

constexpr f32 kRate = 48000.F;

/// @brief MI's decay d (state × d / 4096 per sample at 48 kHz) as a time constant, as the voicing maps it.
f32 tau_for(uint32_t d) {
	return -1.F / (kRate * std::log(static_cast<f32>(d) / 4096.F));
}

/// @brief @p n samples of @p m in blocks of @p block, after the events @p before run.
std::vector<Q<27>> render(Mono<Strike>& m, std::size_t n, std::size_t block = 128) {
	std::vector<Q<27>> out(n);
	for (std::size_t i = 0; i < n; i += block) {
		m.render_block(std::span{out}.subspan(i, std::min(block, n - i)));
	}
	return out;
}

Strike::Settings settings(f32 delay_samples, f32 tau, Q<27> pedestal = {}, uint8_t truncate_bits = 0) {
	return {.delay_s = delay_samples / kRate,
	        .decay_tau_s = tau,
	        .pedestal = pedestal,
	        .truncate_bits = truncate_bits,
	        .sample_rate = kRate};
}

struct Case {
	uint32_t delay;
	uint32_t decay;
};
constexpr std::array<Case, 6> kCases{{{0, 3340}, {48, 3072}, {192, 4093}, {48, 1200}, {0, 1536}, {0, 4092}}};
constexpr std::array<int32_t, 3> kLevels{275251, -13763, 13107};
constexpr int32_t kPedestal = 2621;

} // namespace

// clang-format off
describe fixed_strike_spec_body("fixed::Strike, MI's delayed excitation pulse", ${
	it("a pulse fires on offset + delay", _ {
		Mono<Strike> m{settings(48.F, 0.001F)};
		m.on<&Strike::trigger_at>(uint32_t{5}, q<27>(1.0));
		const std::vector<Q<27>> out = render(m, 128);
		for (std::size_t i = 0; i < 53; ++i) {
			expect(out[i].raw()).to_equal(0);
		}
		expect(out[53].raw()).to_equal(q<27>(1.0).raw());

		Mono<Strike> now{settings(0.F, 0.001F)};
		now.on<&Strike::trigger_at>(uint32_t{0}, q<27>(1.0));
		expect(render(now, 4)[0].raw()).to_equal(q<27>(1.0).raw());
	});

	it("the pedestal holds before the firing sample and stops on it", _ {
		Mono<Strike> m{settings(48.F, 0.001F, q<27>(0.25))};
		m.on<&Strike::trigger_at>(uint32_t{5}, q<27>(1.0));
		const std::vector<Q<27>> out = render(m, 128);
		for (std::size_t i = 0; i < 5; ++i) {
			expect(out[i].raw()).to_equal(0);
		}
		for (std::size_t i = 5; i < 53; ++i) {
			expect(out[i].raw()).to_equal(q<27>(0.25).raw());
		}
		expect(out[53].raw()).to_equal(q<27>(1.0).raw());
		expect(out[54]).to_be_less_than(q<27>(1.0));
	});

	it("it decays by its ratio", _ {
		constexpr f32 kTau = 0.002F;
		Mono<Strike> m{settings(0.F, kTau)};
		m.on<&Strike::trigger_at>(uint32_t{0}, q<27>(4.0));
		const std::vector<Q<27>> out = render(m, 400);
		const double ratio = std::exp(-1.0 / (static_cast<double>(kTau) * kRate));
		for (std::size_t k = 0; k + 1 < out.size(); ++k) {
			const double r = static_cast<double>(out[k + 1].raw()) / out[k].raw();
			expect(std::fabs(r - ratio)).to_be_less_than(1e-4);
		}
	});

	it("a negative level gives a negative pulse", _ {
		Mono<Strike> m{settings(0.F, 0.001F)};
		m.on<&Strike::trigger_at>(uint32_t{0}, q<27>(-1.0));
		const std::vector<Q<27>> out = render(m, 64);
		expect(out[0].raw()).to_equal(q<27>(-1.0).raw());
		for (const Q<27> x : out) {
			to_be_at_most(expect(x.raw()), 0);
		}
	});

	it("a retrigger mid-decay keeps the state and refires at the new offset", _ {
		Mono<Strike> a{settings(0.F, 0.001F)};
		Mono<Strike> b{settings(0.F, 0.001F)};
		a.on<&Strike::trigger_at>(uint32_t{0}, q<27>(1.0));
		b.on<&Strike::trigger_at>(uint32_t{0}, q<27>(1.0));
		render(a, 64);
		render(b, 64);
		b.on<&Strike::trigger_at>(uint32_t{10}, q<27>(1.0));
		const std::vector<Q<27>> plain = render(a, 64);
		const std::vector<Q<27>> again = render(b, 64);
		for (std::size_t i = 0; i < 10; ++i) {
			expect(again[i].raw()).to_equal(plain[i].raw());
		}
		expect(again[10].raw()).to_equal(plain[10].raw() + q<27>(1.0).raw());
	});

	it("a retrigger while pending replaces the countdown as MI's does, at any block size", _ {
		// The snare's ex1_down: delay 48, decay 3072, pedestal 2621, truncated to MI's word.
		using Triggers = std::vector<std::size_t>;
		for (const Triggers& hits : {Triggers{10, 30}, Triggers{10, 70}, Triggers{100, 110, 120}, Triggers{127, 148}}) {
			for (const std::size_t block : {std::size_t{16}, std::size_t{128}}) {
				deluge::dsp::test::mi_drums_ref::Excitation ref;
				ref.Init();
				ref.set_delay(48);
				ref.set_decay(3072);
				Mono<Strike> k{settings(48.F, tau_for(3072), from_mi(kPedestal), uint8_t{12})};
				double worst = 0.0;
				std::size_t next_ref = 0;
				std::size_t next_k = 0;
				for (std::size_t at = 0; at < 1024; at += block) {
					while (next_k < hits.size() && hits[next_k] < at + block) {
						k.on<&Strike::trigger_at>(static_cast<uint32_t>(hits[next_k] - at), from_mi(-32768));
						++next_k;
					}
					std::vector<Q<27>> out(block);
					k.render_block(std::span{out});
					for (std::size_t i = 0; i < block; ++i) {
						if (next_ref < hits.size() && hits[next_ref] == at + i) {
							ref.Trigger(-32768);
							++next_ref;
						}
						int32_t r = ref.Process();
						r += !ref.done() ? kPedestal : 0;
						worst = std::max(worst, std::fabs(mi_units(out[i]) - r));
					}
				}
				to_be_at_most(expect(worst), 1.0);
			}
		}
	});

	it("two triggers in one block both land", _ {
		Mono<Strike> m{settings(0.F, 0.001F)};
		m.on<&Strike::trigger_at>(uint32_t{40}, q<27>(1.0));
		m.on<&Strike::trigger_at>(uint32_t{10}, q<27>(1.0));
		const std::vector<Q<27>> out = render(m, 128);
		expect(out[9]).to_equal(Q<27>{});
		expect(out[10]).to_equal(q<27>(1.0));
		expect(out[40]).to_be_greater_than(out[39]);
		expect(out[40]).to_be_greater_than(q<27>(1.0));
	});

	it("an offset at n − 1 with a delay crossing the block edge fires on the right sample", _ {
		Mono<Strike> m{settings(10.F, 0.001F)};
		m.on<&Strike::trigger_at>(uint32_t{31}, q<27>(1.0));
		const std::vector<Q<27>> out = render(m, 96, 32);
		std::size_t first = out.size();
		for (std::size_t i = 0; i < out.size(); ++i) {
			if (out[i].raw() != 0) {
				first = i;
				break;
			}
		}
		expect(first).to_equal(std::size_t{32 + 9});
	});

	it("samples_until_fire counts down to the firing sample, and is empty when nothing is pending", _ {
		Mono<Strike> m{settings(48.F, 0.001F)};
		expect(Strike::samples_until_fire(m.state()).has_value()).to_be_false();
		m.on<&Strike::trigger_at>(uint32_t{5}, q<27>(1.0));
		expect(*Strike::samples_until_fire(m.state())).to_equal(uint32_t{53});
		render(m, 10);
		expect(*Strike::samples_until_fire(m.state())).to_equal(uint32_t{43});
		render(m, 43);
		expect(*Strike::samples_until_fire(m.state())).to_equal(uint32_t{0});
		expect(render(m, 1)[0].raw()).to_equal(q<27>(1.0).raw());
		expect(Strike::samples_until_fire(m.state()).has_value()).to_be_false();
	});

	it("samples_until_fire follows both waiting triggers and the pending pulse they replace", _ {
		// Two waiting: the later one, at 19, replaces the earlier's pulse (due at 52) before it fires: 19 + 48.
		Mono<Strike> m{settings(48.F, 0.001F)};
		m.on<&Strike::trigger_at>(uint32_t{4}, q<27>(1.0));
		m.on<&Strike::trigger_at>(uint32_t{19}, q<27>(1.0));
		expect(*Strike::samples_until_fire(m.state())).to_equal(uint32_t{67});
		// A pending pulse due before the waiting trigger arms fires first.
		Mono<Strike> p{settings(2.F, 0.001F)};
		p.on<&Strike::trigger_at>(uint32_t{0}, q<27>(1.0));
		render(p, 1);
		p.on<&Strike::trigger_at>(uint32_t{30}, q<27>(1.0));
		expect(*Strike::samples_until_fire(p.state())).to_equal(uint32_t{1});
		// The answer is the first nonzero sample, as rendering shows: the earlier pulse never fires.
		const std::vector<Q<27>> out = render(m, 128);
		std::size_t first = 0;
		while (first < out.size() && out[first].raw() == 0) {
			++first;
		}
		expect(first).to_equal(std::size_t{67});
	});

	it("matches an exact model of MI's Excitation within 2 LSB", _ {
		for (const Case& c : kCases) {
			for (const int32_t level : kLevels) {
				for (const bool pedestal : {false, true}) {
					ExactExcitation ref{.delay = c.delay, .ratio = c.decay / 4096.0};
					Mono<Strike> k{settings(static_cast<f32>(c.delay), tau_for(c.decay), pedestal ? from_mi(kPedestal) : Q<27>{})};
					ref.trigger(level);
					k.on<&Strike::trigger_at>(uint32_t{0}, from_mi(level));
					const std::vector<Q<27>> out = render(k, 4800);
					double worst = 0.0;
					for (const Q<27> x : out) {
						double r = ref.process();
						r += pedestal && !ref.done() ? kPedestal : 0;
						worst = std::max(worst, std::fabs(mi_units(x) - r));
					}
					to_be_at_most(expect(worst), 2.0);
				}
			}
		}
	});

	it("truncated to MI's word matches MI's Excitation within 2 LSB", _ {
		for (const Case& c : kCases) {
			for (const int32_t level : kLevels) {
				deluge::dsp::test::mi_drums_ref::Excitation ref;
				ref.Init();
				ref.set_delay(c.delay);
				ref.set_decay(c.decay);
				Mono<Strike> k{settings(static_cast<f32>(c.delay), tau_for(c.decay), from_mi(kPedestal),
				                        uint8_t{12})};
				ref.Trigger(level);
				k.on<&Strike::trigger_at>(uint32_t{0}, from_mi(level));
				const std::vector<Q<27>> out = render(k, 4800);
				double worst = 0.0;
				for (const Q<27> x : out) {
					int32_t r = ref.Process();
					r += !ref.done() ? kPedestal : 0;
					worst = std::max(worst, std::fabs(mi_units(x) - r));
				}
				to_be_at_most(expect(worst), 2.0);
			}
		}
	});

	it("records", _ {
		Mono<Strike> k{settings(48.F, tau_for(3072), q<27>(0.08))};
		k.on<&Strike::trigger_at>(uint32_t{3}, q<27>(0.42));
		const std::vector<Q<27>> out = render(k, 4800);
		expect(digest(raws<27>(out))).to_equal(records::kStrike);
	});
});
// clang-format on

DELUGE_SPEC(fixed_strike_spec, fixed_strike_spec_body)
