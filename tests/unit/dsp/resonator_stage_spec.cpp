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
// The resonator stage: an exciter into the FIR string, each part lanes-as-time over its slot's line. Every pooled part
// is its solo render bit for bit (re-lays, Poly4's transpose, kinds per part, late notes, reused slots); a released
// string damps and ends once quiet, and a held one never ends for a silent block.

#include "dsp/core/flush_to_zero.h"
#include "dsp/core/sample.h"
#include "synth/pool/owned_pool.h"
#include "synth/pool/resonator_stage.h"

#include "pool_harness.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <numbers>
#include <tuple>
#include <vector>

#include "synth/pool/stage.h"

#include "support/matchers/value_matchers.h" // IWYU pragma: keep — host: use of undeclared identifier 'to_be_at_most'
#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::synth::fp;
using deluge::dsp::f32;

namespace {

constexpr std::size_t kBlock = 128;
constexpr f32 kRate = 44100.f;
using Chain = std::tuple<ResonatorStage>;
using Pool = OwnedPool<Chain, 16, kBlock>;
constexpr std::size_t kLineBytes = ResonatorStage::line_bytes(ResonatorKind::String);

/// The decay, in seconds, that gives the loop gain @p gain a pass at @p note: T60 = −3·P / (fs·log10 g).
[[nodiscard]] f32 decay_for(f32 gain, f32 note) {
	const double period = kRate / (440.0 * std::exp2((note - 69.0) / 12.0));
	return static_cast<f32>(-3.0 * period / (kRate * std::log10(static_cast<double>(gain))));
}

/// The block values each case plays with: a string at the note's pitch.
f32 g_decay = 5.27f; ///< Seconds: a gain of 0.995 a pass at note 60.
f32 g_damping = 0.f;
f32 g_brightness = 0.2f;
f32 g_position = 0.f;
f32 g_structure = 0.4f; ///< Marimba.
f32 g_character = 0.5f;
f32 g_level = 1.f;    ///< The exciter's level: the Bow's speed.
f32 g_shape = 0.665f; ///< 0 to 1, as each kind reads it: a burst's decay of 2,000 samples here.

template <class Part, class Blocks>
void controls(const Part& part, Blocks& blocks) {
	auto& b = std::get<0>(blocks);
	b.frequency = (440.f * std::exp2((part.on.note - 69.f) / 12.f)) / kRate;
	b.decay = g_decay * kRate;
	b.brightness = g_brightness;
	b.position = g_position;
	b.structure = g_structure;
	b.character = g_character;
	b.release_damping = g_damping;
	b.exciter_level = g_level;
	b.exciter_shape = g_shape;
}

using Harness = pool_harness::Harness<Pool, kBlock>;
[[nodiscard]] std::unique_ptr<Harness> harness(ExciterKind exciter = ExciterKind::Noise,
                                               ResonatorKind resonator = ResonatorKind::String) {
	auto h = std::make_unique<Harness>(Pool::Shared{}, &controls<Pool::Part, Pool::Blocks>);
	h->use_lines(kLineBytes);
	h->set_settings({ResonatorStage::SettingsT{.exciter = exciter, .resonator = resonator}});
	return h;
}

/// One part alone through the stage, @p blocks blocks: its output, and whether it had finished after each block.
struct Played {
	std::vector<f32> out;
	std::vector<bool> finished;
};
[[nodiscard]] Played play(ExciterKind exciter, f32 note, std::size_t blocks, std::size_t release_at = 1'000'000,
                          ResonatorKind resonator = ResonatorKind::String) {
	pool_harness::Solo<Chain, kBlock> solo{Pool::Shared{},
	                                       {ResonatorStage::SettingsT{.exciter = exciter, .resonator = resonator}},
	                                       NoteOn{.note = note, .velocity = 1.f},
	                                       std::max(kLineBytes, ResonatorStage::line_bytes(resonator))};
	Pool::Blocks b{};
	controls(Pool::Part{.on = {.note = note}}, b);
	Played p;
	for (std::size_t k = 0; k < blocks; ++k) {
		if (k == release_at) {
			solo.release();
		}
		const auto y = solo.block(b);
		p.out.insert(p.out.end(), y.begin(), y.end());
		p.finished.push_back(solo.finished());
	}
	return p;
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

[[nodiscard]] double energy(const std::vector<f32>& y, std::size_t from, std::size_t to) {
	double e = 0.0;
	for (std::size_t i = from; i < to; ++i) {
		e += static_cast<double>(y[i]) * y[i];
	}
	return e;
}

/// The period of @p y over [from, from + span), by the autocorrelation's peak near @p guess, refined by a parabola.
[[nodiscard]] double period(const std::vector<f32>& y, std::size_t from, std::size_t span, double guess) {
	const auto corr = [&](std::size_t lag) {
		double s = 0.0;
		for (std::size_t i = from; i < from + span; ++i) {
			s += static_cast<double>(y[i]) * y[i + lag];
		}
		return s;
	};
	const auto lo = static_cast<std::size_t>(guess * 0.9);
	const auto hi = static_cast<std::size_t>(guess * 1.1) + 2;
	std::size_t best = lo;
	double peak = corr(lo);
	for (std::size_t lag = lo + 1; lag <= hi; ++lag) {
		if (const double c = corr(lag); c > peak) {
			peak = c;
			best = lag;
		}
	}
	const double a = corr(best - 1);
	const double c = corr(best + 1);
	return static_cast<double>(best) + (0.5 * (a - c) / (a - (2.0 * peak) + c));
}

} // namespace

// clang-format off
describe resonator_stage_spec_body("ResonatorStage", ${
	deluge::dsp::fp::FlushToZero ftz;
	before_each([] {
		g_decay = 5.27f;
		g_damping = 0.f;
		g_brightness = 0.2f;
		g_position = 0.f;
		g_structure = 0.4f;
		g_character = 0.5f;
		g_level = 1.f;
		g_shape = 0.665f;
	});

	it("rings at the note's pitch", _ {
		g_decay = decay_for(0.999f, 57.f);
		const Played p = play(ExciterKind::Noise, 57.f, 64); // A3, 220 Hz
		const double expected = kRate / 220.0;
		const double cents = 1200.0 * std::log2(expected / period(p.out, 2048, 2048, expected));
		to_be_at_most(expect(std::fabs(cents)), 1.0);
	});

	it("plays every pooled part as its solo render, kinds per part, across re-lays and Poly4's transpose", _ {
		auto h = harness(ExciterKind::Noise);
		uint32_t order = 0;
		std::vector<Pool::VoiceId> v;
		for (std::size_t k = 0; k < 6; ++k) {
			h->set_settings({ResonatorStage::SettingsT{.exciter = k % 2 == 0 ? ExciterKind::Noise : ExciterKind::Mallet}});
			v.push_back(h->pool.note_on({.note = 48.f + (3.f * static_cast<f32>(k)), .velocity = 0.6f}, ++order));
			h->block();
			h->block();
		}
		for (std::size_t k = 0; k < 4; ++k) {
			h->fade(v[k]);
			h->block();
			h->block();
		}
		expect(h->compared).to_be_greater_than(std::size_t{8000});
		expect(h->mismatches).to_equal(std::size_t{0});
	});

	it("damps a released string", _ {
		g_decay = decay_for(0.999f, 57.f);
		const Played held = play(ExciterKind::Noise, 57.f, 48, 8);
		g_damping = 0.5f;
		const Played damped = play(ExciterKind::Noise, 57.f, 48, 8);
		const std::size_t from = 8 * kBlock;
		const std::size_t to = from + 4096;
		to_be_at_most(expect(energy(damped.out, from, to)), 0.1 * energy(held.out, from, to));
	});

	it("ends a released voice once quiet, and never before its release", _ {
		g_decay = decay_for(0.9f, 69.f);
		const Played p = play(ExciterKind::Noise, 69.f, 200, 40);
		for (std::size_t k = 0; k < 40; ++k) {
			expect(p.finished[k]).to_equal(false);
		}
		std::size_t ended = 0;
		for (std::size_t k = 40; k < p.finished.size() && ended == 0; ++k) {
			ended = p.finished[k] ? k : 0;
		}
		expect(ended).to_be_greater_than(std::size_t{40});
		f32 tail = 0.f; // the blocks before it ended were under the floor
		for (std::size_t i = (ended + 1 - ResonatorStage::kQuietBlocks) * kBlock; i < (ended + 1) * kBlock; ++i) {
			tail = std::max(tail, std::fabs(p.out[i]));
		}
		to_be_at_most(expect(tail), ResonatorStage::kQuietFloor);
	});

	it("rings 60 dB down in the decay whatever the pitch", _ {
		g_decay = 1.f;
		g_brightness = 1.f; // the FIR [0, 1, 0]: the loop loses only its gain
		g_shape = 0.f;      // a 50-sample burst
		for (const f32 note : {45.f, 69.f}) {
			const Played p = play(ExciterKind::Noise, note, 420);
			// The fundamental's level half a second apart: the decay is its T60 (the high harmonics, which the read's
			// interpolation damps each pass, die sooner)
			const double f = 440.0 * std::exp2((note - 69.0) / 12.0) / kRate;
			const double fall = 20.0 * std::log10(bin(p.out, 2048, 2048, f) / bin(p.out, 2048 + 22050, 2048, f));
			to_be_at_most(expect(std::fabs(fall - 30.0) / 30.0), 0.1);
		}
	});

	it("caps the gain on a top note at a long decay", _ {
		g_decay = 30.f;
		const Played p = play(ExciterKind::Noise, 117.7f, 64); // a period of 6 samples
		std::size_t finite = 0;
		for (const f32 y : p.out) {
			finite += std::isfinite(y) ? 1 : 0;
		}
		expect(finite).to_equal(p.out.size());
		to_be_at_most(expect(energy(p.out, 60 * kBlock, 64 * kBlock)), energy(p.out, 16 * kBlock, 20 * kBlock));
	});

	it("falls silent quickly at the shortest decay", _ {
		g_decay = 0.05f;
		const Played p = play(ExciterKind::Noise, 33.f, 200, 4);
		std::size_t finite = 0;
		for (const f32 y : p.out) {
			finite += std::isfinite(y) ? 1 : 0;
		}
		expect(finite).to_equal(p.out.size());
		expect(p.finished[4 + 172]).to_equal(true); // half a second after its release
	});

	it("reaches the pickup", _ {
		const Played off = play(ExciterKind::Noise, 57.f, 16);
		g_position = 0.5f;
		const Played on = play(ExciterKind::Noise, 57.f, 16);
		std::size_t differ = 0;
		for (std::size_t i = 0; i < off.out.size(); ++i) {
			differ += off.out[i] != on.out[i] ? 1 : 0;
		}
		expect(differ).to_be_greater_than(std::size_t{1000});
	});

	it("does not end a held note in a silent block", _ {
		g_shape = 0.f; // particles at 1e-4 a sample: most blocks are silent
		const Played p = play(ExciterKind::Grains, 60.f, 64);
		for (const bool f : p.finished) {
			expect(f).to_equal(false);
		}
	});

	it("reaches the next note with a kind edit and leaves the ringing one", _ {
		auto h = harness(ExciterKind::Noise);
		std::ignore = h->pool.note_on({.note = 52.f, .velocity = 0.8f}, 1);
		for (int b = 0; b < 3; ++b) {
			h->block();
		}
		h->set_settings({ResonatorStage::SettingsT{.exciter = ExciterKind::Mallet}});
		g_shape = 0.475f; // a mallet 40 samples wide
		std::ignore = h->pool.note_on({.note = 59.f, .velocity = 0.8f}, 2);
		for (int b = 0; b < 4; ++b) {
			h->block();
		}
		expect(h->mismatches).to_equal(std::size_t{0}); // each part as its own Solo, started with its own kind
	});

	it("runs a late note of odd length", _ {
		auto h = harness();
		std::ignore = h->pool.note_on({.note = 50.f}, 1);
		h->block();
		std::ignore = h->pool.note_on({.note = 55.f, .velocity = 0.7f, .offset = 37}, 2);
		for (int b = 0; b < 4; ++b) {
			h->block();
		}
		expect(h->mismatches).to_equal(std::size_t{0});
	});

	it("rings Modal's reference mode at the note's pitch", _ {
		g_decay = 2.f;
		const Played p = play(ExciterKind::Mallet, 57.f, 96, 1'000'000, ResonatorKind::Modal); // marimba: 1, 4, 10 …
		// The marimba's upper modes are inharmonic, so the reference mode is found as the windowed DFT's peak near it,
		// scanned in 0.05-cent steps
		double best = 0.0;
		double best_cents = 0.0;
		for (double c = -20.0; c <= 20.0; c += 0.05) {
			const double m = bin(p.out, 2048, 8192, (220.0 / kRate) * std::exp2(c / 1200.0));
			best_cents = m > best ? c : best_cents;
			best = std::max(best, m);
		}
		to_be_at_most(expect(std::fabs(best_cents)), 1.0);
	});

	it("rings Modal as its shape's modes, not a string's harmonics", _ {
		g_brightness = 1.f;
		const Played p = play(ExciterKind::Mallet, 57.f, 96, 1'000'000, ResonatorKind::Modal); // marimba: 1, 4, 10 …
		const double f = 220.0 / kRate;
		const double second = bin(p.out, 2048, 8192, 4.0 * f); // the marimba's second mode
		const double octave = bin(p.out, 2048, 8192, 2.0 * f); // a string's second harmonic: no mode there
		to_be_at_least(expect(second), 30.0 * octave);
	});

	it("moves a ringing Modal note's structure without losing it", _ {
		// Marimba at 220 Hz voices 10 modes, membrane more: the new group comes in mid-note
		pool_harness::Solo<Chain, kBlock> solo{Pool::Shared{},
		                                       {ResonatorStage::SettingsT{.exciter = ExciterKind::Mallet,
		                                                                  .resonator = ResonatorKind::Modal}},
		                                       NoteOn{.note = 57.f, .velocity = 1.f},
		                                       kLineBytes};
		Pool::Blocks b{};
		std::size_t finite = 0;
		std::size_t samples = 0;
		f32 last = 0.f;
		for (std::size_t k = 0; k < 64; ++k) {
			g_structure = 0.4f + (0.2f * std::min(static_cast<f32>(k) / 32.f, 1.f)); // to membrane, a block at a time
			controls(Pool::Part{.on = {.note = 57.f}}, b);
			const auto y = solo.block(b);
			for (const f32 v : y) {
				finite += std::isfinite(v) ? 1 : 0;
				++samples;
				last = std::fabs(v) > 0.f ? std::fabs(v) : last;
			}
		}
		expect(finite).to_equal(samples);
		expect(last).to_be_greater_than(0.f);
	});

	it("plays every pooled Modal part as its solo render, across re-lays and Poly4", _ {
		auto h = harness(ExciterKind::Mallet, ResonatorKind::Modal);
		uint32_t order = 0;
		std::vector<Pool::VoiceId> v;
		for (std::size_t k = 0; k < 6; ++k) {
			v.push_back(h->pool.note_on({.note = 48.f + (3.f * static_cast<f32>(k)), .velocity = 0.6f}, ++order));
			h->block();
			h->block();
		}
		for (std::size_t k = 0; k < 4; ++k) {
			h->fade(v[k]);
			h->block();
			h->block();
		}
		expect(h->compared).to_be_greater_than(std::size_t{8000});
		expect(h->mismatches).to_equal(std::size_t{0});
	});

	it("starts a Modal part silent in a slot a String used", _ {
		auto h = harness();
		const auto first = h->pool.note_on({.note = 50.f, .velocity = 1.f}, 1);
		for (int b = 0; b < 4; ++b) {
			h->block();
		}
		h->fade(first);
		for (int b = 0; b < 3; ++b) {
			h->block();
		}
		h->set_settings({ResonatorStage::SettingsT{.exciter = ExciterKind::Mallet, .resonator = ResonatorKind::Modal}});
		std::ignore = h->pool.note_on({.note = 62.f, .velocity = 0.f}, 2); // struck at level 0
		f32 heard = 0.f;
		for (int b = 0; b < 4; ++b) {
			h->block();
			for (std::size_t i = 0; i < kBlock; ++i) {
				heard = std::max(heard, std::fabs(h->pool.output(0, i)));
			}
		}
		expect(heard).to_equal(0.f);
		expect(h->mismatches).to_equal(std::size_t{0});
	});

	it("restarts a stolen slot's modes at rest", _ {
		auto h = std::make_unique<pool_harness::Harness<OwnedPool<Chain, 1, kBlock>, kBlock>>(
		    OwnedPool<Chain, 1, kBlock>::Shared{}, &controls<OwnedPool<Chain, 1, kBlock>::Part, OwnedPool<Chain, 1, kBlock>::Blocks>);
		h->use_lines(kLineBytes);
		h->set_settings({ResonatorStage::SettingsT{.exciter = ExciterKind::Mallet, .resonator = ResonatorKind::Modal}});
		for (uint32_t k = 0; k < 4; ++k) { // each steals the last; after the first steal the slots come round again
			std::ignore = h->pool.note_on({.note = 55.f + static_cast<f32>(4 * k), .velocity = 0.7f}, k + 1);
			for (int b = 0; b < 3; ++b) {
				h->block();
			}
		}
		expect(h->mismatches).to_equal(std::size_t{0});
	});

	it("damps a released Modal voice and ends it once quiet", _ {
		g_decay = 3.f;
		const Played held = play(ExciterKind::Mallet, 57.f, 700, 1'000'000, ResonatorKind::Modal);
		g_damping = 1.f; // every T60 a tenth: 0.3 s
		const Played damped = play(ExciterKind::Mallet, 57.f, 700, 8, ResonatorKind::Modal);
		const std::size_t from = 8 * kBlock;
		const std::size_t to = from + 8192;
		to_be_at_most(expect(energy(damped.out, from, to)), 0.25 * energy(held.out, from, to));
		std::size_t ended = 0;
		for (std::size_t k = 8; k < damped.finished.size() && ended == 0; ++k) {
			ended = damped.finished[k] ? k : 0;
		}
		expect(ended).to_be_greater_than(std::size_t{8});
		to_be_at_most(expect(ended), std::size_t{8 + 690}); // within 2 s of its release
	});

	it("sustains a held Bowed note and rings out after release", _ {
		g_damping = 0.5f;
		const Played p = play(ExciterKind::Bow, 57.f, 1700, 600, ResonatorKind::Bowed);
		const double first = energy(p.out, 300 * kBlock, 450 * kBlock);
		const double second = energy(p.out, 450 * kBlock, 600 * kBlock);
		to_be_at_least(expect(first), 1e-6);
		to_be_at_most(expect(std::fabs(10.0 * std::log10(second / first))), 1.0);
		std::size_t ended = 0;
		for (std::size_t k = 600; k < p.finished.size() && ended == 0; ++k) {
			ended = p.finished[k] ? k : 0;
		}
		expect(ended).to_be_greater_than(std::size_t{600});
		to_be_at_most(expect(ended), std::size_t{600 + 1034}); // within 3 s of its release
	});

	it("keeps bowing a hard-played note at low pressure", _ {
		g_character = 0.f; // the lightest bow
		g_shape = 0.f;     // a 5 ms attack
		const auto level = [](f32 speed) {
			g_level = speed;
			const Played p = play(ExciterKind::Bow, 57.f, 300, 1'000'000, ResonatorKind::Bowed);
			return std::sqrt(energy(p.out, 200 * kBlock, 300 * kBlock) / (100.0 * kBlock));
		};
		const double soft = level(0.5f);
		const double hard = level(1.f);
		g_character = 0.5f;
		const double mid_soft = level(0.5f);
		const double mid_hard = level(1.f);
		// A light bow played hard no longer slips into near silence (it measured −13.5 dB before the bow's top speed);
		// at a middling pressure, harder is louder. A bowed string's level grows little with speed: pressure is its
		// dynamics.
		to_be_at_least(expect(hard), 0.01);
		to_be_at_least(expect(20.0 * std::log10(hard / soft)), -3.0);
		to_be_at_least(expect(mid_hard), mid_soft);
	});

	it("restarts a stolen bow mid-lift at rest", _ {
		using Pool1 = OwnedPool<Chain, 1, kBlock>;
		auto h = std::make_unique<pool_harness::Harness<Pool1, kBlock>>(Pool1::Shared{},
		                                                                  &controls<Pool1::Part, Pool1::Blocks>);
		h->use_lines(kLineBytes);
		h->set_settings({ResonatorStage::SettingsT{.exciter = ExciterKind::Bow, .resonator = ResonatorKind::Bowed}});
		const auto first = h->pool.note_on({.note = 55.f, .velocity = 0.8f}, 1);
		for (int b = 0; b < 8; ++b) {
			h->block();
		}
		h->release(first); // the bow lifts over 20 ms: about 7 blocks
		h->block();
		h->block();
		std::ignore = h->pool.note_on({.note = 59.f, .velocity = 0.8f}, 2); // steals it mid-lift
		for (int b = 0; b < 8; ++b) {
			h->block();
		}
		expect(h->mismatches).to_equal(std::size_t{0});
	});

	it("rises slowly with a long attack", _ {
		g_shape = 1.f; // the bow's attack: 1.5 s
		const Played p = play(ExciterKind::Bow, 57.f, 560, 1'000'000, ResonatorKind::Bowed);
		const double early = energy(p.out, 0, 34 * kBlock);           // the first 0.1 s
		const double full = energy(p.out, 517 * kBlock, 551 * kBlock); // 1.5–1.6 s
		to_be_at_most(expect(std::sqrt(early)), std::sqrt(full) / 5.0); // 14 dB under: a slow, light bow still sticks
	});

	it("plays Bow into String as Noise", _ {
		const Played bow = play(ExciterKind::Bow, 57.f, 32);
		const Played noise = play(ExciterKind::Noise, 57.f, 32);
		std::size_t differ = 0;
		for (std::size_t i = 0; i < bow.out.size(); ++i) {
			differ += bow.out[i] != noise.out[i] ? 1 : 0;
		}
		expect(differ).to_equal(std::size_t{0});
	});

	it("rings a Mallet into Bowed and decays", _ {
		const Played p = play(ExciterKind::Mallet, 57.f, 1034, 1'000'000, ResonatorKind::Bowed);
		std::size_t finite = 0;
		f32 top = 0.f;
		for (const f32 v : p.out) {
			finite += std::isfinite(v) ? 1 : 0;
			top = std::max(top, std::fabs(v));
		}
		expect(finite).to_equal(p.out.size());
		expect(top).to_be_greater_than(0.001f);
		const std::size_t quarter = 11025;
		to_be_at_most(expect(energy(p.out, p.out.size() - quarter, p.out.size())), 0.01 * energy(p.out, 0, quarter));
	});

	it("plays every pooled Bowed part as its solo render, across re-lays and Poly4", _ {
		auto h = harness(ExciterKind::Bow, ResonatorKind::Bowed);
		uint32_t order = 0;
		std::vector<Pool::VoiceId> v;
		for (std::size_t k = 0; k < 6; ++k) {
			v.push_back(h->pool.note_on({.note = 48.f + (3.f * static_cast<f32>(k)), .velocity = 0.6f}, ++order));
			h->block();
			h->block();
		}
		for (std::size_t k = 0; k < 4; ++k) {
			h->fade(v[k]);
			h->block();
			h->block();
		}
		expect(h->compared).to_be_greater_than(std::size_t{8000});
		expect(h->mismatches).to_equal(std::size_t{0});
	});

	it("starts a Bowed part silent in a slot a Modal used, and restarts a stolen bow at rest", _ {
		using Pool1 = OwnedPool<Chain, 1, kBlock>;
		auto h = std::make_unique<pool_harness::Harness<Pool1, kBlock>>(Pool1::Shared{},
		                                                                  &controls<Pool1::Part, Pool1::Blocks>);
		h->use_lines(kLineBytes);
		h->set_settings({ResonatorStage::SettingsT{.exciter = ExciterKind::Mallet, .resonator = ResonatorKind::Modal}});
		std::ignore = h->pool.note_on({.note = 50.f, .velocity = 1.f}, 1);
		for (int b = 0; b < 4; ++b) {
			h->block();
		}
		h->set_settings({ResonatorStage::SettingsT{.exciter = ExciterKind::Bow, .resonator = ResonatorKind::Bowed}});
		std::ignore = h->pool.note_on({.note = 55.f, .velocity = 0.8f}, 2); // steals the Modal note
		for (int b = 0; b < 4; ++b) {
			h->block();
		}
		std::ignore = h->pool.note_on({.note = 59.f, .velocity = 0.8f}, 3); // steals the bow while it plays
		for (int b = 0; b < 6; ++b) {
			h->block();
		}
		expect(h->mismatches).to_equal(std::size_t{0});
	});

	it("rings a struck Body at the note and decays", _ {
		g_structure = 0.f; // every line the period
		g_brightness = 0.9f;
		g_decay = 1.f;
		const Played p = play(ExciterKind::Mallet, 57.f, 1034, 1'000'000, ResonatorKind::Body);
		double best = 0.0;
		double best_cents = 0.0;
		for (double c = -30.0; c <= 30.0; c += 0.05) {
			const double m = bin(p.out, 2048, 8192, (220.0 / kRate) * std::exp2(c / 1200.0));
			best_cents = m > best ? c : best_cents;
			best = std::max(best, m);
		}
		to_be_at_most(expect(std::fabs(best_cents)), 1.0);
		const std::size_t quarter = 11025;
		to_be_at_most(expect(energy(p.out, p.out.size() - quarter, p.out.size())), 0.01 * energy(p.out, 0, quarter));
	});

	it("plays every pooled Body part as its solo render, across re-lays and Poly4", _ {
		auto h = std::make_unique<Harness>(Pool::Shared{}, &controls<Pool::Part, Pool::Blocks>);
		h->use_lines(ResonatorStage::line_bytes(ResonatorKind::Body));
		h->set_settings({ResonatorStage::SettingsT{.exciter = ExciterKind::Mallet, .resonator = ResonatorKind::Body}});
		uint32_t order = 0;
		std::vector<Pool::VoiceId> v;
		for (std::size_t k = 0; k < 6; ++k) {
			g_structure = 0.2f * static_cast<f32>(k % 5); // each part its own shape, moving as it is re-laid
			v.push_back(h->pool.note_on({.note = 48.f + (3.f * static_cast<f32>(k)), .velocity = 0.6f}, ++order));
			h->block();
			h->block();
		}
		for (std::size_t k = 0; k < 4; ++k) {
			h->fade(v[k]);
			h->block();
			h->block();
		}
		expect(h->compared).to_be_greater_than(std::size_t{8000});
		expect(h->mismatches).to_equal(std::size_t{0});
	});

	it("starts a Body part silent in a slot a String used", _ {
		using Pool1 = OwnedPool<Chain, 1, kBlock>;
		auto h = std::make_unique<pool_harness::Harness<Pool1, kBlock>>(Pool1::Shared{},
		                                                                  &controls<Pool1::Part, Pool1::Blocks>);
		h->use_lines(ResonatorStage::line_bytes(ResonatorKind::Body));
		const auto first = h->pool.note_on({.note = 50.f, .velocity = 1.f}, 1);
		for (int b = 0; b < 4; ++b) {
			h->block();
		}
		h->fade(first);
		for (int b = 0; b < 3; ++b) {
			h->block();
		}
		h->set_settings({ResonatorStage::SettingsT{.exciter = ExciterKind::Mallet, .resonator = ResonatorKind::Body}});
		std::ignore = h->pool.note_on({.note = 62.f, .velocity = 0.f}, 2); // struck at level 0
		f32 heard = 0.f;
		for (int b = 0; b < 4; ++b) {
			h->block();
			for (std::size_t i = 0; i < kBlock; ++i) {
				heard = std::max(heard, std::fabs(h->pool.output(0, i)));
			}
		}
		expect(heard).to_equal(0.f);
		expect(h->mismatches).to_equal(std::size_t{0});
	});

	it("plays Bow into Body as Noise", _ {
		const Played bow = play(ExciterKind::Bow, 57.f, 32, 1'000'000, ResonatorKind::Body);
		const Played noise = play(ExciterKind::Noise, 57.f, 32, 1'000'000, ResonatorKind::Body);
		std::size_t differ = 0;
		for (std::size_t i = 0; i < bow.out.size(); ++i) {
			differ += bow.out[i] != noise.out[i] ? 1 : 0;
		}
		expect(differ).to_equal(std::size_t{0});
		expect(energy(bow.out, 0, bow.out.size())).to_be_greater_than(0.0);
	});

	it("rings Body's own modes below the note, where a string has none", _ {
		g_structure = 1.f; // the lines at 1, 1.287, 1.589 and 1.913 periods: no line at half the period
		g_brightness = 1.f;
		g_decay = 3.f;
		const Played body = play(ExciterKind::Mallet, 57.f, 96, 1'000'000, ResonatorKind::Body);
		const Played string = play(ExciterKind::Mallet, 57.f, 96);
		const double f = 220.0 / kRate;
		// The body's longer lines (1.29 to 1.91 periods) ring below the note, where a string has nothing
		const auto below = [&](const Played& p) {
			double e = 0.0;
			for (double r = 0.45; r <= 0.9; r += 0.005) {
				e = std::max(e, bin(p.out, 2048, 8192, r * f));
			}
			return e / bin(p.out, 2048, 8192, f);
		};
		to_be_at_least(expect(below(body)), 4.0 * below(string));
	});

	it("damps a released Body and ends it once quiet", _ {
		g_decay = 3.f;
		g_damping = 1.f;
		const Played p = play(ExciterKind::Mallet, 57.f, 700, 8, ResonatorKind::Body);
		std::size_t ended = 0;
		for (std::size_t k = 8; k < p.finished.size() && ended == 0; ++k) {
			ended = p.finished[k] ? k : 0;
		}
		expect(ended).to_be_greater_than(std::size_t{8});
		to_be_at_most(expect(ended), std::size_t{8 + 690});
	});

	it("hears nothing of its slot's previous part", _ {
		auto h = harness();
		const auto first = h->pool.note_on({.note = 50.f}, 1);
		for (int b = 0; b < 4; ++b) {
			h->block();
		}
		h->fade(first);
		for (int b = 0; b < 3; ++b) {
			h->block();
		}
		std::ignore = h->pool.note_on({.note = 62.f, .velocity = 0.5f}, 2);
		for (int b = 0; b < 4; ++b) {
			h->block();
		}
		expect(h->mismatches).to_equal(std::size_t{0});
	});
});
// clang-format on

DELUGE_SPEC(resonator_stage_spec, resonator_stage_spec_body)
