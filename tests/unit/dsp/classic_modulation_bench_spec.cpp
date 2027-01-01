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

// Classic's envelope against the legacy reference (reference_classic_modulation.h), timed a block at a time in each
// stage a voice spends its blocks in: attack, decay, sustain, release, fast release, and an AR note following its
// level. Both render the same blocks to the same words, which the spec checks. The suite's build only proves the
// timing loop runs; the cost comparison is an -O2 build of this unit, whose table the
// CLASSIC_MODULATION_BENCH_BLOCKS environment variable lengthens (blocks a stage, default 4096).

#include "reference_classic_modulation.h"
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

#include "support/spec_main.h"
#include <cppspec.hpp>

import std.compat;
import deluge.dsp.core;
import deluge.instruments.classic.audio.modulation;
import deluge.instruments.classic.state;

namespace {
namespace ref = deluge::dsp::test::ref_modulation;
using deluge::dsp::Q;
using deluge::dsp::UQ;
using deluge::instruments::classic::audio::modulation::AttackStart;
using deluge::instruments::classic::audio::modulation::Envelope;
using deluge::instruments::classic::audio::modulation::EnvelopeParams;
using deluge::instruments::classic::audio::modulation::HasSustain;
using deluge::instruments::classic::state::EnvelopeMode;
using deluge::instruments::classic::state::EnvelopeState;

constexpr uint32_t kBlock = 128;
constexpr uint32_t kSlow = 64;        ///< A stage of 131,072 samples: a run's blocks never end it.
constexpr uint32_t kReset = 64;       ///< Blocks between restarts from the stage's seed, so the stage never ends.
constexpr int32_t kSustain = 1 << 30; ///< Half scale.

/// The block a stage is timed in: the same words for both.
struct Words {
	uint32_t attack = kSlow;
	uint32_t decay = kSlow;
	uint32_t release = kSlow;
	int32_t sustain = kSustain;
	EnvelopeMode mode = EnvelopeMode::Adsr;
};

/// A stage: its block, and both envelopes put in it.
struct Stage {
	const char* name;
	Words words;
	ref::Envelope old_seed;
	Envelope new_seed;
};

EnvelopeState shape_of(EnvelopeMode mode) {
	EnvelopeState s{};
	s.mode = mode;
	return s;
}

[[gnu::noinline]] Q<31> old_block(ref::Envelope& env, const Words& w) {
	return env.render(kBlock, w.attack, w.decay, Q<31>::from_raw(w.sustain), w.release, shape_of(w.mode), Q<31>{});
}

[[gnu::noinline]] Q<31> new_block(Envelope& env, const Words& w) {
	return env
	    .render(kBlock, EnvelopeParams{.attack = UQ<23>::from_raw(w.attack),
	                                   .decay = UQ<23>::from_raw(w.decay),
	                                   .release = UQ<23>::from_raw(w.release),
	                                   .sustain = Q<31>::from_raw(w.sustain),
	                                   .shape = shape_of(w.mode)})
	    .level;
}

/// Both envelopes started alike, then @p blocks blocks of @p w rendered into each.
void prime(Stage& s, AttackStart attack, const Words& w, uint32_t blocks) {
	const EnvelopeState shape = shape_of(w.mode);
	std::ignore = s.old_seed.note_on(attack == AttackStart::SkipToDecay, Q<31>::from_raw(w.sustain), shape);
	std::ignore = s.new_seed.start({.attack = attack, .sustain = Q<31>::from_raw(w.sustain), .shape = shape});
	for (uint32_t b = 0; b < blocks; ++b) {
		std::ignore = old_block(s.old_seed, w);
		std::ignore = new_block(s.new_seed, w);
	}
}

/// The six stages, each primed.
std::vector<Stage> stages() {
	std::vector<Stage> out;
	{
		Stage s{.name = "attack", .words = {}};
		prime(s, AttackStart::Attack, s.words, 1);
		out.push_back(s);
	}
	{
		Stage s{.name = "decay", .words = {}};
		prime(s, AttackStart::SkipToDecay, s.words, 1);
		out.push_back(s);
	}
	{
		// The decay ends in the first block; the sustain then smooths toward a target that moves each restart
		Stage s{.name = "sustain", .words = {.decay = 1U << 23}};
		prime(s, AttackStart::SkipToDecay, s.words, 2);
		s.words.sustain = kSustain / 2;
		out.push_back(s);
	}
	{
		Stage s{.name = "release", .words = {.decay = 1U << 23}};
		prime(s, AttackStart::SkipToDecay, s.words, 2);
		s.old_seed.note_off(true);
		std::ignore = s.new_seed.key_up(HasSustain::Yes);
		out.push_back(s);
	}
	{
		Stage s{.name = "fast release", .words = {.decay = 1U << 23}};
		prime(s, AttackStart::SkipToDecay, s.words, 2);
		s.old_seed.unconditional_release(ref::Envelope::Stage::FastRelease, kSlow);
		std::ignore = s.new_seed.fast_release(UQ<23>::from_raw(kSlow));
		out.push_back(s);
	}
	{
		// An AR note at its level after an instant attack, following a level it has not reached
		Stage s{.name = "AR follow", .words = {.attack = 1U << 23, .mode = EnvelopeMode::Ar}};
		prime(s, AttackStart::Attack, s.words, 2);
		s.words.sustain = kSustain / 4;
		out.push_back(s);
	}
	return out;
}

uint32_t blocks_a_stage() {
	const char* text = std::getenv("CLASSIC_MODULATION_BENCH_BLOCKS");
	const long blocks = text != nullptr ? std::strtol(text, nullptr, 10) : 0;
	return blocks > 0 ? static_cast<uint32_t>(blocks) : 4096;
}

/// One side's time a block, in ns, and the sum of its words.
struct Timed {
	double ns;
	int64_t sum;
};

template <typename Env, typename Block>
Timed time_side(const Env& seed, const Words& w, uint32_t blocks, Block block) {
	using clock = std::chrono::steady_clock;
	Env env = seed;
	int64_t sum = 0;
	const auto t0 = clock::now();
	for (uint32_t b = 0; b < blocks; ++b) {
		if (b % kReset == 0) {
			env = seed;
		}
		sum += block(env, w).raw();
	}
	const auto t1 = clock::now();
	return {.ns = std::chrono::duration<double, std::nano>(t1 - t0).count() / blocks, .sum = sum};
}
} // namespace

// clang-format off
describe classic_modulation_bench_body("classic modulation bench", ${
	it("renders each stage's blocks to the reference's words, and times both", _ {
		const uint32_t blocks = blocks_a_stage();
		std::printf("block of %u samples, %u blocks a stage: old ns, new ns, new/old\n", kBlock, blocks);
		for (const Stage& s : stages()) {
			Timed best_old{.ns = 1e30, .sum = 0};
			Timed best_new{.ns = 1e30, .sum = 0};
			for (int pass = 0; pass < 3; ++pass) {
				const Timed o = time_side(s.old_seed, s.words, blocks, old_block);
				const Timed n = time_side(s.new_seed, s.words, blocks, new_block);
				best_old = o.ns < best_old.ns ? o : best_old;
				best_new = n.ns < best_new.ns ? n : best_new;
			}
			std::printf("%-13s %7.2f %7.2f %5.2f\n", s.name, best_old.ns, best_new.ns, best_new.ns / best_old.ns);
			expect(best_new.sum).to_equal(best_old.sum);
		}
	});
});
// clang-format on

DELUGE_SPEC(classic_modulation_bench_spec, classic_modulation_bench_body)
