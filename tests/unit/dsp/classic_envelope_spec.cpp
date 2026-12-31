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

// Classic's envelope quirks, one case each, and the sustain modulated to 0 (L5). The cases drive the envelope through
// the adapter below, so they read the same whatever its API.

#include <cstdint>

#include "support/spec_main.h"
#include <cppspec.hpp>

import std.compat;
import deluge.dsp.core;
import deluge.dsp.fixed.envelope;
import deluge.instruments.classic.audio.modulation;
import deluge.instruments.classic.state;

namespace {
using deluge::dsp::Q;
using deluge::dsp::UQ;
using deluge::dsp::fixed::EnvelopeCurve;
using deluge::instruments::classic::audio::modulation::AttackStart;
using deluge::instruments::classic::audio::modulation::Envelope;
using deluge::instruments::classic::audio::modulation::HasSustain;
using deluge::instruments::classic::audio::modulation::ReleaseFrom;
using deluge::instruments::classic::state::EnvelopeMode;
using deluge::instruments::classic::state::EnvelopeState;

constexpr int32_t kFull = 0x7FFF'FFFF;
constexpr int32_t kHalf = 1 << 30;

enum class Stage : uint8_t { Attack, Hold, Decay, Sustain, Release, FastRelease, Off };

/// One block's params.
struct Block {
	uint32_t samples = 128;
	uint32_t attack = 1U << 16;
	uint32_t decay = 1U << 16;
	int32_t sustain = kHalf;
	uint32_t release = 1U << 16;
	EnvelopeMode mode = EnvelopeMode::Adsr;
	int8_t curve = 32;
	int32_t follow = 0;
};

namespace drive {
EnvelopeState shape(EnvelopeMode mode, int8_t curve) {
	EnvelopeState s{};
	s.mode = mode;
	s.curve = curve;
	return s;
}
UQ<23> rate(uint32_t word) {
	return UQ<23>::from_raw(word);
}
void start(Envelope& env, bool skip, int32_t sustain, EnvelopeMode mode = EnvelopeMode::Adsr, int8_t curve = 32) {
	std::ignore = env.start({.attack = skip ? AttackStart::SkipToDecay : AttackStart::Attack,
	                         .sustain = Q<31>::from_raw(sustain),
	                         .shape = shape(mode, curve)});
}
int32_t render(Envelope& env, const Block& b) {
	return env
	    .render(b.samples, {.attack = rate(b.attack),
	                        .decay = rate(b.decay),
	                        .release = rate(b.release),
	                        .sustain = Q<31>::from_raw(b.sustain),
	                        .shape = shape(b.mode, b.curve),
	                        .follow_input = Q<31>::from_raw(b.follow)})
	    .level.raw();
}
int32_t render_clip(Envelope& env, const Block& b) {
	return env
	    .render_clip(b.samples, {.attack = rate(b.attack),
	                             .decay = rate(b.decay),
	                             .release = rate(b.release),
	                             .sustain = Q<31>::from_raw(b.sustain)})
	    .level.raw();
}
void key_up(Envelope& env, bool has_sustain) {
	std::ignore = env.key_up(has_sustain ? HasSustain::Yes : HasSustain::No);
}
void release(Envelope& env) {
	std::ignore = env.release();
}
void release_full_if_unstarted(Envelope& env) {
	std::ignore = env.release(ReleaseFrom::FullIfUnstarted);
}
void fast_release(Envelope& env, uint32_t r) {
	std::ignore = env.fast_release(rate(r));
}
void resume(Envelope& env, int32_t level) {
	env.resume_attack(Q<31>::from_raw(level));
}
Stage stage(const Envelope& env) {
	return static_cast<Stage>(env.stage());
}
int32_t level(const Envelope& env) {
	return env.run.level.raw();
}
uint32_t fast_rate(const Envelope& env) {
	return env.fast_rate.raw();
}
} // namespace drive

/// Two levels' product rounded half up, as integers.
int32_t times(int32_t a, int32_t b) {
	return static_cast<int32_t>(((int64_t{a} * b) + (int64_t{1} << 30)) >> 31);
}
/// A level centred as the output is.
int32_t centred(int32_t level) {
	return static_cast<int32_t>(static_cast<uint32_t>(level - kHalf) << 1);
}

/// An ADSR note held in Sustain at @p sustain.
Envelope held(int32_t sustain) {
	Envelope env;
	drive::start(env, true, sustain);
	Block b{.decay = 1U << 23, .sustain = sustain};
	for (int i = 0; i < 4 && drive::stage(env) != Stage::Sustain; ++i) {
		drive::render(env, b);
	}
	return env;
}
} // namespace

// clang-format off
describe classic_envelope_spec_body("classic's envelope", ${
	it("fades a held note whose sustain is modulated to 0, then ends it (L5)", _ {
		Envelope env = held(kHalf);
		expect(drive::stage(env)).to_equal(Stage::Sustain);
		const Block to_zero{.sustain = 0};
		int32_t last = drive::level(env);
		int blocks = 0;
		while (drive::stage(env) != Stage::Off && blocks < 150) {
			drive::render(env, to_zero);
			++blocks;
			if (drive::stage(env) != Stage::Off) {
				expect(drive::level(env)).to_be_less_than(last);
				last = drive::level(env);
			}
		}
		expect(blocks).to_be_greater_than(1);
		expect(blocks).to_be_less_than(150);
	});

	it("fades a held note whose envelope turns AHD under its sustain, then ends it (L5)", _ {
		Envelope env = held(kHalf);
		const Block ahd{.mode = EnvelopeMode::Ahd};
		drive::render(env, ahd);
		expect(drive::stage(env)).to_equal(Stage::Sustain);
		expect(drive::level(env)).to_be_greater_than(0);
		int blocks = 1;
		while (drive::stage(env) != Stage::Off && blocks < 150) {
			drive::render(env, ahd);
			++blocks;
		}
		expect(blocks).to_be_less_than(150);
	});

	it("releases a waiting key-up at the end of a block in a sustain, AHD's included (Q1, L5)", _ {
		Envelope env = held(kHalf);
		drive::key_up(env, false);
		expect(drive::stage(env)).to_equal(Stage::Sustain);
		const int32_t out = drive::render(env, {.mode = EnvelopeMode::Ahd});
		expect(drive::stage(env)).to_equal(Stage::Release);
		expect(out).to_equal(centred(drive::level(env)));
	});

	it("waits with a key-up and no sustain until the sustain, then releases from its level (Q1)", _ {
		Envelope env;
		drive::start(env, false, kHalf);
		drive::key_up(env, false);
		expect(drive::stage(env)).to_equal(Stage::Attack);
		const Block b{.attack = 1U << 18, .decay = 1U << 18};
		int blocks = 0;
		while (drive::stage(env) < Stage::Release && blocks < 100) {
			const int32_t out = drive::render(env, b);
			++blocks;
			if (drive::stage(env) == Stage::Release) {
				expect(out).to_equal(centred(kHalf));
			}
		}
		expect(drive::stage(env)).to_equal(Stage::Release);
		expect(drive::render(env, b)).to_be_less_than(centred(kHalf));
	});

	it("releases a waiting key-up at the next block's start once the mode turns AR (Q1)", _ {
		Envelope env;
		drive::start(env, false, kHalf);
		drive::render(env, {.attack = 1U << 10});
		drive::key_up(env, false);
		expect(drive::stage(env)).to_equal(Stage::Attack);
		const int32_t before = drive::level(env);
		drive::render(env, {.release = 1U << 10, .mode = EnvelopeMode::Ar});
		expect(drive::stage(env)).to_equal(Stage::Release);
		expect(drive::level(env)).to_be_less_than(before + 1);
	});

	it("keys up by mode: AHD waits, AR and MPE release, ADSR by its sustain", _ {
		for (const EnvelopeMode mode : {EnvelopeMode::Adsr, EnvelopeMode::Ahd, EnvelopeMode::Ar, EnvelopeMode::Mpe}) {
			for (const bool sustain : {false, true}) {
				Envelope env;
				drive::start(env, false, kHalf, mode);
				drive::render(env, {.mode = mode});
				drive::key_up(env, sustain);
				const bool releases = mode == EnvelopeMode::Ar || mode == EnvelopeMode::Mpe
				                      || (mode == EnvelopeMode::Adsr && sustain);
				if (releases) {
					expect(drive::stage(env)).to_equal(Stage::Release);
				}
				else {
					expect(drive::stage(env)).not_().to_equal(Stage::Release);
				}
			}
		}
	});

	it("runs AHD to its end with a key-up waiting", _ {
		Envelope env;
		drive::start(env, false, kHalf, EnvelopeMode::Ahd);
		drive::key_up(env, true);
		const Block b{.attack = 1U << 18, .decay = 1U << 16, .release = 1U << 18, .mode = EnvelopeMode::Ahd};
		int blocks = 0;
		while (drive::stage(env) != Stage::Off && blocks < 100) {
			drive::render(env, b);
			expect(drive::stage(env)).not_().to_equal(Stage::Release);
			++blocks;
		}
		expect(drive::stage(env)).to_equal(Stage::Off);
	});

	it("releases a clip's waiting key-up at the end of a block in its sustain (Q1)", _ {
		Envelope env;
		drive::start(env, true, kHalf);
		drive::key_up(env, false);
		const Block b{.decay = 1U << 23};
		drive::render_clip(env, b);
		expect(drive::stage(env)).to_equal(Stage::Release);
	});

	it("ratchets the fast release to twice the release, saturating; a release resets it (Q2)", _ {
		Envelope env = held(kHalf);
		drive::fast_release(env, 1000);
		drive::render(env, {.release = 5000});
		expect(drive::fast_rate(env)).to_equal(10000U);
		drive::render(env, {.release = 100});
		expect(drive::fast_rate(env)).to_equal(10000U);
		Envelope fast = held(kHalf);
		drive::fast_release(fast, 1000);
		drive::render(fast, {.release = 0xF000'0000});
		expect(drive::fast_rate(fast)).to_equal(0xFFFF'FFFFU);
		Envelope other = held(kHalf);
		drive::fast_release(other, 1000);
		drive::release(other);
		expect(drive::fast_rate(other)).to_equal(65536U);
	});

	it("holds AHD for the decay param sped up eightfold, at most a stage a sample (Q3)", _ {
		for (const auto& [decay, samples] : {std::pair{1U << 16, 16}, std::pair{1U << 20, 1}, std::pair{1U << 21, 1},
		                                     std::pair{(1U << 20) - 1, 2}}) {
			Envelope env;
			drive::start(env, true, kHalf, EnvelopeMode::Ahd);
			expect(drive::stage(env)).to_equal(Stage::Hold);
			int held_for = 0;
			while (drive::stage(env) == Stage::Hold && held_for < 100) {
				drive::render(env, {.samples = 1, .decay = decay, .mode = EnvelopeMode::Ahd});
				++held_for;
			}
			expect(held_for).to_equal(samples);
		}
	});

	it("attacks under AR even when told to skip it, and holds in Sustain (Q4)", _ {
		Envelope env;
		drive::start(env, true, kHalf, EnvelopeMode::Ar);
		expect(drive::stage(env)).to_equal(Stage::Attack);
		expect(drive::level(env)).to_equal(0);
		drive::render(env, {.mode = EnvelopeMode::Ar});
		expect(drive::stage(env)).to_equal(Stage::Sustain);
	});

	it("follows MPE's target, pulled under the sustain by a negative input and floored above 0 (Q4)", _ {
		const Block quarter{.attack = 1U << 20, .release = 1U << 20, .mode = EnvelopeMode::Mpe, .curve = 0,
		                    .follow = -kHalf};
		Envelope env;
		drive::start(env, false, kHalf, EnvelopeMode::Mpe, 0);
		for (int i = 0; i < 200; ++i) {
			drive::render(env, quarter);
		}
		expect(drive::level(env)).to_equal(kHalf + times(kFull - kHalf, -kHalf));
		Block none = quarter;
		none.follow = std::numeric_limits<int32_t>::min();
		none.sustain = 0;
		for (int i = 0; i < 200; ++i) {
			drive::render(env, none);
		}
		expect(drive::level(env)).to_equal(1);
		expect(drive::stage(env)).to_equal(Stage::Sustain);
	});

	it("releases a clip along its shallower curve (Q5)", _ {
		for (const bool clip : {false, true}) {
			Envelope env;
			drive::start(env, true, kFull);
			drive::release(env);
			const Block b{.sustain = kFull, .release = 1U << 14};
			const int32_t out = clip ? drive::render_clip(env, b) : drive::render(env, b);
			const int32_t falling = EnvelopeCurve{static_cast<int8_t>(clip ? 32 : 64)}.falling(128U << 14).raw();
			expect(out).to_equal(centred(times(falling, kFull)));
		}
	});

	it("starts a clip's skipped attack in its decay, never its hold", _ {
		Envelope env;
		drive::start(env, true, kHalf);
		expect(drive::stage(env)).to_equal(Stage::Decay);
		drive::render_clip(env, {.samples = 1, .decay = 0});
		expect(drive::stage(env)).to_equal(Stage::Decay);
	});

	it("keys up by the last render's mode (Q6)", _ {
		Envelope env;
		drive::start(env, false, kHalf);
		drive::render(env, {.attack = 1, .mode = EnvelopeMode::Ar});
		drive::key_up(env, false);
		expect(drive::stage(env)).to_equal(Stage::Release);
		Envelope waits;
		drive::start(waits, false, kHalf, EnvelopeMode::Ar);
		drive::render(waits, {.attack = 1});
		drive::key_up(waits, false);
		expect(drive::stage(waits)).to_equal(Stage::Attack);
	});

	it("resumes an attack along the start's curve, not a render's (Q6)", _ {
		Envelope env;
		drive::start(env, false, kHalf, EnvelopeMode::Adsr, 0);
		drive::render(env, {.samples = 1, .attack = 0, .curve = 50});
		drive::resume(env, kHalf);
		const uint32_t at = EnvelopeCurve{0}.position_of(Q<31>::from_raw(kHalf));
		drive::render(env, {.samples = 1, .attack = 0, .curve = 0});
		expect(drive::level(env)).to_equal(std::max(kFull - EnvelopeCurve{0}.falling(at).raw(), 1));
		expect(EnvelopeCurve{25}.position_of(Q<31>::from_raw(kHalf))).not_().to_equal(at);
	});

	it("releases an unstarted attack from full scale, a started one from its level (Q7)", _ {
		Envelope env;
		drive::start(env, false, kHalf);
		drive::release_full_if_unstarted(env);
		const Block b{.release = 1U << 14};
		expect(drive::render(env, b)).to_equal(centred(times(EnvelopeCurve{64}.falling(128U << 14).raw(), kFull)));
		Envelope moved;
		drive::start(moved, false, kHalf);
		drive::render(moved, {.samples = 1});
		const int32_t level = drive::level(moved);
		drive::release_full_if_unstarted(moved);
		expect(drive::render(moved, b)).to_equal(centred(times(EnvelopeCurve{64}.falling(128U << 14).raw(), level)));
	});

	it("centres its output: silent is the least word", _ {
		Envelope env;
		expect(drive::render(env, {})).to_equal(std::numeric_limits<int32_t>::min());
		drive::start(env, true, kFull);
		expect(drive::render(env, {.sustain = kFull})).to_equal(centred(kFull));
	});
});
// clang-format on

DELUGE_SPEC(classic_envelope_spec, classic_envelope_spec_body)
