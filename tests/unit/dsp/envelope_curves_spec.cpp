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

// Envelope against main's curves sampled at their exact times: each mode, each curve, a rate modulated every
// block, a retrigger mid-release, the fast release and a held level of 0. Within 2^-16 of full scale, every block.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>

#include "support/matchers/value_matchers.h"
#include "support/spec_main.h"
#include <cppspec.hpp>
import std.compat;
import deluge.dsp.core;
import deluge.instruments.classic.audio.modulation;
import deluge.instruments.classic.state;

using deluge::dsp::Q;
using deluge::dsp::UQ;
using deluge::instruments::classic::audio::modulation::AttackStart;
using deluge::instruments::classic::audio::modulation::Envelope;
using deluge::instruments::classic::audio::modulation::HasSustain;
using deluge::instruments::classic::audio::modulation::kSoftCullRate;
using deluge::instruments::classic::state::EnvelopeFollow;
using deluge::instruments::classic::state::EnvelopeMode;
using deluge::instruments::classic::state::EnvelopeState;
using Stage = deluge::instruments::classic::audio::modulation::EnvelopeStage;

namespace {

constexpr uint32_t kBlock = 32;
constexpr double kStageEnd = 8388608.0;
constexpr double kTolerance = 0x1p-16;

[[nodiscard]] constexpr uint32_t rate_for(uint32_t samples) {
	return 8388608U / samples;
}
[[nodiscard]] double length(uint32_t rate) {
	return kStageEnd / rate;
}
/// main's falling curve in double.
[[nodiscard]] double falling(double k, double x) {
	x = std::clamp(x, 0.0, 1.0);
	return k == 0.0 ? 1.0 - x : (std::exp2(-k * x) - std::exp2(-k)) / (1.0 - std::exp2(-k));
}
/// An output word's level: the centred word back to 0..1.
[[nodiscard]] double level_of(Q<31> word) {
	return ((static_cast<double>(word.raw()) / 2147483648.0) + 1.0) / 2.0;
}
[[nodiscard]] Q<31> word_of(double level) {
	return Q<31>::from_raw(static_cast<int32_t>(std::min(level * 2147483648.0, 2147483647.0)));
}
[[nodiscard]] EnvelopeState state(EnvelopeMode mode, int32_t curve, EnvelopeFollow follow = EnvelopeFollow::Z) {
	return {.mode = mode, .follow = follow, .curve = EnvelopeState::clamped_curve(curve)};
}

/// The envelope's events and blocks in this spec's words.
void note_on(Envelope& env, bool skip, Q<31> sustain, EnvelopeState shape) {
	std::ignore = env.start(
	    {.attack = skip ? AttackStart::SkipToDecay : AttackStart::Attack, .sustain = sustain, .shape = shape});
}
void note_off(Envelope& env, bool has_sustain) {
	std::ignore = env.key_up(has_sustain ? HasSustain::Yes : HasSustain::No);
}
void fast_release(Envelope& env, uint32_t rate) {
	std::ignore = env.fast_release(UQ<23>::from_raw(rate));
}
Q<31> render(Envelope& env, uint32_t n, uint32_t attack, uint32_t decay, Q<31> sustain, uint32_t release,
             EnvelopeState shape, Q<31> follow) {
	return env
	    .render(n, {.attack = UQ<23>::from_raw(attack),
	                .decay = UQ<23>::from_raw(decay),
	                .release = UQ<23>::from_raw(release),
	                .sustain = sustain,
	                .shape = shape,
	                .follow_input = follow})
	    .level;
}

constexpr uint32_t kAttack = rate_for(600);
constexpr uint32_t kDecay = rate_for(900);
constexpr uint32_t kRelease = rate_for(1200);

} // namespace

// clang-format off
describe envelope_curves_spec_body("Envelope", ${
	it("runs ADSR along main's curves at every curve control", _ {
		for (int32_t curve : {-50, -20, 0, 1, 16, 32, 50}) {
			const EnvelopeState s = state(EnvelopeMode::Adsr, curve);
			const double ka = curve * 0.125, kd = curve * 0.25;
			const double la = length(kAttack), ld = length(kDecay), lr = length(kRelease);
			const double sustain = 0.5;
			Envelope env;
			note_on(env, false, word_of(sustain), s);
			double at_off = 0.0;
			for (uint32_t b = 0; b < 128; ++b) {
				const double t = static_cast<double>((b + 1) * kBlock);
				if (b == 80) {
					note_off(env, true);
				}
				const double y = level_of(render(env, kBlock, kAttack, kDecay, word_of(sustain), kRelease, s, Q<31>{}));
				double expected = 0.0;
				if (b < 80) {
					expected = t < la ? 1.0 - falling(ka, t / la)
					           : t < la + ld ? sustain + ((1.0 - sustain) * falling(kd, (t - la) / ld))
					                         : sustain;
					at_off = expected;
				}
				else {
					const double tr = t - (80.0 * kBlock);
					expected = tr < lr ? at_off * falling(kd, tr / lr) : 0.0;
				}
				expect(y).to_be_within(kTolerance).of(expected);
			}
			expect(env.stage()).to_equal(Stage::Off);
		}
	});

	it("runs AHD's hold and decay from its decay and release params, ignoring the note-off", _ {
		const EnvelopeState s = state(EnvelopeMode::Ahd, 32);
		const uint32_t hold_param = rate_for(4000); // the hold is an eighth: 500 samples
		const double la = length(kAttack), lh = length(hold_param * 8), ld = length(kRelease);
		Envelope env;
		note_on(env, false, word_of(0.5), s);
		bool held = false;
		for (uint32_t b = 0; b < 128; ++b) {
			const double t = static_cast<double>((b + 1) * kBlock);
			if (b == 10) {
				note_off(env, true);
			}
			const double y = level_of(render(env, kBlock, kAttack, hold_param, word_of(0.5), kRelease, s, Q<31>{}));
			const double expected = t < la ? 1.0 - falling(4.0, t / la)
			                        : t < la + lh ? 1.0
			                        : t < la + lh + ld ? falling(8.0, (t - la - lh) / ld)
			                                           : 0.0;
			expect(y).to_be_within(kTolerance).of(expected);
			held = held || env.stage() == Stage::Hold;
		}
		expect(held).to_equal(true);
		expect(env.stage()).to_equal(Stage::Off);
	});

	it("slews AR to its level both ways at the attack and release rates", _ {
		for (int32_t curve : {0, 32}) {
			const EnvelopeState s = state(EnvelopeMode::Ar, curve);
			const double k = curve * 0.25;
			Envelope env;
			note_on(env, false, word_of(0.7), s);
			double model = 0.0;
			for (uint32_t b = 0; b < 100; ++b) {
				const double target = b < 50 ? 0.7 : 0.2;
				const uint32_t rate = target > model ? kAttack : kRelease;
				const double distance = static_cast<double>(rate) * kBlock / kStageEnd;
				model = k > 0.0 ? target + ((model - target) * std::exp2(-k * distance))
				                : model + std::clamp(target - model, -distance, distance);
				const double y = level_of(render(env, kBlock, kAttack, kDecay, word_of(target), kRelease, s, Q<31>{}));
				expect(y).to_be_within(kTolerance).of(model);
				expect(env.stage()).to_equal(Stage::Sustain);
			}
		}
	});

	it("raises MPE's target by its follow input", _ {
		const EnvelopeState s = state(EnvelopeMode::Mpe, 32, EnvelopeFollow::Y);
		Envelope env;
		note_on(env, false, word_of(0.25), s);
		double model = 0.0;
		for (uint32_t b = 0; b < 100; ++b) {
			const double input = b / 99.0;
			const double target = std::clamp(0.25 + (0.75 * input), 0.0, 1.0);
			const uint32_t rate = target > model ? kAttack : kRelease;
			model = target + ((model - target) * std::exp2(-8.0 * rate * kBlock / kStageEnd));
			const double y = level_of(render(env, kBlock, kAttack, kDecay, word_of(0.25), kRelease, s, word_of(input)));
			expect(y).to_be_within(kTolerance).of(model);
		}
	});

	it("carries a decay on from where it is when its rate changes every block", _ {
		const EnvelopeState s = state(EnvelopeMode::Adsr, 32);
		Envelope env;
		note_on(env, true, word_of(0.3), s); // straight to decay at full level
		double x = 0.0;
		for (uint32_t b = 0; b < 60; ++b) {
			const uint32_t decay = (b % 2) == 0 ? rate_for(300) : rate_for(5000);
			x += static_cast<double>(decay) * kBlock / kStageEnd;
			const double expected = x < 1.0 ? 0.3 + (0.7 * falling(8.0, x)) : 0.3;
			const double y = level_of(render(env, kBlock, kAttack, decay, word_of(0.3), kRelease, s, Q<31>{}));
			expect(y).to_be_within(kTolerance).of(expected);
		}
	});

	it("resumes from the level it had when retriggered as it falls, in every mode", _ {
		for (EnvelopeMode mode : {EnvelopeMode::Adsr, EnvelopeMode::Ahd, EnvelopeMode::Ar, EnvelopeMode::Mpe}) {
			const EnvelopeState s = state(mode, 32);
			Envelope env;
			note_on(env, false, word_of(0.6), s);
			double before = 0.0;
			for (uint32_t b = 0; b < 46; ++b) { // an AHD in its decay, the others in their release
				if (b == 40) {
					note_off(env, true);
				}
				before = level_of(render(env, kBlock, kAttack, kDecay, word_of(0.6), kRelease, s, Q<31>{}));
			}
			to_be_at_most(expect(before), 0.59);
			to_be_at_least(expect(before), 0.01);
			const Q<31> old = env.run.level;
			note_on(env, false, word_of(0.6), s);
			env.resume_attack(old);
			const double after = level_of(render(env, kBlock, kAttack, kDecay, word_of(0.6), kRelease, s, Q<31>{}));
			const double moved = kBlock / length(kAttack);
			double expected = 0.6 + ((before - 0.6) * std::exp2(-8.0 * moved)); // AR and MPE: the slew, from there
			if (mode == EnvelopeMode::Adsr || mode == EnvelopeMode::Ahd) {     // the attack, from where it reaches there
				const double x = -std::log2(((1.0 - before) * (1.0 - std::exp2(-4.0))) + std::exp2(-4.0)) / 4.0;
				expected = 1.0 - falling(4.0, x + moved);
			}
			expect(after).to_be_within(kTolerance).of(expected);
		}
	});

	it("fast-releases along a raised cosine at twice the release rate or the rate given", _ {
		const EnvelopeState s = state(EnvelopeMode::Adsr, 32);
		Envelope env;
		note_on(env, false, word_of(0.5), s);
		double l0 = 0.0;
		for (uint32_t b = 0; b < 100; ++b) {
			l0 = level_of(render(env, kBlock, kAttack, kDecay, word_of(0.5), kRelease, s, Q<31>{}));
		}
		fast_release(env, kSoftCullRate.raw());
		const double lf = length(std::max(kSoftCullRate.raw(), 2 * kRelease));
		for (uint32_t b = 0; b < 8; ++b) {
			const double t = static_cast<double>((b + 1) * kBlock);
			const double expected = t < lf ? l0 * (0.5 + (0.5 * std::cos(std::numbers::pi * t / lf))) : 0.0;
			const double y = level_of(render(env, kBlock, kAttack, kDecay, word_of(0.5), kRelease, s, Q<31>{}));
			expect(y).to_be_within(kTolerance).of(expected);
		}
		expect(env.stage()).to_equal(Stage::Off);
	});

	it("fast-releases at twice the release rate where that is the faster, at any release rate", _ {
		const EnvelopeState s = state(EnvelopeMode::Adsr, 32);
		Envelope env;
		note_on(env, true, word_of(0.5), s);
		const double l0 = level_of(render(env, 1, kAttack, 8388608U, word_of(0.5), kRelease, s, Q<31>{}));
		fast_release(env, kSoftCullRate.raw());
		constexpr uint32_t kFaster = 100000; // twice it is 42 samples; the rate given is 128
		const double lf = length(2 * kFaster);
		for (uint32_t i = 1; i <= 5; ++i) {
			const double t = 8.0 * i;
			const double y = level_of(render(env, 8, kAttack, kDecay, word_of(0.5), kFaster, s, Q<31>{}));
			// The sine table's interpolation errs by up to 2^-15.6 of full scale at these phases
			expect(y).to_be_within(0x1p-15).of(t < lf ? l0 * (0.5 + (0.5 * std::cos(std::numbers::pi * t / lf))) : 0.0);
		}
		Envelope extreme;
		note_on(extreme, true, word_of(0.5), s);
		(void)render(extreme, 1, kAttack, 8388608U, word_of(0.5), kRelease, s, Q<31>{});
		fast_release(extreme, kSoftCullRate.raw());
		(void)render(extreme, 1, kAttack, kDecay, word_of(0.5), 0x80000000U, s, Q<31>{});
		expect(extreme.stage()).to_equal(Stage::Off);
	});

	it("is small: a voice holds four, and their bytes are the fast RAM a voice costs", _ {
		to_be_at_most(expect(sizeof(Envelope)), size_t{40});
	});

	it("slews a minute as it slews a second, at any block size", _ {
		for (const double seconds : {10.0, 60.0}) {
			for (const int32_t curve : {1, 4}) { // k = 0.25 and 1
				for (const uint32_t n : {1U, 32U, 128U}) {
					const EnvelopeState s = state(EnvelopeMode::Ar, curve);
					const uint32_t rate = rate_for(static_cast<uint32_t>(seconds * 44100.0));
					Envelope env;
					note_on(env, false, word_of(0.75), s);
					const auto blocks = static_cast<uint32_t>(seconds * 44100.0) / n;
					double worst = 0.0;
					for (uint32_t b = 0; b < blocks; ++b) {
						const double y = level_of(render(env, n, rate, kDecay, word_of(0.75), kRelease, s, Q<31>{}));
						if (b % (blocks / 16) == 0 || b + 1 == blocks) {
							const double octaves = curve * 0.25 * rate * (static_cast<double>(b + 1) * n) / kStageEnd;
							worst = std::max(worst, std::abs(y - (0.75 * (1.0 - std::exp2(-octaves)))));
						}
					}
					to_be_at_most(expect(worst), 0x1p-13);
				}
			}
		}
	});

	it("slews down a minute as it slews up", _ {
		for (const int32_t curve : {1, 4}) {
			for (const uint32_t n : {1U, 32U, 128U}) {
				const EnvelopeState s = state(EnvelopeMode::Ar, curve);
				const uint32_t rate = rate_for(60 * 44100);
				Envelope env;
				note_on(env, false, word_of(0.75), s);
				(void)render(env, 128, 0x7FFFFFFFU, kDecay, word_of(0.75), rate, s, Q<31>{}); // at its level at once
				double worst = 0.0;
				const auto blocks = 60U * 44100U / n;
				for (uint32_t b = 0; b < blocks; ++b) {
					const double y = level_of(render(env, n, kAttack, kDecay, word_of(0.25), rate, s, Q<31>{}));
					if (b % (blocks / 16) == 0 || b + 1 == blocks) {
						const double octaves = curve * 0.25 * rate * (static_cast<double>(b + 1) * n) / kStageEnd;
						worst = std::max(worst, std::abs(y - (0.25 + (0.5 * std::exp2(-octaves)))));
					}
				}
				to_be_at_most(expect(worst), 0x1p-13);
			}
		}
	});

	it("arrives at a sustain a few words away, at any block size", _ {
		const EnvelopeState s = state(EnvelopeMode::Adsr, 32);
		for (const uint32_t n : {1U, 32U, 128U}) {
			for (const int32_t words : {-9, -1, 1, 9}) {
				Envelope env;
				note_on(env, true, word_of(0.5), s);
				(void)render(env, n, kAttack, 1U << 23, word_of(0.5), kRelease, s, Q<31>{}); // the decay ends: sustain
				const Q<31> target = Q<31>::from_raw(word_of(0.5).raw() + words);
				for (int32_t b = 0; b < 600; ++b) {
					(void)render(env, n, kAttack, kDecay, target, kRelease, s, Q<31>{});
				}
				expect(env.run.level).to_equal(target);
			}
		}
	});

	it("resumes an attack from the level it had, whatever the curve and mode", _ {
		for (EnvelopeMode mode : {EnvelopeMode::Adsr, EnvelopeMode::Ahd, EnvelopeMode::Ar, EnvelopeMode::Mpe}) {
			for (int32_t curve = -50; curve <= 50; ++curve) {
				const EnvelopeState s = state(mode, curve);
				for (const double level : {0.01, 0.37, 0.9}) {
					Envelope env;
					note_on(env, false, word_of(0.5), s);
					env.resume_attack(word_of(level));
					// A rate so slow that the block barely moves it: no jump from the level it had
					const double y = level_of(render(env, 1, 1, kDecay, word_of(0.5), 1, s, Q<31>{}));
					expect(y).to_be_within(0x1p-16).of(level);
				}
			}
		}
	});

	it("ends a note whose mode changes while it sounds, whichever way and whenever its key goes up", _ {
		constexpr EnvelopeMode kModes[] = {EnvelopeMode::Adsr, EnvelopeMode::Ahd, EnvelopeMode::Ar, EnvelopeMode::Mpe};
		for (const EnvelopeMode from : kModes) {
			for (const EnvelopeMode to : kModes) {
				for (const uint32_t changed : {4U, 30U, 60U}) {     // in the attack, the decay or hold, the sustain
					for (const uint32_t off : {2U, 20U, 59U, 61U}) { // before the change and after it
						Envelope env;
						note_on(env, false, word_of(0.5), state(from, 32));
						for (uint32_t b = 0; b < 400; ++b) {
							const EnvelopeMode mode = b < changed ? from : to;
							if (b == off) {
								note_off(env, mode != EnvelopeMode::Ahd); // as the sound says of its mode
							}
							(void)render(env, kBlock, kAttack, kDecay, word_of(0.5), kRelease, state(mode, 32), Q<31>{});
						}
						expect(env.stage()).to_equal(Stage::Off);
					}
				}
			}
		}
	});

	it("fades out, then ends, a note that has sustained as it turns AHD, and turns an AHD's hold ADSR", _ {
		for (const EnvelopeMode from : {EnvelopeMode::Adsr, EnvelopeMode::Ar, EnvelopeMode::Mpe}) {
			Envelope env;
			note_on(env, false, word_of(0.5), state(from, 32));
			for (uint32_t b = 0; b < 60; ++b) {
				(void)render(env, kBlock, kAttack, kDecay, word_of(0.5), kRelease, state(from, 32), Q<31>{});
			}
			expect(env.stage()).to_equal(Stage::Sustain);
			const double first =
			    level_of(render(env, kBlock, kAttack, kDecay, word_of(0.5), kRelease, state(EnvelopeMode::Ahd, 32), Q<31>{}));
			expect(env.stage()).not_().to_equal(Stage::Off);
			expect(first).to_be_greater_than(0.25);
			// The sustain's smoothing, 1/512 a sample, fades it: about 350 blocks of 32
			for (uint32_t b = 0; b < 500; ++b) {
				(void)render(env, kBlock, kAttack, kDecay, word_of(0.5), kRelease, state(EnvelopeMode::Ahd, 32), Q<31>{});
			}
			expect(env.stage()).to_equal(Stage::Off);
		}
		Envelope env;
		note_on(env, true, word_of(0.5), state(EnvelopeMode::Ahd, 32));
		(void)render(env, kBlock, kAttack, 1, word_of(0.5), kRelease, state(EnvelopeMode::Ahd, 32), Q<31>{});
		expect(env.stage()).to_equal(Stage::Hold);
		(void)render(env, kBlock, kAttack, 1, word_of(0.5), kRelease, state(EnvelopeMode::Adsr, 32), Q<31>{});
		expect(env.stage()).to_equal(Stage::Decay);
	});

	it("runs an AHD's attack, hold and decay to their exact times within one block", _ {
		// An instant attack, a hold of 4 samples and a decay of 64, in a block of 32 and 128
		const EnvelopeState s = state(EnvelopeMode::Ahd, 32);
		for (const uint32_t n : {32U, 128U}) {
			Envelope env;
			note_on(env, false, word_of(0.5), s);
			const uint32_t hold = rate_for(32); // an eighth of it
			const double y = level_of(render(env, n, 8388608U, hold, word_of(0.5), rate_for(64), s, Q<31>{}));
			const double x = (n - 1.0 - 4.0) / 64.0;
			expect(y).to_be_within(kTolerance).of(x < 1.0 ? falling(8.0, x) : 0.0);
			expect(env.stage()).to_equal(x < 1.0 ? Stage::Decay : Stage::Off);
		}
	});

	it("keeps a held AR note at level 0 alive, and frees it after release", _ {
		const EnvelopeState s = state(EnvelopeMode::Ar, 32);
		Envelope env;
		note_on(env, false, Q<31>{}, s);
		for (uint32_t b = 0; b < 50; ++b) {
			const Q<31> word = render(env, kBlock, kAttack, kDecay, Q<31>{}, kRelease, s, Q<31>{});
			to_be_at_least(expect(word.raw()), Q<31>::min().raw() + 1);
			expect(env.stage()).not_().to_equal(Stage::Off);
		}
		note_off(env, true);
		for (uint32_t b = 0; b < 100; ++b) {
			(void)render(env, kBlock, kAttack, kDecay, Q<31>{}, kRelease, s, Q<31>{});
		}
		expect(env.stage()).to_equal(Stage::Off);
	});
});
// clang-format on

DELUGE_SPEC(envelope_curves_spec, envelope_curves_spec_body)
