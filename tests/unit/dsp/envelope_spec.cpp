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

// Exercises the Envelope as a freestanding ADSR building block — constructed and driven with zero
// Sound/Voice/ParamManager/engine context, which is the whole point of the first-principles
// refactor. Asserts the stage-machine contract (the audio bit-exactness itself is pinned end-to-end
// by the golden masters). Runs on x86 (SIMDe) and ARM/QEMU via CTest.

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
using deluge::dsp::fixed::StageChange;
using deluge::instruments::classic::audio::modulation::AttackStart;
using deluge::instruments::classic::audio::modulation::Envelope;
using deluge::instruments::classic::audio::modulation::HasSustain;
using Stage = deluge::instruments::classic::audio::modulation::EnvelopeStage;

constexpr int32_t kFull = 2147483647; // q31 max == a fully-open envelope level.
constexpr int32_t kOff = -2147483648; // the centred output of a silent envelope.
constexpr uint32_t kBlock = 16;       // samples per render block.
constexpr uint32_t kRate = 65536;     // a moderate per-sample rate (a stage spans ~8 blocks at this).

// Start a note: from the attack's foot, or straight in its decay at @p sustain.
StageChange start(Envelope& env, AttackStart attack = AttackStart::Attack, int32_t sustain = 0) {
	return env.start({.attack = attack, .sustain = Q<31>::from_raw(sustain)}).change;
}

// Whether the envelope sits at its attack's foot, not yet moved.
bool at_attack_start(const Envelope& env) {
	return env.stage() == Stage::Attack && env.run.position.position == 0;
}

// Render one block of the classic ADSR, as the voice renders a default sound.
int32_t render(Envelope& env, uint32_t attack, uint32_t decay, uint32_t sustain, uint32_t release) {
	return env
	    .render(kBlock, {.attack = UQ<23>::from_raw(attack),
	                     .decay = UQ<23>::from_raw(decay),
	                     .release = UQ<23>::from_raw(release),
	                     .sustain = Q<31>::from_raw(static_cast<int32_t>(sustain))})
	    .level.raw();
}

// Drive the envelope until it reaches @p target (or give up), returning the blocks taken.
int32_t driveUntil(Envelope& env, Stage target, uint32_t attack, uint32_t decay, uint32_t sustain, uint32_t release) {
	for (int32_t i = 0; i < 1000; ++i) {
		if (env.stage() == target) {
			return i;
		}
		render(env, attack, decay, sustain, release);
	}
	return -1;
}
} // namespace

// clang-format off
describe envelope_spec_body("Envelope", ${
	it("starts a note at the bottom of the attack stage", _ {
		Envelope env;
		start(env);
		expect(env.stage()).to_equal(Stage::Attack);
		expect(at_attack_start(env)).to_be_truthy();
		expect(env.run.level.raw()).to_equal(0);
	});

	it("can start straight in decay at full level", _ {
		Envelope env;
		start(env, AttackStart::SkipToDecay, kFull);
		expect(env.stage()).to_equal(Stage::Decay);
		expect(env.run.level.raw()).to_equal(kFull);
	});

	it("rises monotonically through the attack", _ {
		Envelope env;
		start(env);
		int32_t first = render(env, kRate, kRate, kFull, kRate);
		int32_t second = render(env, kRate, kRate, kFull, kRate);
		expect(env.stage()).to_equal(Stage::Attack); // still attacking at this rate
		expect(first).to_be_less_than(second);
		expect(at_attack_start(env)).to_equal(false); // it has advanced
	});

	it("ends an attack under way at once at a very fast rate, however the rate times the block wraps", _ {
		// 2^28 × 16 samples is 2^32, which a 32-bit step wraps to 0, and INT32_MAX × 16 to −16: the attack must still
		// end, as a step past the stage's end does.
		for (const uint32_t fast : {uint32_t{1} << 28, uint32_t{0x7fffffff}}) {
			Envelope env;
			start(env);
			render(env, kRate, kRate, kFull, kRate); // the attack under way
			render(env, fast, kRate, kFull, kRate);
			expect(env.stage()).not_().to_equal(Stage::Attack);
		}
	});

	it("settles in sustain near the sustain level", _ {
		Envelope env;
		start(env);
		expect(driveUntil(env, Stage::Sustain, kRate, kRate, kFull, kRate)).to_be_greater_than(0);
		// Hold a while to let the smoother settle, then the output should be near full (positive).
		int32_t level = 0;
		for (int32_t i = 0; i < 50; ++i) {
			level = render(env, kRate, kRate, kFull, kRate);
		}
		expect(env.stage()).to_equal(Stage::Sustain);
		expect(level).to_be_greater_than(0);
	});

	it("releases down to silence and turns off", _ {
		Envelope env;
		start(env);
		driveUntil(env, Stage::Sustain, kRate, kRate, kFull, kRate);
		std::ignore = env.key_up(HasSustain::Yes);
		expect(env.stage()).to_equal(Stage::Release);
		expect(driveUntil(env, Stage::Off, kRate, kRate, kFull, kRate)).to_be_greater_than(0);
		expect(render(env, kRate, kRate, kFull, kRate)).to_equal(kOff); // stays silent once off
	});

	it("ignores a note-off when there is no sustain to release", _ {
		Envelope env;
		start(env);
		std::ignore = env.key_up(HasSustain::No);
		// The note-off is deferred, not acted on — we're still in the attack, not releasing.
		expect(env.stage()).to_equal(Stage::Attack);
	});

	it("reports a stage change at a note-on, and none from a block that stays in its stage", _ {
		Envelope env;
		expect(start(env)).to_equal(StageChange::Yes);
		const auto out = env.render(kBlock, {.attack = UQ<23>::from_raw(kRate),
		                                     .decay = UQ<23>::from_raw(kRate),
		                                     .release = UQ<23>::from_raw(kRate),
		                                     .sustain = Q<31>::from_raw(kFull)});
		expect(out.change).to_equal(StageChange::No);
	});

	it("enters the requested stage at the requested fast-release rate", _ {
		Envelope env;
		start(env);
		std::ignore = env.fast_release(UQ<23>::from_raw(5000));
		expect(env.stage()).to_equal(Stage::FastRelease);
		expect(env.fast_rate.raw()).to_equal(5000u);
	});
});
// clang-format on

DELUGE_SPEC(envelope_spec, envelope_spec_body)
