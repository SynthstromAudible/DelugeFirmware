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

// Drives the LFO and each of its waves as freestanding building blocks: no Sound, Voice, ParamManager or engine
// context. The exact-value cases pin each wave's Q31 outputs bit for bit. Runs on x86 (SIMDe) and ARM/QEMU via CTest.

#include "util/synth_noise.h" // the noise stream the S&H, random-walk and warbler draw from
#include <cstdint>

#include "support/spec_main.h"
#include <cppspec.hpp>
import deluge.dsp.core;
import deluge.dsp.fixed.bandlimited;
import deluge.dsp.fixed.noise;
import deluge.dsp.fixed.osc;
import deluge.instruments.classic.types;
import deluge.instruments.classic.audio.modulation;

namespace {
using deluge::dsp::Q;
using deluge::dsp::UQ;
using deluge::instruments::classic::audio::modulation::Lfo;
using deluge::instruments::classic::audio::modulation::lfo_wave::Block;
using deluge::instruments::classic::audio::modulation::lfo_wave::SampleHold;
using deluge::instruments::classic::audio::modulation::lfo_wave::Sine;
using deluge::instruments::classic::audio::modulation::lfo_wave::Warbler;
using deluge::instruments::classic::types::LfoResync;
using deluge::instruments::classic::types::LFOType;

/// One block of @p lfo's @p shape at the increment's word, as the value's word.
int32_t render(Lfo& lfo, uint32_t samples, LFOType shape, uint32_t increment) {
	return lfo
	    .render({.samples = samples, .shape = shape, .increment = UQ<32>::from_raw(increment)}, deluge::synth_noise)
	    .raw();
}

/// One block of the wave @p wave from the phase word @p phase, which it moves on, as the value's word. A period starts
/// at phase 0 or strictly inside the block.
template <class Wave>
int32_t render(Wave& wave, uint32_t& phase, uint32_t increment, uint32_t samples) {
	Block block{.phase = UQ<32>::from_raw(phase),
	            .increment = Wave::increment(UQ<32>::from_raw(increment)),
	            .samples = samples};
	block.period_starts = block.phase == UQ<32>{} || (block.end() < block.phase && block.end() != UQ<32>{});
	int32_t value = 0;
	if constexpr (requires { Wave::value(block.phase); }) {
		value = Wave::value(block.phase).raw();
	}
	else {
		value = wave.render(block, deluge::synth_noise).raw();
	}
	phase = block.end().raw();
	return value;
}

/// A note-on's start phase for @p shape, read from a note-on that draws from its own stream.
uint32_t local_start(LFOType shape) {
	deluge::dsp::fixed::Cong scratch{1};
	Lfo lfo;
	(void)lfo.note_on(shape, scratch);
	return lfo.phase.raw();
}

// Restarts the noise stream the LFO is passed at a fixed seed, so the random waves' draws are deterministic. Call this
// at the start of any case that exercises randomness.
void seedRng() {
	deluge::synth_noise.seed(13287131);
}
} // namespace

// clang-format off
describe lfo_spec_body("LFO", ${
	// ---- Deterministic waveforms: exact q31 outputs ----
	it("renders a global triangle from zero", _ {
		Lfo lfo;
		lfo.resync(LFOType::Triangle, LfoResync::KeepState, {});
		expect(render(lfo, 10, LFOType::Triangle, 100)).to_equal(0);
		expect(render(lfo, 0, LFOType::Triangle, 0)).to_equal(10 * 100 * 2); // slope of 2 per phase step
	});

	it("renders a local triangle from the negative extreme", _ {
		Lfo lfo;
		expect(lfo.note_on(LFOType::Triangle, deluge::synth_noise).raw()).to_equal(INT32_MIN);
		expect(render(lfo, 10, LFOType::Triangle, 100)).to_equal(INT32_MIN);
		expect(render(lfo, 0, LFOType::Triangle, 0)).to_equal(INT32_MIN + 2000);
	});

	it("renders a global sine from zero", _ {
		Lfo lfo;
		lfo.resync(LFOType::Sine, LfoResync::KeepState, {});
		expect(lfo.phase.raw()).to_equal(0U); // sin(0) == 0
		lfo.phase = UQ<32>::from_raw(1024);
		// (2^31)*sin(2*pi*1024/(2^32)) == 3216.99
		expect(render(lfo, 0, LFOType::Sine, 0)).to_equal(3216);
	});

	it("renders a local sine from the negative extreme", _ {
		Lfo lfo;
		(void)lfo.note_on(LFOType::Sine, deluge::synth_noise);
		expect(lfo.phase.raw()).to_equal(3221225472U);
		expect(render(lfo, 10, LFOType::Sine, 100)).to_equal(-2147418112);
		expect(render(lfo, 0, LFOType::Sine, 0)).to_equal(-2147418082);
	});

	it("renders a saw with the same initial phase for local and global", _ {
		Lfo lfo;
		lfo.resync(LFOType::Saw, LfoResync::KeepState, {});
		expect(lfo.phase.raw()).to_equal(local_start(LFOType::Saw));
		expect(render(lfo, 10, LFOType::Saw, 100)).to_equal(INT32_MIN);
		expect(render(lfo, 0, LFOType::Saw, 0)).to_equal(INT32_MIN + 1000);
	});

	it("renders a square and crosses its phase-width threshold", _ {
		Lfo lfo;
		lfo.resync(LFOType::Square, LfoResync::KeepState, {});
		expect(lfo.phase.raw()).to_equal(local_start(LFOType::Square));
		expect(render(lfo, 0, LFOType::Square, 0)).to_equal(INT32_MAX); // the start is the positive extreme, kept
		lfo.phase = UQ<32>::from_raw(0x80000001);                         // force over the phase width
		expect(render(lfo, 0, LFOType::Square, 0)).to_equal(INT32_MIN);
	});

	// ---- Random waveforms: deterministic under a fixed synth_noise seed ----
	it("samples and holds a random value per period", _ {
		seedRng();
		Lfo lfo;
		lfo.resync(LFOType::SampleAndHold, LfoResync::KeepState, {});
		expect(lfo.phase.raw()).to_equal(local_start(LFOType::SampleAndHold));
		expect(lfo.phase.raw()).to_equal(0U);

		int32_t value = render(lfo, 10, LFOType::SampleAndHold, 10);
		expect(value).to_equal(-1392915738);
		expect(lfo.phase.raw()).to_equal(100U);

		value = render(lfo, 10, LFOType::SampleAndHold, 10); // held — no change
		expect(value).to_equal(-1392915738);
		expect(lfo.phase.raw()).to_equal(200U);

		lfo.phase = UQ<32>{}; // force a new period
		value = render(lfo, 10, LFOType::SampleAndHold, 10);
		expect(value).to_equal(-28442955);
		expect(lfo.phase.raw()).to_equal(100U);

		lfo.phase = UQ<32>::from_raw(UINT32_MAX); // next advance overflows -> new period
		value = render(lfo, 10, LFOType::SampleAndHold, 10);
		expect(value).to_equal(-1725170056);
		expect(lfo.phase.raw()).to_equal(99U);
	});

	it("random-walks a biased value per period", _ {
		seedRng();
		Lfo lfo;
		lfo.resync(LFOType::RandomWalk, LfoResync::KeepState, {});
		expect(lfo.phase.raw()).to_equal(0U);

		int32_t value = render(lfo, 10, LFOType::RandomWalk, 10);
		expect(value).to_equal(-2948644);
		expect(lfo.phase.raw()).to_equal(100U);

		value = render(lfo, 10, LFOType::RandomWalk, 10); // held
		expect(value).to_equal(-2948644);

		lfo.phase = UQ<32>{}; // a new period: a step from the held value, biased home
		value = render(lfo, 10, LFOType::RandomWalk, 10);
		expect(value).to_equal(-81695597);

		lfo.phase = UQ<32>::from_raw(UINT32_MAX); // overflow -> new period
		value = render(lfo, 10, LFOType::RandomWalk, 10);
		expect(value).to_equal(-176780677);
		expect(lfo.phase.raw()).to_equal(99U);
	});

	// ---- Global re-sync vs playback-start reset (upstream #5039) ----
	it("keeps a global sample-and-hold value across clock re-syncs", _ {
		seedRng();
		Lfo lfo;
		lfo.resync(LFOType::SampleAndHold, LfoResync::KeepState, {});
		const int32_t held = render(lfo, 1, LFOType::SampleAndHold, 100);
		expect(held).not_().to_equal(0);

		// Sound's resync restarts the phase and moves it on by the clock's offset: successive resyncs within a period
		for (uint32_t offset = 0x20000000; offset < 0xE0000000; offset += 0x20000000) {
			lfo.resync(LFOType::SampleAndHold, LfoResync::KeepState, UQ<32>::from_raw(offset));
			expect(render(lfo, 1, LFOType::SampleAndHold, 100)).to_equal(held);
		}

		lfo.phase = UQ<32>::from_raw(UINT32_MAX);
		const int32_t next = render(lfo, 1, LFOType::SampleAndHold, 100);
		expect(next).not_().to_equal(held);
		expect(render(lfo, 1, LFOType::SampleAndHold, 100)).to_equal(next);
	});

	it("keeps random-waveform state across a global re-sync but not a local one", _ {
		for (LFOType type : {LFOType::SampleAndHold, LFOType::RandomWalk, LFOType::Warbler}) {
			seedRng();
			Lfo lfo;
			(void)lfo.note_on(type, deluge::synth_noise);
			render(lfo, 1, type, 0x10000000);
			lfo.phase = UQ<32>::from_raw(0x40000000);
			Lfo copy = lfo;
			const int32_t before = render(copy, 1, type, 1);

			Lfo resynced = lfo;
			resynced.resync(type, LfoResync::KeepState, {});
			resynced.phase = UQ<32>::from_raw(0x40000000);
			expect(render(resynced, 1, type, 1)).to_equal(before);

			// A note-on starts with fresh wave state: the same draws give the same values
			deluge::dsp::fixed::Cong fresh_noise{7};
			deluge::dsp::fixed::Cong noted_noise{7};
			Lfo fresh;
			(void)fresh.note_on(type, fresh_noise);
			fresh.phase = UQ<32>::from_raw(0x40000000);
			Lfo noted = lfo;
			(void)noted.note_on(type, noted_noise);
			noted.phase = UQ<32>::from_raw(0x40000000);
			expect(render(noted, 1, type, 1)).to_equal(render(fresh, 1, type, 1));
		}
	});

	it("resets random-waveform state on playback start", _ {
		for (LFOType type : {LFOType::SampleAndHold, LFOType::RandomWalk, LFOType::Warbler}) {
			seedRng();
			Lfo lfo;
			lfo.resync(type, LfoResync::ResetState, {});
			render(lfo, 1, type, 0x10000000);

			lfo.resync(type, LfoResync::ResetState, {});
			Lfo fresh;
			fresh.resync(type, LfoResync::ResetState, {});
			expect(lfo.phase.raw()).to_equal(fresh.phase.raw());
			lfo.phase = UQ<32>::from_raw(0x40000000);
			fresh.phase = UQ<32>::from_raw(0x40000000);
			expect(render(lfo, 1, type, 1)).to_equal(render(fresh, 1, type, 1));
		}
	});

	it("samples and holds again after a playback restart", _ {
		seedRng();
		Lfo lfo;
		for (int restart = 0; restart < 2; ++restart) {
			lfo.resync(LFOType::SampleAndHold, LfoResync::ResetState, {});
			const int32_t held = render(lfo, 1, LFOType::SampleAndHold, 100);
			expect(held).not_().to_equal(0);
			lfo.resync(LFOType::SampleAndHold, LfoResync::KeepState, UQ<32>::from_raw(0x20000000));
			expect(render(lfo, 1, LFOType::SampleAndHold, 100)).to_equal(held);
		}
	});

	it("warbles at double phase rate", _ {
		seedRng();
		Lfo lfo;
		(void)lfo.note_on(LFOType::Warbler, deluge::synth_noise);
		expect(lfo.phase.raw()).to_equal(0U);
		render(lfo, 10, LFOType::Warbler, 100);
		// The warbler advances phase at 2x the supplied increment (100 * 10 * 2).
		expect(lfo.phase.raw()).to_equal(2000U);
	});

	it("skips at the configured rate for every wave, the warbler's half speed kept", _ {
		for (LFOType type : {LFOType::Sine, LFOType::SampleAndHold, LFOType::Warbler}) {
			Lfo lfo;
			lfo.resync(type, LfoResync::ResetState, {});
			const uint32_t start = lfo.phase.raw();
			lfo.skip(10, UQ<32>::from_raw(100));
			expect(lfo.phase.raw() - start).to_equal(1000U);
		}
	});

	it("misses a period a block passes whole, as it always has (L7)", _ {
		seedRng();
		Lfo lfo;
		lfo.resync(LFOType::SampleAndHold, LfoResync::ResetState, {});
		const int32_t held = render(lfo, 1, LFOType::SampleAndHold, 1); // phase 0: the first period's draw
		// 128 samples of 2^25 is one whole turn: the block ends where it began, so no wrap is seen
		expect(render(lfo, 128, LFOType::SampleAndHold, 1U << 25)).to_equal(held);
		expect(lfo.phase.raw()).to_equal(1U);
	});

	it("warbles toward a target more than full scale away, not away from it", _ {
		// Held near the top, the target near the bottom: the distance, about -2^32, saturates rather than wrapping
		// positive, so the held value moves down toward the target.
		Warbler warbler;
		warbler.held = Q<31>::from_raw(2000000000);
		warbler.target = Q<31>::from_raw(-2000000000);
		uint32_t phase = 0;
		const int32_t held = render(warbler, phase, 1 << 20, 16);
		expect(held).to_be_less_than(2000000000);
	});

	// ---- The random waves draw once a period (L1, L2, L6) and the warbler's speed wraps as the device does (L3) ----
	it("draws once for a period whose end a block lands on exactly (L1)", _ {
		seedRng();
		Lfo lfo;
		lfo.resync(LFOType::SampleAndHold, LfoResync::ResetState, {});
		const int32_t first = render(lfo, 10, LFOType::SampleAndHold, 1U << 26); // phase 0: the first period's value
		lfo.phase = UQ<32>::from_raw(0U - 1000U);
		expect(render(lfo, 10, LFOType::SampleAndHold, 100)).to_equal(first); // lands on 2^32: the period it ends holds
		const int32_t next = render(lfo, 10, LFOType::SampleAndHold, 100);    // phase 0: the next period's one draw
		expect(next).not_().to_equal(first);
		expect(render(lfo, 10, LFOType::SampleAndHold, 100)).to_equal(next);
	});

	it("keeps its walk across a global resync onto a period's start (L2)", _ {
		seedRng();
		Lfo lfo;
		lfo.resync(LFOType::RandomWalk, LfoResync::ResetState, {});
		int32_t held = render(lfo, 10, LFOType::RandomWalk, 10);
		for (int step = 0; step < 100000 && held > -2 * 214748364 && held < 2 * 214748364; ++step) {
			lfo.phase = UQ<32>::from_raw(0xFFFFFF00U); // wraps past 0 to 0x100: a step, not a landing
			held = render(lfo, 128, LFOType::RandomWalk, 4);
		}
		expect(held).not_().to_be_between(-2 * 214748364 + 1, 2 * 214748364 - 1);
		lfo.resync(LFOType::RandomWalk, LfoResync::KeepState, {}); // a resync exactly onto a period's start
		const int32_t after = render(lfo, 10, LFOType::RandomWalk, 10);
		// A step from the held value moves it by at most |held|/16 + range/2; a fresh centred draw lands within range/2
		const int64_t moved = int64_t{after} - held;
		expect(moved < 0 ? -moved : moved).to_be_less_than((int64_t{held < 0 ? -held : held} / 16) + 107374183);
	});

	it("draws once for a note-on and its first block (L6)", _ {
		for (auto type : {LFOType::SampleAndHold, LFOType::RandomWalk}) {
			seedRng();
			Lfo lfo;
			const int32_t at_note_on = lfo.note_on(type, deluge::synth_noise).raw();
			expect(render(lfo, 128, type, 1000)).to_equal(at_note_on);
			deluge::dsp::fixed::Cong one_on{13287131};
			(void)one_on.next();
			expect(deluge::synth_noise.next()).to_equal(one_on.next()); // the stream is one word on, not two
		}
	});

	it("warbles past a speed of full scale, wrapping as the device does (L3)", _ {
		Warbler warbler;
		warbler.target = Q<31>::max();
		warbler.speed = Q<31>::from_raw(INT32_MAX - 10);
		uint32_t phase = 0;
		// The pull is the doubled increment's top 24 bits (2^13) times the distance (full scale), 4095 a sample: 16
		// samples carry the speed past full scale to INT32_MIN + 65509, and the held value saturates there
		expect(render(warbler, phase, 1U << 20, 16)).to_equal(INT32_MIN + 65509);
	});

	// ---- The individual generators in isolation (the payoff of the decomposition) ----
	it("advances phase through a stateless generator", _ {
		Sine sine;
		uint32_t phase = 0;
		expect(render(sine, phase, 100, 10)).to_equal(deluge::dsp::fixed::kSineTable.value(0));
		expect(phase).to_equal(1000U); // 100 * 10
	});

	it("keeps a sample-and-hold value until the next period", _ {
		seedRng();
		SampleHold sh;
		uint32_t phase = 0;
		int32_t first = render(sh, phase, 10, 10); // phase==0 -> fresh sample
		int32_t held = render(sh, phase, 10, 10);  // mid-period -> same value
		expect(held).to_equal(first);
	});

	// ---- Wave LUT sanity (ported from the retired suite's WaveTest) ----
	it("computes the triangle wave around its turnover points", _ {
		using deluge::dsp::fixed::triangle;
		expect(triangle(UINT32_MAX)).to_equal(-2147483647);
		expect(triangle(0)).to_equal(-2147483648);
		expect(triangle(1073741824)).to_equal(0);
		expect(triangle(2147483648u)).to_equal(2147483647);
		expect(triangle(3221225472u)).to_equal(-1);
	});
});
// clang-format on

DELUGE_SPEC(lfo_spec, lfo_spec_body)
