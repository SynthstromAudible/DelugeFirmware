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

// Classic's envelope, LFO and synced-LFO arithmetic held to the legacy reference (reference_classic_modulation.h),
// value for value over seeded sequences. The live code is reached only through the `live` adapter below. The inputs
// avoid the named fixes' cases, each of which has its own spec, except L5: a hold with nothing to hold, which the
// envelope runs classify instead (a run may part from the reference only at such a block).

#include "plugin/types/sync.h"
#include "reference_classic_modulation.h"
#include <cstdint>
#include <cstdio>

#include "support/spec_main.h"
#include <cppspec.hpp>

import std.compat;
import deluge.dsp.core;
import deluge.dsp.fixed.envelope;
import deluge.dsp.fixed.noise;
import deluge.instruments.classic.types;
import deluge.instruments.classic.state;
import deluge.instruments.classic.audio.modulation;

namespace {
namespace ref = deluge::dsp::test::ref_modulation;
using deluge::dsp::Q;
using deluge::dsp::UQ;
using deluge::instruments::classic::state::EnvelopeMode;
using deluge::instruments::classic::state::EnvelopeState;
using deluge::instruments::classic::state::LfoState;
using deluge::instruments::classic::types::LFOType;

/// The live code's calls, in the reference's terms: each later change of the live API changes these bodies only.
namespace live {
using deluge::dsp::fixed::StageChange;
using deluge::instruments::classic::audio::modulation::AttackStart;
using deluge::instruments::classic::audio::modulation::EnvelopeOutput;
using deluge::instruments::classic::audio::modulation::EnvelopeStage;
using deluge::instruments::classic::audio::modulation::HasSustain;
using deluge::instruments::classic::audio::modulation::Lfo;
using deluge::instruments::classic::audio::modulation::ReleaseFrom;
/// The envelope and the stage change its events and blocks reported since the last take.
struct Env {
	deluge::instruments::classic::audio::modulation::Envelope envelope;
	bool changed = false;
	Q<31> keep(EnvelopeOutput out) {
		note(out.change);
		return out.level;
	}
	void note(StageChange change) { changed = changed || change == StageChange::Yes; }
};
inline UQ<23> rate_of(uint32_t word) {
	return UQ<23>::from_raw(word);
}
inline Q<31> env_start(Env& e, bool skip, Q<31> sustain, EnvelopeState shape) {
	return e.keep(e.envelope.start(
	    {.attack = skip ? AttackStart::SkipToDecay : AttackStart::Attack, .sustain = sustain, .shape = shape}));
}
inline Q<31> env_render(Env& e, uint32_t n, uint32_t a, uint32_t d, Q<31> s, uint32_t r, EnvelopeState shape, Q<31> f) {
	return e.keep(e.envelope.render(n, {.attack = rate_of(a),
	                                    .decay = rate_of(d),
	                                    .release = rate_of(r),
	                                    .sustain = s,
	                                    .shape = shape,
	                                    .follow_input = f}));
}
inline Q<31> env_clip(Env& e, uint32_t n, uint32_t a, uint32_t d, Q<31> s, uint32_t r) {
	return e.keep(
	    e.envelope.render_clip(n, {.attack = rate_of(a), .decay = rate_of(d), .release = rate_of(r), .sustain = s}));
}
inline void env_key_up(Env& e, bool has_sustain) {
	e.note(e.envelope.key_up(has_sustain ? HasSustain::Yes : HasSustain::No));
}
/// A release at any fast rate: the envelope's own releases set 65536, so the rate is written after.
inline void env_release(Env& e, uint32_t rate) {
	e.note(e.envelope.release());
	e.envelope.fast_rate = rate_of(rate);
}
inline void env_release_from_full_if_unstarted(Env& e) {
	e.note(e.envelope.release(ReleaseFrom::FullIfUnstarted));
}
inline void env_fast(Env& e, uint32_t rate) {
	e.note(e.envelope.fast_release(rate_of(rate)));
}
inline void env_stop(Env& e) {
	e.note(e.envelope.stop());
}
inline void env_resume(Env& e, Q<31> level) {
	e.envelope.resume_attack(level);
}
inline bool env_take_change(Env& e) {
	return std::exchange(e.changed, false);
}
inline bool env_at_attack_start(const Env& e) {
	return e.envelope.stage() == EnvelopeStage::Attack && e.envelope.run.position.position == 0;
}
inline uint8_t env_stage(const Env& e) {
	return std::to_underlying(e.envelope.stage());
}
inline Q<31> env_level(const Env& e) {
	return e.envelope.run.level;
}
inline uint32_t env_fast_rate(const Env& e) {
	return e.envelope.fast_rate.raw();
}
inline Q<31> lfo_note_on(Lfo& l, LFOType shape, deluge::dsp::fixed::Cong& noise) {
	return l.note_on(shape, noise);
}
inline void lfo_resync(Lfo& l, LFOType shape, bool reset, uint32_t offset) {
	using deluge::instruments::classic::types::LfoResync;
	l.resync(shape, reset ? LfoResync::ResetState : LfoResync::KeepState, UQ<32>::from_raw(offset));
}
inline Q<31> lfo_render(Lfo& l, uint32_t n, LFOType shape, uint32_t inc, deluge::dsp::fixed::Cong& noise) {
	return l.render({.samples = n, .shape = shape, .increment = UQ<32>::from_raw(inc)}, noise);
}
inline void lfo_skip(Lfo& l, uint32_t n, uint32_t inc) {
	l.skip(n, UQ<32>::from_raw(inc));
}
inline uint32_t lfo_phase(const Lfo& l) {
	return l.phase.raw();
}
inline uint32_t sync_increment(deluge::plugin::SyncLevel level, deluge::plugin::SyncType type, uint32_t inverse) {
	return deluge::instruments::classic::audio::modulation::synced_increment({.sync_type = type, .sync_level = level},
	                                                                         UQ<32>::from_raw(inverse))
	    .raw();
}
inline uint32_t sync_period(deluge::plugin::SyncLevel level, deluge::plugin::SyncType type) {
	return deluge::instruments::classic::audio::modulation::synced_period_ticks(
	    {.sync_type = type, .sync_level = level});
}
inline uint32_t sync_offset(deluge::plugin::SyncLevel level, deluge::plugin::SyncType type, int64_t last,
                            uint32_t since, uint32_t per_tick) {
	return deluge::instruments::classic::audio::modulation::resync_offset(
	           {.sync_type = type, .sync_level = level},
	           {.last_tick = last, .frames_since_tick = since, .frames_per_tick = per_tick})
	    .raw();
}
} // namespace live

/// A seeded word stream for the inputs.
struct Inputs {
	uint64_t x;
	uint32_t next() {
		x ^= x << 13;
		x ^= x >> 7;
		x ^= x << 17;
		return static_cast<uint32_t>(x >> 11);
	}
	uint32_t below(uint32_t n) { return next() % n; }
	bool one_in(uint32_t n) { return below(n) == 0; }
	/// Position steps a sample: none, a stage of hours, the stage's length and either side, past it, the word's top.
	uint32_t rate() {
		switch (below(12)) {
		case 0:
			return 0;
		case 1:
			return 1 + below(8);
		case 2:
			return 1U << 23;
		case 3:
			return (1U << 23) - 1 - below(4);
		case 4:
			return 1U << (24 + below(8));
		case 5:
			return 0xFFFF'FFFFU - below(3);
		case 6:
			return 65536;
		case 7:
			return below(1U << 23);
		default:
			return 1 + below(1U << (8 + below(14)));
		}
	}
	Q<31> level() {
		switch (below(8)) {
		case 0:
			return Q<31>{};
		case 1:
			return Q<31>::max();
		case 2:
			return Q<31>::from_raw(static_cast<int32_t>(below(64)));
		case 3:
			return Q<31>::from_raw(0x7FFF'FFFF - static_cast<int32_t>(below(64)));
		default:
			return Q<31>::from_raw(static_cast<int32_t>(next() >> 1));
		}
	}
	uint32_t block() { return one_in(3) ? 1 + below(128) : 128; }
};

/// What the envelope runs reached, so a run that covers nothing fails.
struct Tally {
	uint64_t runs = 0, blocks = 0, diverged = 0, l5 = 0, other = 0;
	std::array<std::array<uint64_t, 7>, 5> visits{}; ///< [mode, or 4 for the clip][stage]
	uint64_t waiting_key_ups = 0, resumes = 0, mode_switches = 0, ends_in_block = 0;
};

/// One seeded run of 600 operations on both envelopes. Returns at the first difference, counted as L5's when the
/// reference ended a hold with nothing to hold in that block (its output equal) and the live one holds on or
/// releases a waiting key-up.
void envelope_run(uint64_t seed, bool clip, Tally& t) {
	Inputs in{(seed * 0x9E37'79B9'7F4A'7C15ULL) + 1};
	ref::Envelope reference;
	live::Env env;
	uint32_t attack = 65536;
	uint32_t decay = 65536;
	uint32_t release = 65536;
	Q<31> sustain = deluge::dsp::q<31>(0.5);
	Q<31> follow{};
	EnvelopeState shape{};
	++t.runs;
	for (int op = 0; op < 600; ++op) {
		const uint32_t what = in.below(100);
		Q<31> want{};
		Q<31> got{};
		bool l5_block = false;
		if (what < 70) {
			attack = in.one_in(4) ? in.rate() : attack;
			decay = in.one_in(4) ? in.rate() : decay;
			release = in.one_in(4) ? in.rate() : release;
			sustain = in.one_in(3) ? in.level() : sustain;
			follow = in.one_in(3) ? Q<31>::from_raw(static_cast<int32_t>(in.next())) : follow;
			if (!clip && in.one_in(40)) {
				shape.mode = static_cast<EnvelopeMode>(in.below(4));
				++t.mode_switches;
			}
			if (!clip && in.one_in(30)) {
				shape.curve = static_cast<int8_t>(static_cast<int32_t>(in.below(101)) - 50);
			}
			const uint32_t n = in.block();
			const auto before = reference.stage();
			if (clip) {
				want = reference.render_audio_clip(n, attack, decay, sustain, release);
				got = live::env_clip(env, n, attack, decay, sustain, release);
			}
			else {
				want = reference.render(n, attack, decay, sustain, release, shape, follow);
				got = live::env_render(env, n, attack, decay, sustain, release, shape, follow);
			}
			const auto after = reference.stage();
			l5_block = before != ref::Envelope::Stage::Off && after == ref::Envelope::Stage::Off
			           && (sustain == Q<31>{} || (!clip && shape.mode == EnvelopeMode::Ahd))
			           && (live::env_stage(env) == std::to_underlying(ref::Envelope::Stage::Sustain)
			               || live::env_stage(env) == std::to_underlying(ref::Envelope::Stage::Release))
			           && got == want;
			if (before != after && before < ref::Envelope::Stage::Sustain && after != ref::Envelope::Stage::Sustain) {
				++t.ends_in_block;
			}
			++t.blocks;
			t.visits[clip ? 4 : std::to_underlying(shape.mode)][std::to_underlying(after)]++;
		}
		else if (what < 80) {
			const bool skip = in.one_in(3);
			const Q<31> initial = in.level();
			if (!clip && in.one_in(4)) {
				shape.mode = static_cast<EnvelopeMode>(in.below(4));
			}
			const EnvelopeState start_shape = clip ? EnvelopeState{} : shape;
			want = reference.note_on(skip, initial, start_shape);
			got = live::env_start(env, skip, initial, start_shape);
			if (in.one_in(3)) {
				const Q<31> level = in.level();
				reference.resume_attack(level);
				live::env_resume(env, level);
				++t.resumes;
			}
		}
		else if (what < 88) {
			const bool has_sustain = in.one_in(2);
			if (!has_sustain && reference.stage() < ref::Envelope::Stage::Release) {
				++t.waiting_key_ups;
			}
			reference.note_off(has_sustain);
			live::env_key_up(env, has_sustain);
		}
		else if (what < 95) {
			const bool fast = in.one_in(2);
			const uint32_t rate = in.one_in(2) ? ref::kSoftCullIncrement : in.rate();
			reference.unconditional_release(fast ? ref::Envelope::Stage::FastRelease : ref::Envelope::Stage::Release,
			                                rate);
			if (fast) {
				live::env_fast(env, rate);
			}
			else {
				live::env_release(env, rate);
			}
		}
		else if (what < 97) {
			reference.unconditional_off();
			live::env_stop(env);
		}
		else {
			want = Q<31>::from_raw(static_cast<int32_t>(reference.take_stage_changed()));
			got = Q<31>::from_raw(static_cast<int32_t>(live::env_take_change(env)));
		}
		const bool same = got == want && live::env_stage(env) == std::to_underlying(reference.stage())
		                  && live::env_level(env) == reference.output_level()
		                  && live::env_fast_rate(env) == reference.fast_release_rate()
		                  && live::env_at_attack_start(env) == reference.is_at_attack_start();
		if (!same) {
			++t.diverged;
			if (l5_block) {
				++t.l5;
			}
			else {
				++t.other;
				if (t.other <= 5) {
					std::printf("seed %llu clip %d op %d what %u: out %d/%d stage %u/%u level %d/%d fast %u/%u\n",
					            static_cast<unsigned long long>(seed), clip ? 1 : 0, op, what, want.raw(), got.raw(),
					            std::to_underlying(reference.stage()), live::env_stage(env),
					            reference.output_level().raw(), live::env_level(env).raw(),
					            reference.fast_release_rate(), live::env_fast_rate(env));
				}
			}
			return;
		}
	}
}

#if defined(DSP_SPEC_ON_QEMU)
constexpr uint64_t kEnvelopeRuns = 2000; // qemu runs a tenth: the host tree runs them all
#else
constexpr uint64_t kEnvelopeRuns = 20000;
#endif

} // namespace

// clang-format off
describe classic_modulation_reference_spec_body("classic modulation against its legacy reference", ${
	it("runs every envelope mode, the clip, retriggers, releases and mode changes as the legacy envelope", _ {
		Tally t;
		for (uint64_t seed = 1; seed <= kEnvelopeRuns; ++seed) {
			envelope_run(seed, (seed % 5) == 0, t);
		}
		std::printf("envelope: runs %llu blocks %llu diverged %llu (L5 %llu, other %llu); waiting key-ups %llu "
		            "resumes %llu mode switches %llu stage ends in a block %llu\n",
		            static_cast<unsigned long long>(t.runs), static_cast<unsigned long long>(t.blocks),
		            static_cast<unsigned long long>(t.diverged), static_cast<unsigned long long>(t.l5),
		            static_cast<unsigned long long>(t.other), static_cast<unsigned long long>(t.waiting_key_ups),
		            static_cast<unsigned long long>(t.resumes), static_cast<unsigned long long>(t.mode_switches),
		            static_cast<unsigned long long>(t.ends_in_block));
		expect(t.other).to_equal(0ULL);
		// Each mode and the clip reaches its stages: ADSR, AHD and the clip their attack, decay, release, fast
		// release and rest; AHD its hold; ADSR and the clip their sustain; AR and MPE their follow and releases
		for (std::size_t m = 0; m < t.visits.size(); ++m) {
			for (std::size_t s : {std::size_t{4}, std::size_t{5}, std::size_t{6}}) {
				expect(t.visits[m][s]).to_be_greater_than(0ULL);
			}
		}
		expect(t.visits[1][1]).to_be_greater_than(0ULL);
		expect(t.visits[2][3]).to_be_greater_than(0ULL);
		expect(t.visits[3][3]).to_be_greater_than(0ULL);
		expect(t.waiting_key_ups * t.resumes * t.mode_switches * t.ends_in_block).to_be_greater_than(0ULL);
	});

	it("releases from full scale an attack that has not moved, then stops, as the legacy seeding did", _ {
		ref::Envelope reference;
		live::Env env;
		(void)reference.note_on(false, Q<31>{}, {});
		(void)live::env_start(env, false, Q<31>{}, {});
		if (reference.is_at_attack_start()) {
			reference.set_output_level(Q<31>::max());
		}
		reference.unconditional_release();
		live::env_release_from_full_if_unstarted(env);
		expect(live::env_level(env).raw()).to_equal(reference.output_level().raw());
		expect(live::env_render(env, 128, 0, 0, Q<31>{}, 4096, {}, {}).raw())
		    .to_equal(reference.render(128, 0, 0, Q<31>{}, 4096, {}, {}).raw());
		reference.unconditional_off();
		live::env_stop(env);
		expect(live::env_render(env, 128, 0, 0, Q<31>{}, 4096, {}, {}).raw())
		    .to_equal(reference.render(128, 0, 0, Q<31>{}, 4096, {}, {}).raw());
		expect(live::env_stage(env)).to_equal(std::to_underlying(reference.stage()));
	});

	it("renders every LFO wave, local and global, as the legacy LFO, with its noise draws in the same order", _ {
		Inputs in{0x2545F491ULL};
		for (int run = 0; run < 3000; ++run) {
			deluge::dsp::fixed::Cong live_noise{0x1234567U + static_cast<uint32_t>(run)};
			deluge::dsp::fixed::Cong ref_noise = live_noise;
			live::Lfo lfo;
			ref::LFO reference;
			LfoState config{.shape = static_cast<LFOType>(in.below(7))};
			const bool local = in.one_in(2);
			if (local) {
				// A note-on's S&H or walk draws again in its first block (L6, its own spec): local runs start on the
				// other waves, and reach the random ones by a shape change, which re-seats them as before
				while (config.shape == LFOType::SampleAndHold || config.shape == LFOType::RandomWalk) {
					config.shape = static_cast<LFOType>(in.below(7));
				}
				reference.set_local_initial_phase(config);
				expect(live::lfo_note_on(lfo, config.shape, live_noise).raw())
				    .to_equal(reference.render(0, config, UQ<32>{}, ref_noise).raw());
			}
			else {
				const bool reset = in.one_in(2);
				reference.set_global_initial_phase(config, reset);
				live::lfo_resync(lfo, config.shape, reset, 0);
			}
			UQ<32> increment = UQ<32>::from_raw(in.next() >> in.below(32));
			for (int block = 0; block < 300; ++block) {
				const uint32_t n = in.block();
				if (in.one_in(100)) {
					config.shape = static_cast<LFOType>(in.below(7)); // a shape change re-seats
				}
				const uint32_t wave_increment = config.shape == LFOType::Warbler ? increment.raw() << 1 : increment.raw();
				// L1: no block lands exactly on a period end
				if (live::lfo_phase(lfo) + (wave_increment * n) == 0) {
					increment = UQ<32>::from_raw(increment.raw() + 1);
				}
				if (in.one_in(150)) {
					const uint32_t skipped = in.below(1U << 16);
					reference.tick(static_cast<int32_t>(skipped), increment);
					live::lfo_skip(lfo, skipped, increment.raw());
				}
				// L2: no walk is re-synced onto phase 0
				if (!local && in.one_in(120) && config.shape != LFOType::RandomWalk) {
					const uint32_t offset = in.next();
					reference.set_global_initial_phase(config);
					reference.advance_phase(UQ<32>::from_raw(offset));
					live::lfo_resync(lfo, config.shape, false, offset);
				}
				expect(live::lfo_render(lfo, n, config.shape, increment.raw(), live_noise).raw())
				    .to_equal(reference.render(static_cast<int32_t>(n), config, increment, ref_noise).raw());
				expect(live::lfo_phase(lfo)).to_equal(reference.phase().raw());
			}
			expect(live_noise.next()).to_equal(ref_noise.next()); // the same number of draws
		}
	});

	it("steps, counts and resyncs a synced LFO as the legacy arithmetic", _ {
		Inputs in{0x51ED270BULL};
		for (int level = 1; level <= deluge::plugin::kMaxSyncLevel; ++level) {
			for (auto type : {deluge::plugin::SyncType::Even, deluge::plugin::SyncType::Triplet,
			                  deluge::plugin::SyncType::Dotted}) {
				const auto sync = static_cast<deluge::plugin::SyncLevel>(level);
				for (int i = 0; i < 400; ++i) {
					const uint32_t inverse = in.next() / 3;
					expect(live::sync_increment(sync, type, inverse))
					    .to_equal(ref::synced_phase_increment(inverse, sync, type));
					const auto last = static_cast<int64_t>(in.one_in(2) ? in.below(1U << 20)
					                                                    : (uint64_t{in.next()} << in.below(20)));
					const uint32_t per_tick = 1 + in.below(4000);
					const uint32_t since = in.below(per_tick); // under a tick: L4 is at or past one
					const auto want = ref::resync_phase(sync, type, last, since, per_tick);
					expect(live::sync_offset(sync, type, last, since, per_tick)).to_equal(want ? want->raw() : 0U);
				}
				expect(live::sync_period(sync, type)).to_equal(ref::synced_period_ticks(sync, type));
			}
		}
	});
});
// clang-format on

DELUGE_SPEC(classic_modulation_reference_spec, classic_modulation_reference_spec_body)
