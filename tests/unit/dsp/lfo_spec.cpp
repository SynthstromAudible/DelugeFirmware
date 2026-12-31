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

// Drives the LFO and each individual lfo_wave generator as freestanding building blocks — no Sound/Voice/
// ParamManager/engine context. The exact-value cases pin each waveform's q31 outputs bit for bit. Runs on
// x86 (SIMDe) and ARM/QEMU via CTest.

#include "instruments/classic/audio/modulation/lfo.h"
#include "plugin/types/sync.h"
#include "util/synth_noise.h" // the noise stream the S&H, random-walk and warbler draw from
#include <cstdint>

#include "support/spec_main.h"
#include <cppspec.hpp>
import deluge.dsp.core;
import deluge.dsp.fixed.bandlimited;
import deluge.dsp.fixed.osc;
import deluge.instruments.classic.types;
import deluge.instruments.classic.state;

namespace {
using deluge::dsp::UQ;

/// One block of @p lfo's wave at the increment's word, as the value's word.
int32_t render(LFO& lfo, int32_t num_samples, const deluge::instruments::classic::state::LfoState& config,
               uint32_t phase_increment) {
	return lfo.render(num_samples, config, UQ<32>::from_raw(phase_increment), deluge::synth_noise).raw();
}

/// One block of the wave generator @p wave from the phase word @p phase, which it moves on, as the value's word.
template <class Wave>
int32_t render(Wave& wave, uint32_t& phase, uint32_t phase_increment, int32_t num_samples) {
	UQ<32> typed = UQ<32>::from_raw(phase);
	const int32_t value = wave.render(typed, UQ<32>::from_raw(phase_increment), num_samples, deluge::synth_noise).raw();
	phase = typed.raw();
	return value;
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
		LFO lfo;
		const deluge::instruments::classic::state::LfoState conf{.shape = deluge::instruments::classic::types::LFOType::Triangle};
		lfo.set_global_initial_phase(conf);
		expect(render(lfo, 10, conf, 100)).to_equal(0);
		expect(render(lfo, 0, conf, 0)).to_equal(10 * 100 * 2); // slope of 2 per phase step
	});

	it("renders a local triangle from the negative extreme", _ {
		LFO lfo;
		const deluge::instruments::classic::state::LfoState conf{.shape = deluge::instruments::classic::types::LFOType::Triangle};
		lfo.set_local_initial_phase(conf);
		expect(render(lfo, 10, conf, 100)).to_equal(INT32_MIN);
		expect(render(lfo, 0, conf, 0)).to_equal(INT32_MIN + 2000);
	});

	it("renders a global sine from zero", _ {
		LFO lfo;
		const deluge::instruments::classic::state::LfoState conf{.shape = deluge::instruments::classic::types::LFOType::Sine};
		lfo.set_global_initial_phase(conf);
		expect((int32_t)lfo.phase().raw()).to_equal(0); // sin(0) == 0
		lfo.set_phase(UQ<32>::from_raw(1024));
		// (2^31)*sin(2*pi*1024/(2^32)) == 3216.99
		expect(render(lfo, 0, conf, 0)).to_equal(3216);
	});

	it("renders a local sine from the negative extreme", _ {
		LFO lfo;
		const deluge::instruments::classic::state::LfoState conf{.shape = deluge::instruments::classic::types::LFOType::Sine};
		lfo.set_local_initial_phase(conf);
		expect(lfo.phase().raw()).to_equal(3221225472u);
		expect(render(lfo, 10, conf, 100)).to_equal(-2147418112);
		expect(render(lfo, 0, conf, 0)).to_equal(-2147418082);
	});

	it("renders a saw with the same initial phase for local and global", _ {
		LFO lfo;
		const deluge::instruments::classic::state::LfoState conf{.shape = deluge::instruments::classic::types::LFOType::Saw};
		lfo.set_local_initial_phase(conf);
		uint32_t local_phase = lfo.phase().raw();
		lfo.set_global_initial_phase(conf);
		expect(lfo.phase().raw()).to_equal(local_phase);
		expect(render(lfo, 10, conf, 100)).to_equal(INT32_MIN);
		expect(render(lfo, 0, conf, 0)).to_equal(INT32_MIN + 1000);
	});

	it("renders a square and crosses its phase-width threshold", _ {
		LFO lfo;
		const deluge::instruments::classic::state::LfoState conf{.shape = deluge::instruments::classic::types::LFOType::Square};
		lfo.set_local_initial_phase(conf);
		uint32_t local_phase = lfo.phase().raw();
		lfo.set_global_initial_phase(conf);
		expect(lfo.phase().raw()).to_equal(local_phase);
		expect(render(lfo, 0, conf, 0)).to_equal(INT32_MAX); // historically the positive extreme
		lfo.set_phase(UQ<32>::from_raw(0x80000001));                           // force over the phase width
		expect(render(lfo, 0, conf, 0)).to_equal(INT32_MIN);
	});

	// ---- Random waveforms: deterministic under a fixed synth_noise seed ----
	it("samples and holds a random value per period", _ {
		seedRng();
		LFO lfo;
		deluge::instruments::classic::state::LfoState conf{.shape = deluge::instruments::classic::types::LFOType::SampleAndHold};
		lfo.set_local_initial_phase(conf);
		uint32_t local_phase = lfo.phase().raw();
		conf.sync_level = deluge::plugin::SyncLevel::Eighth;
		lfo.set_global_initial_phase(conf);
		expect(lfo.phase().raw()).to_equal(local_phase);
		expect(lfo.phase().raw()).to_equal(0u);

		int32_t value = render(lfo, 10, conf, 10);
		expect(value).to_equal(-1392915738);
		expect(lfo.phase().raw()).to_equal(100u);

		value = render(lfo, 10, conf, 10); // held — no change
		expect(value).to_equal(-1392915738);
		expect(lfo.phase().raw()).to_equal(200u);

		lfo.set_phase(UQ<32>::from_raw(0)); // force a new period
		value = render(lfo, 10, conf, 10);
		expect(value).to_equal(-28442955);
		expect(lfo.phase().raw()).to_equal(100u);

		lfo.set_phase(UQ<32>::from_raw(UINT32_MAX)); // next advance overflows -> new period
		value = render(lfo, 10, conf, 10);
		expect(value).to_equal(-1725170056);
		expect(lfo.phase().raw()).to_equal(99u);
	});

	it("random-walks a biased value per period", _ {
		seedRng();
		LFO lfo;
		deluge::instruments::classic::state::LfoState conf{.shape = deluge::instruments::classic::types::LFOType::RandomWalk};
		lfo.set_local_initial_phase(conf);
		conf.sync_level = deluge::plugin::SyncLevel::Eighth;
		lfo.set_global_initial_phase(conf);
		expect(lfo.phase().raw()).to_equal(0u);

		int32_t value = render(lfo, 10, conf, 10);
		expect(value).to_equal(-2948644);
		expect(lfo.phase().raw()).to_equal(100u);

		value = render(lfo, 10, conf, 10); // held
		expect(value).to_equal(-2948644);

		lfo.set_phase(UQ<32>::from_raw(0)); // force a new period
		value = render(lfo, 10, conf, 10);
		expect(value).to_equal(-78931243);

		lfo.set_phase(UQ<32>::from_raw(UINT32_MAX)); // overflow -> new period
		value = render(lfo, 10, conf, 10);
		expect(value).to_equal(-174189095);
		expect(lfo.phase().raw()).to_equal(99u);
	});

	// ---- Global re-sync vs playback-start reset (upstream #5039) ----
	it("keeps a global sample-and-hold value across clock re-syncs", _ {
		seedRng();
		LFO lfo;
		const deluge::instruments::classic::state::LfoState conf{.shape = deluge::instruments::classic::types::LFOType::SampleAndHold};
		lfo.set_global_initial_phase(conf);
		const int32_t held = render(lfo, 1, conf, 100);
		expect(held).not_().to_equal(0);

		// Sound::resyncGlobalLFOs() resets the initial phase and then adds the current clock offset.
		// Model successive re-syncs within one period.
		for (uint32_t offset = 0x20000000; offset < 0xE0000000; offset += 0x20000000) {
			lfo.set_global_initial_phase(conf);
			lfo.advance_phase(UQ<32>::from_raw(offset));
			expect(render(lfo, 1, conf, 100)).to_equal(held);
		}

		lfo.set_phase(UQ<32>::from_raw(UINT32_MAX));
		const int32_t next = render(lfo, 1, conf, 100);
		expect(next).not_().to_equal(held);
		expect(render(lfo, 1, conf, 100)).to_equal(next);
	});

	it("keeps random-waveform state across a global re-sync but not a local one", _ {
		for (deluge::instruments::classic::types::LFOType type : {deluge::instruments::classic::types::LFOType::SampleAndHold, deluge::instruments::classic::types::LFOType::RandomWalk, deluge::instruments::classic::types::LFOType::Warbler}) {
			seedRng();
			LFO lfo;
			const deluge::instruments::classic::state::LfoState conf{.shape = type};
			lfo.set_local_initial_phase(conf);
			render(lfo, 1, conf, 0x10000000);
			lfo.set_phase(UQ<32>::from_raw(0x40000000));
			LFO copy = lfo;
			const int32_t before = render(copy, 1, conf, 1);

			LFO resynced = lfo;
			resynced.set_global_initial_phase(conf);
			resynced.set_phase(UQ<32>::from_raw(0x40000000));
			expect(render(resynced, 1, conf, 1)).to_equal(before);

			// Per-voice note-on still starts with fresh waveform state.
			LFO fresh;
			fresh.set_local_initial_phase(conf);
			fresh.set_phase(UQ<32>::from_raw(0x40000000));
			LFO noted = lfo;
			noted.set_local_initial_phase(conf);
			noted.set_phase(UQ<32>::from_raw(0x40000000));
			expect(render(noted, 1, conf, 1)).to_equal(render(fresh, 1, conf, 1));
		}
	});

	it("resets random-waveform state on playback start", _ {
		for (deluge::instruments::classic::types::LFOType type : {deluge::instruments::classic::types::LFOType::SampleAndHold, deluge::instruments::classic::types::LFOType::RandomWalk, deluge::instruments::classic::types::LFOType::Warbler}) {
			seedRng();
			LFO lfo;
			const deluge::instruments::classic::state::LfoState conf{.shape = type};
			lfo.set_global_initial_phase(conf, true);
			render(lfo, 1, conf, 0x10000000);

			lfo.set_global_initial_phase(conf, true);
			LFO fresh;
			fresh.set_global_initial_phase(conf, true);
			expect(lfo.phase().raw()).to_equal(fresh.phase().raw());
			lfo.set_phase(UQ<32>::from_raw(0x40000000));
			fresh.set_phase(UQ<32>::from_raw(0x40000000));
			expect(render(lfo, 1, conf, 1)).to_equal(render(fresh, 1, conf, 1));
		}
	});

	it("samples and holds again after a playback restart", _ {
		seedRng();
		LFO lfo;
		const deluge::instruments::classic::state::LfoState conf{.shape = deluge::instruments::classic::types::LFOType::SampleAndHold};
		for (int restart = 0; restart < 2; ++restart) {
			lfo.set_global_initial_phase(conf, true);
			const int32_t held = render(lfo, 1, conf, 100);
			expect(held).not_().to_equal(0);
			lfo.set_global_initial_phase(conf);
			lfo.advance_phase(UQ<32>::from_raw(0x20000000));
			expect(render(lfo, 1, conf, 100)).to_equal(held);
		}
	});

	it("warbles at double phase rate", _ {
		seedRng();
		LFO lfo;
		const deluge::instruments::classic::state::LfoState conf{.shape = deluge::instruments::classic::types::LFOType::Warbler};
		lfo.set_local_initial_phase(conf);
		expect(lfo.phase().raw()).to_equal(0u);
		render(lfo, 10, conf, 100);
		// The warbler advances phase at 2x the supplied increment (100 * 10 * 2).
		expect(lfo.phase().raw()).to_equal(2000u);
	});

	it("warbles toward a target more than full scale away, not away from it", _ {
		// Held near the top, the target near the bottom: the distance, about -2^32, saturates rather than wrapping
		// positive, so the held value moves down toward the target.
		lfo_wave::Warbler warbler;
		warbler.held_value = deluge::dsp::Q<31>::from_raw(2000000000);
		warbler.target = deluge::dsp::Q<31>::from_raw(-2000000000);
		uint32_t phase = 0;
		const int32_t held = render(warbler, phase, 1 << 20, 16);
		expect(held).to_be_less_than(2000000000);
	});

	// ---- The individual generators in isolation (the payoff of the decomposition) ----
	it("advances phase through a stateless generator", _ {
		lfo_wave::Sine sine;
		uint32_t phase = 0;
		expect(render(sine, phase, 100, 10)).to_equal(deluge::dsp::fixed::kSineTable.value(0));
		expect(phase).to_equal(1000u); // 100 * 10
	});

	it("keeps a sample-and-hold value until the next period", _ {
		seedRng();
		lfo_wave::SampleHold sh;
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
