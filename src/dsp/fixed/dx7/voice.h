/*
 * Derived from Dexed's dx7note, under its licence:
 *
 * Copyright 2016-2017 Pascal Gauthier.
 * Copyright 2012 Google Inc.
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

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

#pragma once

#include "dsp/fixed/dx7/algorithms.h"
#include "dsp/fixed/dx7/envelope.h"
#include "dsp/fixed/dx7/envelope_params.h"
#include "dsp/fixed/dx7/graph.h"
#include "dsp/fixed/dx7/lfo.h"
#include "dsp/fixed/dx7/lfo_delay.h"
#include "dsp/fixed/dx7/lookup.h"
#include "dsp/fixed/dx7/operator.h"
#include "dsp/fixed/dx7/patch.h"
#include "dsp/fixed/dx7/pitch_envelope.h"
#include "dsp/fixed/dx7/tables.h"
#include "dsp/fixed/dx7/voice_scaling.h"
#include "dsp/fixed/noise/cong.h"

import std.compat;
#include <math.h> // NOLINT(*-deprecated-headers): the unqualified exp is libm's double overload, which the records pin
import deluge.dsp.core;
import deluge.dsp.drivers;

/// @file
/// @brief A DX7 voice: one note of a patch, its envelopes, pitches and LFO delay around the six-operator graph.
namespace deluge::dsp::fixed::dx7 {

/// @brief One note of a DX7 patch.
/// @details A component, not a kernel; its members are defined below the class, not in it, so that the one explicit
/// instantiation in voice.cpp is the copy every caller of `Voice<>` runs. Its verbs are @ref start, @ref
/// release, @ref retune and @ref render_block, each given the patch as it stands (@ref Settings: the patch's bytes,
/// which the owner lends, the note and the engine); the voice keeps only what the note carries between blocks: the
/// graph's operators, the envelopes, the base pitches, the random detunes, the output levels and rate scalings, and the
/// note-on velocity. The patch's own LFO is the owner's: it keys it at note-on when
/// @ref key_sync_lfo says so, and passes its value in each block.
/// @tparam Noise The noise stream note-on draws from (a @ref noise_stream): six detunes (op order), then six phases
/// unless the oscillators are key-synced; a block draws nothing.
template <noise_stream Noise = Cong>
class Voice {
public:
	/// @brief The patch and the note, as they stand when the owner calls.
	struct Settings {
		const PatchBytes* patch = nullptr; ///< The patch's bytes, within sanitise's ranges, lent for the call.
		int32_t midinote = 60;             ///< The note.
		int32_t velocity = 100;            ///< The note-on velocity, 0 to 127.
		int32_t random_detune = 0;         ///< The patch's random-detune amount: scales each op's noise draw (>> 17).
		Engine engine = Engine::MODERN;    ///< The engine the patch renders in.
		const Tables* tables = nullptr;    ///< The engine's tables.
	};

	/// @brief What a block takes from outside the patch.
	struct BlockInputs {
		Q<24> base_pitch{};   ///< The note's pitch in octaves, relative to the oscillators' base.
		Q<24> lfo_value{};    ///< The patch's LFO, 0 to 1.
		int32_t eg_mod = 127; ///< The envelope's amplitude-modulation floor, 0 to 127.
		int32_t amp_mod = 0;  ///< Q24 doublings added to each op's level per unit of its AMS depth >> 16 (0 to 256).
		int32_t vel_mod = 0;  ///< Q24 doublings added to each op's level per step of its velocity sensitivity (0 to 7).
		int32_t rate_mod = 0; ///< qRate units added to each envelope stage's rate as a block enters it.
	};

	/// @brief Note-on: the envelopes start, the base pitches are drawn (six detune draws, op order), the pitch
	/// envelope starts, the operators restart at zero phase (oscillator key sync) or at six drawn phases, and the
	/// LFO delay starts. The feedback history carries over from the voice's last note.
	/// @param noise The noise stream the detunes and phases are drawn from.
	void start(const Settings& s, Noise& noise);

	/// @brief Key-up: every envelope and the pitch envelope release.
	void release(const Settings& s);

	/// @brief The patch changed mid-note: the base pitches (with the note's detune draws), the output levels at the
	/// note-on velocity, and each envelope's retune. The pitch envelope is left as it is.
	void retune(const Settings& s);

	/// @brief One block into @p out, using @p buses (lent by the owner, shared by every voice) for the graph's two
	/// intermediate buses. Carriers add into @p out, so the caller zeroes it first. @p out is 1 to kMaxBlock samples;
	/// in a build given the device's NEON kernel, kMaxBlock samples must be writable from its start, 16-byte aligned
	/// (see Graph::render_block).
	/// @return Whether the voice sounds on: the key is down, or an op's gain is at or above kGainLevelThresh. That
	/// threshold is the modern engine's. A MkI op's gain is an attenuation, so a silent MkI op (attenuation near
	/// kEnvMax) passes it, and a released MkI voice never ends: a known quirk the recorded references pin.
	[[nodiscard]] bool render_block(const Settings& s, dsp::Buffer<Q<24>> out, const BlockInputs& in, Buses& buses);

	/// @brief Whether the patch keys its LFO at note-on (byte 141).
	[[nodiscard]] static bool key_sync_lfo(const Settings& s) { return (*s.patch)[kLfoSync] != 0; }

	/// @brief Op @p op's (in the patch's order, op 6 first) envelope level as the last block left it, 0 to 1 on the
	/// envelope's own doubling scale: a level meter, as the DX7 shows one, not a gain. 1 is the top a stage can
	/// target, an op at output level 99 and level byte 99.
	[[nodiscard]] float op_level(std::size_t op) const {
		const float doublings = to_float(env_[op].state().level);
		return std::clamp(doublings / kTopDoublings, 0.0F, 1.0F);
	}

private:
	static constexpr std::size_t kOpBytes = 21; ///< Each op's bytes.
	/// The top level a stage targets, in doublings: Envelope::stage_target at level byte 99 (127 on the output scale,
	/// as microsteps (127 >> 1) << 6) and the voice's top output level (127 × 32 plus velocity's 224), less the
	/// offset, over a doubling's 256 microsteps.
	static constexpr float kTopDoublings =
	    static_cast<float>(((127 >> 1) << 6) + (127 * 32) + 224 - Envelope::kLevelOffset) / 256.0F;
	static constexpr std::size_t kPitchEnv = 126;            ///< The pitch envelope's rates, then levels.
	static constexpr std::size_t kAlgorithm = 134;           ///< 0 to 31.
	static constexpr std::size_t kFeedback = 135;            ///< 0 to 7.
	static constexpr std::size_t kOscSync = 136;             ///< Oscillator key sync.
	static constexpr std::size_t kLfoDelay = 138;            ///< 0 to 99.
	static constexpr std::size_t kPitchModDepth = 139;       ///< 0 to 99.
	static constexpr std::size_t kAmpModDepth = 140;         ///< 0 to 99.
	static constexpr std::size_t kLfoSync = 141;             ///< LFO key sync.
	static constexpr std::size_t kPitchModSensitivity = 143; ///< 0 to 7.
	static constexpr std::size_t kOpSwitch = 155;            ///< One bit per op: on.

	/// @brief Op @p op's output level and rate scaling for the note, at @p velocity.
	void scale_op(const Settings& s, std::size_t op, int32_t velocity);

	/// @brief Op @p op's envelope settings: its patch bytes, its output level and rate scaling, and @p extra_rate.
	[[nodiscard]] Envelope::Settings env_settings(const Settings& s, std::size_t op, int32_t extra_rate) const;

	/// @brief Configures op @p op's envelope for a block entering its stages at @p extra_rate. The rest of its settings
	/// change only with the patch or the note, and start, release and retune configure them, so the block reuses them
	/// rather than rebuilding them from the patch's bytes.
	void with_extra_rate(std::size_t op, int32_t extra_rate) {
		Envelope::Settings settings = env_[op].coefficients();
		settings.extra_rate = extra_rate;
		env_[op].configure(settings);
	}

	/// @brief The eight envelope bytes at @p offset (four rates, then four levels), copied as they lie: EnvelopeParams
	/// has the patch's layout.
	[[nodiscard]] static EnvelopeParams params_at(const PatchBytes& patch, std::size_t offset) {
		EnvelopeParams params;
		std::memcpy(&params, &patch[offset], sizeof params);
		return params;
	}

	/// @brief The pitch envelope's bytes.
	[[nodiscard]] static EnvelopeParams pitch_params(const Settings& s);

	Graph graph_{};                          ///< The six operators and the feedback history.
	std::array<Control<Envelope>, 6> env_{}; ///< Each op's envelope.
	Control<PitchEnvelope> pitch_env_{};     ///< The pitch envelope.
	Control<LfoDelay> lfo_delay_{};          ///< The LFO's delay, configured at note-on only.
	std::array<Q<24>, 6> base_pitch_{};      ///< Each op's pitch offset in octaves.
	std::array<int16_t, 6> detune_{};        ///< Each op's random detune draw.
	std::array<int32_t, 6> output_level_{};  ///< Each op's output level for the note, in microsteps.
	std::array<int32_t, 6> rate_scaling_{};  ///< Each op's rate scaling for the note, in qRate units.
	uint8_t velocity_ = 0;                   ///< The note-on velocity.
};

template <noise_stream Noise>
void Voice<Noise>::start(const Settings& s, Noise& noise) {
	const PatchBytes& p = *s.patch;
	velocity_ = static_cast<uint8_t>(s.velocity);
	const int32_t log_freq = note_to_log_freq(s.midinote);
	for (std::size_t op = 0; op < 6; ++op) {
		const std::size_t off = op * kOpBytes;
		scale_op(s, op, s.velocity);
		env_[op].configure(env_settings(s, op, 0));
		env_[op].template on<&Envelope::start>();
		detune_[op] = static_cast<int16_t>(static_cast<int32_t>(noise.next()) >> 16);
		base_pitch_[op] = Q<24>::from_raw(
		    osc_freq(log_freq, p[off + 17], p[off + 18], p[off + 19], p[off + 20], detune_[op], s.random_detune));
	}
	pitch_env_.configure({pitch_params(s)});
	pitch_env_.template on<&PitchEnvelope::start>();

	std::array<Phase, 6> phases{};
	if (p[kOscSync] == 0) {
		for (Phase& phase : phases) {
			phase = Phase::from_raw(static_cast<int32_t>(noise.next())); // a draw's bits are a phase anywhere
		}
	}
	graph_.restart(phases);

	lfo_delay_.configure({p[kLfoDelay]});
	lfo_delay_.reset();
}

template <noise_stream Noise>
void Voice<Noise>::release(const Settings& s) {
	for (std::size_t op = 0; op < 6; ++op) {
		env_[op].configure(env_settings(s, op, 0));
		env_[op].template on<&Envelope::release>();
	}
	pitch_env_.configure({pitch_params(s)});
	pitch_env_.template on<&PitchEnvelope::release>();
}

template <noise_stream Noise>
void Voice<Noise>::retune(const Settings& s) {
	const PatchBytes& p = *s.patch;
	const int32_t log_freq = note_to_log_freq(s.midinote);
	for (std::size_t op = 0; op < 6; ++op) {
		const std::size_t off = op * kOpBytes;
		base_pitch_[op] = Q<24>::from_raw(
		    osc_freq(log_freq, p[off + 17], p[off + 18], p[off + 19], p[off + 20], detune_[op], s.random_detune));
		scale_op(s, op, velocity_);
		env_[op].configure(env_settings(s, op, 0));
		env_[op].template on<&Envelope::retune>();
	}
	pitch_env_.configure({pitch_params(s)});
}

template <noise_stream Noise>
bool Voice<Noise>::render_block(const Settings& s, dsp::Buffer<Q<24>> out, const BlockInputs& in, Buses& buses) {
	const PatchBytes& p = *s.patch;
	const std::size_t n = out.size();
	const Q<24> lfo_delay = lfo_delay_.advance(n);

	// pitch: the LFO's depth after its delay, at the patch's sensitivity, plus the pitch envelope. The depths are a
	// byte (0 to 99) scaled to 0 to 255, Q8.
	const int32_t pitch_depth = (p[kPitchModDepth] * 165) >> 6;
	const int32_t pitch_sens = kPitchModSens[p[kPitchModSensitivity] & 7];
	const uint32_t pmd = static_cast<uint32_t>(pitch_depth) * static_cast<uint32_t>(lfo_delay.raw()); // Q8 × Q24: Q32
	// The LFO about its middle, times the sensitivity's table value (0 to 255): an integer product, Q24.
	const int32_t senslfo = pitch_sens * sub_wrap(in.lfo_value, Lfo::kMiddle).raw();
	// The Q32 depth times the Q24 swing, scaled to the pitch's Q24 octaves by the sensitivity's table: a 64-bit
	// integer scaling. |pmd · senslfo| < 2^32 · 2^31, so the shifted product is under 2^24 and abs never meets
	// INT32_MIN.
	const int32_t pmod = std::abs(static_cast<int32_t>((static_cast<int64_t>(pmd) * senslfo) >> 39));
	// Q24 octaves, each well inside the word: the envelope's ±4, the LFO's under 1 and the note's.
	const Q<24> pitch_mod =
	    add_wrap(add_wrap(pitch_env_.advance(n), Q<24>::from_raw(pmod * (senslfo < 0 ? -1 : 1))), in.base_pitch);

	// amplitude: the LFO's depth after its delay, inverted, no shallower than the envelope's floor
	const Q<24> lfo_inverted = sub_wrap(Q<24>::one(), in.lfo_value);
	const int32_t amp_depth = (p[kAmpModDepth] * 165) >> 6;
	const auto amp_delayed = narrow_floor_wrap<Q<24>>(mul_wide(Q<8>::from_raw(amp_depth), lfo_delay));
	auto amd_mod = narrow_floor_wrap<Q<24>>(mul_wide(amp_delayed, lfo_inverted));
	const Q<24> eg_floor = as_wrap<Q<24>>(Q<7>::from_raw(in.eg_mod + 1)); // the floor, 1 to 128 in 1/128
	amd_mod = std::max(sub_wrap(Q<24>::one(), eg_floor), amd_mod);

	Graph::Settings graph{.engine = s.engine, .algorithm = p[kAlgorithm], .feedback = p[kFeedback], .tables = s.tables};
	for (std::size_t op = 0; op < 6; ++op) {
		const std::size_t off = op * kOpBytes;
		if (((p[kOpSwitch] >> op) & 1) == 0) {
			// a switched-off op's envelope still runs
			with_extra_rate(op, 0);
			std::ignore = env_[op].advance(n);
			continue;
		}
		graph.freq[op] = Phase::from_raw(
		    freq_lookup(*s.tables, (p[off + 17] != 0 ? base_pitch_[op] : add_wrap(base_pitch_[op], pitch_mod)).raw()));
		with_extra_rate(op, in.rate_mod);
		Q<24> level = env_[op].advance(n); // doublings
		const auto ams = static_cast<int32_t>(kAmpModSens[p[off + 14] & 3]);
		if (ams != 0) {
			// The modulation depth through the sensitivity's table, then the device's float curve: integer and
			// float scalings as the records pin them, so raw.
			const auto sensamp =
			    static_cast<uint32_t>((static_cast<uint64_t>(static_cast<uint32_t>(amd_mod.raw())) * ams) >> 24);
			const auto pt =
			    static_cast<uint32_t>(exp(static_cast<double>(static_cast<float>(sensamp) / 262144) * 0.07 + 12.2));
			const auto ldiff =
			    static_cast<uint32_t>((static_cast<uint64_t>(level.raw()) * (static_cast<uint64_t>(pt) << 4)) >> 28);
			level = sub_wrap(level, Q<24>::from_raw(static_cast<int32_t>(ldiff)));
			level = add_wrap(
			    level, Q<24>::from_raw((ams >> 16) * in.amp_mod)); // amp_mod times the sensitivity's Q8 table value
		}
		// velocity sensitivity (0 to 7) steps of vel_mod's doublings
		graph.level_in[op] = add_wrap(level, Q<24>::from_raw(p[off + 15] * in.vel_mod));
	}
	graph_.render_block(graph, out, buses);

	bool any_active_op = false;
	for (std::size_t op = 0; op < 6; ++op) {
		any_active_op = any_active_op || graph_.gain_out(op) >= kGainLevelThresh;
	}
	return pitch_env_.state().down || any_active_op;
}

template <noise_stream Noise>
void Voice<Noise>::scale_op(const Settings& s, std::size_t op, int32_t velocity) {
	const PatchBytes& p = *s.patch;
	const std::size_t off = op * kOpBytes;
	int32_t level = Envelope::scale_output_level(p[off + 16]);
	level += scale_level(s.midinote, p[off + 8], p[off + 9], p[off + 10], p[off + 11], p[off + 12]);
	level = std::min(127, level) << 5;
	level += scale_velocity(velocity, p[off + 15]);
	output_level_[op] = std::max(0, level);
	rate_scaling_[op] = scale_rate(s.midinote, p[off + 13]);
}

template <noise_stream Noise>
Envelope::Settings Voice<Noise>::env_settings(const Settings& s, std::size_t op, int32_t extra_rate) const {
	return {.params = params_at(*s.patch, op * kOpBytes),
	        .output_level = output_level_[op],
	        .rate_scaling = rate_scaling_[op],
	        .extra_rate = extra_rate};
}

template <noise_stream Noise>
EnvelopeParams Voice<Noise>::pitch_params(const Settings& s) {
	return params_at(*s.patch, kPitchEnv);
}

/// The app's voice, on the synth's shared noise stream, is instantiated once, in voice.cpp: there it builds with the
/// DSP library's flags (ARM, -finline-functions), not with those of whichever app file names it.
extern template class Voice<>;
static_assert(!std::is_polymorphic_v<Voice<>>);

} // namespace deluge::dsp::fixed::dx7
