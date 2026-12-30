/*
 * Copyright © 2014-2023 Synthstrom Audible Limited, 2026 Synthstrom Audible Limited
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

#include "instruments/classic/audio/engines/fm_engine.h"

import deluge.instruments.classic.audio.controls;
#include "instruments/classic/audio/engines/slot_engine.h"
import deluge.instruments.classic.audio.backend;
import deluge.instruments.classic.audio.sources;
#include "instruments/classic/audio/sources/va/va_shapes.h" // va_shape::initial_phase_for_zero
#include "instruments/classic/audio/voice/sound_config.h"
#include "util/lookuptables/lookuptables.h" // noteFrequencyTable
import std.compat;
import argon;
import deluge.dsp.core;
import deluge.dsp.vector;
import deluge.dsp.fixed.noise;
import deluge.dsp.fixed.vca;
import deluge.dsp.fixed.osc;
import deluge.synth.engine;
import deluge.instruments.classic.types;
import deluge.instruments.classic.state;

using namespace deluge;

namespace deluge::synth {

namespace {
using dsp::Q;
using dsp::QVec;
using dsp::UQ;

/// @brief Four lanes of @p phase stepped by @p increment, one to four samples on: the sine's NEON steps the words.
[[gnu::always_inline]] inline Argon<uint32_t> phase_lanes(UQ<32> phase, UQ<32> increment) {
	return Argon<uint32_t>{phase.raw()}.MultiplyAdd(Argon<uint32_t>::Iota(1), increment.raw());
}

/// @brief Four core words as four lanes, crossing core to NEON in two `vmov d, r, r` (the direction that does not
/// stall the A9).
[[gnu::always_inline]] inline Argon<uint32_t> core_lanes(uint32_t w0, uint32_t w1, uint32_t w2, uint32_t w3) {
	return Argon<uint32_t>{ArgonHalf<uint32_t>::Create(w0 | (uint64_t{w1} << 32)),
	                       ArgonHalf<uint32_t>::Create(w2 | (uint64_t{w3} << 32))};
}

/// @brief The sine of four phases worked out on the core: the entries looked up there, then the phases and entries
/// sent to NEON, which interpolates.
[[gnu::always_inline]] inline QVec<31> sine_of_core_phases(uint32_t p0, uint32_t p1, uint32_t p2, uint32_t p3) {
	return QVec<31>::from_raw(dsp::fixed::sine(core_lanes(p0, p1, p2, p3), dsp::fixed::sine_entries(p0, p1, p2, p3)));
}

/// @brief The feedback's phase modulation: the last output times the amount, Q30, held to 22 bits. Hard clipping, not
/// tanh: tanh aliases, even anti-aliased, and the clipped feedback sounds solid.
[[gnu::always_inline]] inline Q<30> feedback_modulation(Q<31> feedback_value, Q<31> feedback_amount) {
	return clamp_bits<22>(mul(feedback_value, feedback_amount));
}

/// @brief A phase modulation as the operator takes it: the words of the modulation, in the operator's 24-bit phase
/// units.
[[gnu::always_inline]] inline uint32_t phase_shift(Q<30> feedback) {
	return static_cast<uint32_t>(feedback.raw());
}
/// @brief The modulator's buffer sample as the phase modulation.
[[gnu::always_inline]] inline uint32_t phase_shift(Q<31> modulator) {
	return static_cast<uint32_t>(modulator.raw());
}
/// @brief The modulator's and the feedback's phase modulation, summed wrapping.
[[gnu::always_inline]] inline uint32_t phase_shift(Q<31> modulator, Q<30> feedback) {
	return static_cast<uint32_t>(add_wrap(modulator, dsp::reinterpret_bits<Q<31>>(feedback)).raw());
}

/// @brief An operator's product as its buffer holds it. The buffers hold the operators' Q30 products in the voice's
/// Q31 samples: the voice reads an FM voice's buffer as its samples, the carriers' levels holding the voice's gain.
[[gnu::always_inline]] inline Q<31> buffer_sample(Q<30> product) {
	return dsp::reinterpret_bits<Q<31>>(product);
}

/// @brief A sine's Q31 word times the amplitude, the rounded high word: Q30, as the carriers' buffer sums it and as
/// every operator path rounds.
[[gnu::always_inline]] inline Q<31> scaled(Q<31> value, Q<31> amplitude) {
	return buffer_sample(mul_r(value, amplitude));
}

/// @brief @p accumulator plus a sine's Q31 word times the amplitude, the rounded high word, wrapping.
[[gnu::always_inline]] inline Q<31> accumulated(Q<31> accumulator, Q<31> value, Q<31> amplitude) {
	return buffer_sample(mla_r(dsp::reinterpret_bits<Q<30>>(accumulator), value, amplitude));
}

/// @brief A ramping amplitude's four lanes, stepped four samples at a time in NEON (no per-lane insert from the core).
/// Each lane is read at Q30 (halved), so the doubling multiply gives the high word. The lanes wrap as the scalar
/// ramp's adds do: lane i after k steps is the amplitude plus (4k + i + 1) increments, mod 2^32, the same word.
class RampLanes {
public:
	RampLanes(Q<31> amplitude, Q<31> increment)
	    : now_{Argon<int32_t>{amplitude.raw()}.MultiplyAdd(Argon<int32_t>::Iota(1), increment.raw())},
	      step_{static_cast<int32_t>(static_cast<uint32_t>(increment.raw()) << 2)} {}

	/// @brief The next four samples' amplitudes at Q30.
	[[gnu::always_inline]] QVec<30> next() {
		const QVec<30> lanes = QVec<30>::from_raw(now_.ShiftRight<1>());
		now_ = now_ + step_;
		return lanes;
	}

private:
	Argon<int32_t> now_;  ///< Each lane's amplitude, a sample apart
	Argon<int32_t> step_; ///< Four samples' increment
};

/// @brief Four operator products as their buffer holds them (@ref buffer_sample).
[[gnu::always_inline]] inline QVec<31> buffer_samples(QVec<30> products) {
	return dsp::reinterpret_bits<QVec<31>>(products);
}

/// @brief The sine of four phases, their table entries looked up on the core from @p p0 to @p p3, the same phases
/// as the lanes (no NEON-to-core move): dsp::fixed::sine gives its Q31 words.
[[gnu::always_inline]] inline QVec<31> sine_lanes(Argon<uint32_t> phases, uint32_t p0, uint32_t p1, uint32_t p2,
                                                  uint32_t p3) {
	return QVec<31>::from_raw(dsp::fixed::sine(phases, dsp::fixed::sine_entries(p0, p1, p2, p3)));
}

/// @brief @p result added into the buffer's four samples at @p sample, wrapping.
[[gnu::always_inline]] inline void add_into(Q<31>* sample, QVec<30> result) {
	buffer_samples(add_wrap(dsp::reinterpret_bits<QVec<30>>(QVec<31>::load(sample)), result)).store(sample);
}

/// @brief Four samples' products with one Q30 amplitude, as `mul_as_wrap<Q<31>>` makes each: the high word of the
/// 64-bit product (smmul's, from `vmull` and `vshrn #32`), shifted up two, wrapping.
[[gnu::always_inline]] inline Argon<int32_t> panned_lanes(Argon<int32_t> mono, int32_t amplitude) {
	const Argon<int32_t> high{mono.GetLow().MultiplyLong(amplitude).ShiftRightNarrow<32>(),
	                          mono.GetHigh().MultiplyLong(amplitude).ShiftRightNarrow<32>()};
	return high.ShiftLeft<2>();
}

/// @brief @p mono panned into the interleaved stereo buffer, added: four frames at a time in NEON (the interleaved
/// load and store take the frames apart and back), bit-identical to add_panned() frame by frame; any frames past a
/// multiple of four go through add_panned(). Out of line: it runs once per unison part, and render_unison_part stays
/// the size it was without it.
[[gnu::noinline]] void add_panned_block(Q<31>* stereo, const Q<31>* mono, int32_t num_samples,
                                        dsp::fixed::PanAmplitudes pan) {
	int32_t i = 0;
	for (; i + 4 <= num_samples; i += 4) {
		const Argon<int32_t> samples{QVec<31>::load(&mono[i]).raw()};
		auto* frames = reinterpret_cast<int32_t*>(&stereo[i << 1]);
		const auto [left, right] = Argon<int32_t>::LoadInterleaved<2>(frames);
		argon::store_interleaved(frames, left + panned_lanes(samples, pan.left.raw()),
		                         right + panned_lanes(samples, pan.right.raw()));
	}
	for (; i < num_samples; i++) {
		instruments::classic::audio::backend::add_panned(&stereo[i << 1], mono[i], pan.left, pan.right);
	}
}

/// @brief One feedback operator's state through a block, held in registers by the paired loops.
struct FeedbackOperator {
	UQ<32> phase;
	UQ<32> increment;
	Q<31> amplitude;
	Q<31> amplitude_increment;
	Q<31> feedback_amount;
	Q<31> feedback_value; ///< The last output, the next sample's feedback
};

/// @brief One operator with feedback over the block: the scalar loop every lone feedback operator renders through.
/// @tparam kRamp The amplitude ramps; a held amplitude (no increment, the steady state) skips the add and keeps the
/// increment out of a register.
/// @tparam kModulated The operator is frequency-modulated by @p fm_buffer, which may be the buffer itself (each sample
/// is read before it is written).
/// @tparam kAdd The product is added into the buffer rather than written.
template <bool kRamp, bool kModulated, bool kAdd>
void operator_with_feedback(Q<31>* buffer_start, int32_t num_samples, const Q<31>* fm_buffer, FeedbackOperator& op) {
	FeedbackOperator a = op;
	Q<31>* this_sample = buffer_start;
	Q<31>* const buffer_end = buffer_start + num_samples;
	do {
		if constexpr (kRamp) {
			a.amplitude = add_wrap(a.amplitude, a.amplitude_increment);
		}
		const Q<30> feedback = feedback_modulation(a.feedback_value, a.feedback_amount);
		a.phase = add_wrap(a.phase, a.increment);
		if constexpr (kModulated) {
			a.feedback_value = dsp::fixed::sine_fm_operator(a.phase, phase_shift(*(fm_buffer++), feedback));
		}
		else {
			a.feedback_value = dsp::fixed::sine_fm_operator(a.phase, phase_shift(feedback));
		}
		if constexpr (kAdd) {
			*this_sample = accumulated(*this_sample, a.feedback_value, a.amplitude);
		}
		else {
			*this_sample = scaled(a.feedback_value, a.amplitude);
		}
	} while (++this_sample != buffer_end);
	op = a;
}

/// @brief operator_with_feedback(), held or ramping as the operator's amplitude increment says.
template <bool kModulated, bool kAdd>
void render_operator_with_feedback(Q<31>* buffer_start, int32_t num_samples, const Q<31>* fm_buffer,
                                   FeedbackOperator& op) {
	if (op.amplitude_increment != Q<31>{}) {
		operator_with_feedback<true, kModulated, kAdd>(buffer_start, num_samples, fm_buffer, op);
	}
	else {
		operator_with_feedback<false, kModulated, kAdd>(buffer_start, num_samples, fm_buffer, op);
	}
}

/// @brief Both carriers with feedback, added into the buffer, in one loop: their feedback chains are independent, so
/// interleaving them hides each one's latency behind the other's, and the modulator sample is read and the buffer
/// sample written once for both. Bit-identical to rendering carrier 0 over the block, then carrier 1.
/// @tparam kRamp The amplitudes ramp (else both hold, and their increments stay out of registers).
/// @tparam kModulated The carriers are frequency-modulated by @p fm_buffer.
template <bool kRamp, bool kModulated>
void carrier_pair_with_feedback(Q<31>* buffer_start, int32_t num_samples, const Q<31>* fm_buffer,
                                std::array<FeedbackOperator, 2>& carriers) {
	FeedbackOperator a = carriers[0];
	FeedbackOperator b = carriers[1];
	Q<31>* this_sample = buffer_start;
	Q<31>* const buffer_end = buffer_start + num_samples;
	do {
		if constexpr (kRamp) {
			a.amplitude = add_wrap(a.amplitude, a.amplitude_increment);
			b.amplitude = add_wrap(b.amplitude, b.amplitude_increment);
		}
		const Q<30> feedback_a = feedback_modulation(a.feedback_value, a.feedback_amount);
		const Q<30> feedback_b = feedback_modulation(b.feedback_value, b.feedback_amount);
		a.phase = add_wrap(a.phase, a.increment);
		b.phase = add_wrap(b.phase, b.increment);
		if constexpr (kModulated) {
			const Q<31> modulator = *(fm_buffer++);
			a.feedback_value = dsp::fixed::sine_fm_operator(a.phase, phase_shift(modulator, feedback_a));
			b.feedback_value = dsp::fixed::sine_fm_operator(b.phase, phase_shift(modulator, feedback_b));
		}
		else {
			a.feedback_value = dsp::fixed::sine_fm_operator(a.phase, phase_shift(feedback_a));
			b.feedback_value = dsp::fixed::sine_fm_operator(b.phase, phase_shift(feedback_b));
		}
		// Carrier 0's product first, then carrier 1's, as the two passes add them
		*this_sample =
		    accumulated(accumulated(*this_sample, a.feedback_value, a.amplitude), b.feedback_value, b.amplitude);
	} while (++this_sample != buffer_end);
	carriers = {a, b};
}

/// @brief carrier_pair_with_feedback(), held when neither amplitude ramps.
template <bool kModulated>
void render_carrier_pair_with_feedback(Q<31>* buffer_start, int32_t num_samples, const Q<31>* fm_buffer,
                                       std::array<FeedbackOperator, 2>& carriers) {
	if (carriers[0].amplitude_increment != Q<31>{} || carriers[1].amplitude_increment != Q<31>{}) {
		carrier_pair_with_feedback<true, kModulated>(buffer_start, num_samples, fm_buffer, carriers);
	}
	else {
		carrier_pair_with_feedback<false, kModulated>(buffer_start, num_samples, fm_buffer, carriers);
	}
}

/// @brief Modulator 1 (with feedback) into modulator 0, one sample of each in turn, written into the buffer: modulator
/// 0 takes modulator 1's product from a register rather than a second pass over the buffer, and modulator 1's next
/// sample overlaps modulator 0's. Bit-identical to the two passes.
/// @tparam kRamp The amplitudes ramp (else both hold).
template <bool kRamp>
void modulator_chain_with_feedback(Q<31>* buffer_start, int32_t num_samples, FeedbackOperator& modulator1,
                                   FeedbackOperator& modulator0) {
	FeedbackOperator a = modulator1;
	FeedbackOperator b = modulator0;
	Q<31>* this_sample = buffer_start;
	Q<31>* const buffer_end = buffer_start + num_samples;
	do {
		if constexpr (kRamp) {
			a.amplitude = add_wrap(a.amplitude, a.amplitude_increment);
			b.amplitude = add_wrap(b.amplitude, b.amplitude_increment);
		}
		const Q<30> feedback_a = feedback_modulation(a.feedback_value, a.feedback_amount);
		const Q<30> feedback_b = feedback_modulation(b.feedback_value, b.feedback_amount);
		a.phase = add_wrap(a.phase, a.increment);
		b.phase = add_wrap(b.phase, b.increment);
		a.feedback_value = dsp::fixed::sine_fm_operator(a.phase, phase_shift(feedback_a));
		const Q<31> modulation = scaled(a.feedback_value, a.amplitude);
		// No feedback adds nothing: the shift is modulator 1's product alone, as modulator 0's plain pass takes it
		b.feedback_value = dsp::fixed::sine_fm_operator(b.phase, phase_shift(modulation, feedback_b));
		*this_sample = scaled(b.feedback_value, b.amplitude);
	} while (++this_sample != buffer_end);
	modulator1 = a;
	modulator0 = b;
}

/// @brief modulator_chain_with_feedback(), held when neither amplitude ramps. Modulator 0's feedback memory is kept
/// only when it has feedback, as its own pass keeps it.
void render_modulator_chain_with_feedback(Q<31>* buffer_start, int32_t num_samples, FeedbackOperator& modulator1,
                                          FeedbackOperator& modulator0) {
	const Q<31> modulator0_memory = modulator0.feedback_value;
	if (modulator1.amplitude_increment != Q<31>{} || modulator0.amplitude_increment != Q<31>{}) {
		modulator_chain_with_feedback<true>(buffer_start, num_samples, modulator1, modulator0);
	}
	else {
		modulator_chain_with_feedback<false>(buffer_start, num_samples, modulator1, modulator0);
	}
	if (modulator0.feedback_amount == Q<31>{}) {
		modulator0.feedback_value = modulator0_memory;
	}
}

/// @brief The sine operator without feedback, four samples at a time.
/// @tparam kAdd The products are added into the buffer rather than written.
template <bool kAdd>
void sine_wave(Q<31>* buffer_start, int32_t num_samples, UQ<32> phase_now, Q<31> amplitude, UQ<32> phase_increment,
               Q<31> amplitude_increment) {
	Q<31> amplitude_now = amplitude;
	Q<31>* this_sample = buffer_start;
	Q<31>* buffer_end = buffer_start + num_samples;
	// The phases' words on the core, for the table lookups
	uint32_t phase_word = phase_now.raw();
	const uint32_t increment_word = phase_increment.raw();

	if (amplitude_increment != Q<31>{}) {
		RampLanes ramp{amplitude_now, amplitude_increment};
		do {
			const Argon<uint32_t> phase_vector = phase_lanes(phase_now, phase_increment);
			phase_now = dsp::advanced(phase_now, phase_increment, 4);
			const uint32_t p1 = phase_word + increment_word;
			const uint32_t p2 = p1 + increment_word;
			const uint32_t p3 = p2 + increment_word;
			phase_word = p3 + increment_word;
			const QVec<31> sine_value_vector = sine_lanes(phase_vector, p1, p2, p3, phase_word);

			// Rounded, as a held level is
			const QVec<30> result = mul_doubling_r_sat(ramp.next(), sine_value_vector);
			if constexpr (kAdd) {
				add_into(this_sample, result);
			}
			else {
				buffer_samples(result).store(this_sample);
			}

			this_sample += 4;
		} while (this_sample < buffer_end);
	}

	else {
		do {
			const Argon<uint32_t> phase_vector = phase_lanes(phase_now, phase_increment);
			phase_now = dsp::advanced(phase_now, phase_increment, 4);
			const uint32_t p1 = phase_word + increment_word;
			const uint32_t p2 = p1 + increment_word;
			const uint32_t p3 = p2 + increment_word;
			phase_word = p3 + increment_word;
			const QVec<31> sine_value_vector = sine_lanes(phase_vector, p1, p2, p3, phase_word);
			// A held level rounds
			const QVec<30> result = mul_doubling_r_sat(sine_value_vector, as_floor<Q<30>>(amplitude_now));
			if constexpr (kAdd) {
				add_into(this_sample, result);
			}
			else {
				buffer_samples(result).store(this_sample);
			}

			this_sample += 4;
		} while (this_sample < buffer_end);
	}
}
} // namespace

bool FMEngine::note_on(const instruments::classic::audio::backend::EngineNote& note) {
	if (!SlotEngine::note_on(note)) {
		return false;
	}
	const int32_t num_unison = note.config->voicing.unison.count;
	const bool reset = note.reset;
	const uint32_t initial_phase = va_shape::initial_phase_for_zero(instruments::classic::types::OscType::Sine);
	for (int32_t u = 0; u < num_unison; u++) {
		for (int32_t m = 0; m < instruments::classic::types::kNumModulators; m++) {
			const uint32_t retrigger_phase = note.config->engine.modulators[m].retrigger_phase;
			if (retrigger_phase != instruments::classic::state::kFreeRunningPhase) {
				// The retrigger phase's word is the phase it adds
				modulator_phase_[u][m] = UQ<32>::from_raw(initial_phase + retrigger_phase);
			}
			if (reset) {
				modulator_feedback_[u][m] = Q<31>{};
			}
		}
	}
	return true;
}

void FMEngine::randomize_part(int32_t u, dsp::fixed::Cong& noise) {
	for (int32_t m = 0; m < instruments::classic::types::kNumModulators; m++) {
		modulator_phase_[u][m] = UQ<32>::from_raw(noise.next()); // a random word, a random phase
	}
}

void FMEngine::calculate_phase_increments(const instruments::classic::audio::backend::EngineNote& note) {
	SlotEngine::calculate_phase_increments(note);

	const SoundConfig& config = *note.config;
	const int32_t note_code_with_master_transpose = note.note_code + config.voicing.transpose;
	const std::array<bool, instruments::classic::types::kNumModulators>& modulator_audible =
	    note.setup->modulator_audible;
	for (int32_t m = 0; m < instruments::classic::types::kNumModulators; m++) {
		if (!modulator_audible[m]) {
			continue;
		}

		const int32_t transposed_note_code = note_code_with_master_transpose + config.engine.modulators[m].transpose;
		// Unsigned, like the carriers: with large negative transposes the sum is negative, and a signed % would give a
		// negative table index
		const int32_t note_within_octave = static_cast<uint16_t>(transposed_note_code + 240 - 4) % 12;
		const int32_t octave = static_cast<uint16_t>(transposed_note_code + 240 - 4) / 12 - 10;
		const int32_t shift_right_amount = 20 - octave;

		if (shift_right_amount < 0) {
			// Too high to render (above 22.05 kHz)
			for (int32_t u = 0; u < config.voicing.unison.count; u++) {
				modulator_phase_increment_[u][m] = kInactive;
			}
			continue;
		}
		int32_t phase_increment = noteFrequencyTable[note_within_octave] >> shift_right_amount;

		// Cents, then the master transpose's
		phase_increment = config.engine.modulators[m].tune.apply(phase_increment);
		phase_increment = config.voicing.tune.apply(phase_increment);

		// The tuners work on signed increments; the bits are the same
		if (config.voicing.unison.count == 1) {
			modulator_phase_increment_[0][m] = UQ<32>::from_raw(phase_increment);
		}
		else {
			for (int32_t u = 0; u < config.voicing.unison.count; u++) {
				modulator_phase_increment_[u][m] =
				    UQ<32>::from_raw(config.voicing.unison.detunes[u].apply(phase_increment));
			}
		}
	}
}

void FMEngine::set_levels(std::span<const Q<31>, instruments::classic::types::kNumModulators> modulator_volume) {
	std::ranges::copy(modulator_volume, modulator_amplitude_last_time_.begin());
}

EngineRenderResult FMEngine::render(const instruments::classic::audio::backend::EngineBlock& block) {
	const instruments::classic::audio::controls::FmControls& c = block.fm();
	const bool stereo_unison = c.stereo_unison;

	// FM renders no noise
	std::fill_n(block.osc_buffer, (stereo_unison ? 2 : 1) * block.num_samples, Q<31>{});

	Pass pass = begin(block);

	// The unison parts ascend in frequency, so a carrier too high in one is too high in the rest: its amplitude is
	// knocked to 0 for them all
	for (int32_t u = 0; u < block.config->voicing.unison.count; u++) {
		const std::array<UQ<32>, instruments::classic::types::kNumSources> phase_increments =
		    carrier_increments(block, u, pass);
		render_unison_part(block, u, phase_increments, pass);
	}

	// The source levels every engine keeps current: the carriers' (0 where too high) and the wavetable indexes
	block.levels->amplitudes_last_time = pass.source_amplitudes;
	for (int32_t s = 0; s < instruments::classic::types::kNumSources; s++) {
		block.levels->wave_indexes_last_time[s] = c.wave_index[s];
	}
	// osc_buffer is always a stereo buffer when the unison is spread
	return EngineRenderResult{.did_stereo_buffer = stereo_unison};
}

FMEngine::Pass FMEngine::begin(const instruments::classic::audio::backend::EngineBlock& block) const {
	const instruments::classic::audio::controls::FmControls& c = block.fm();
	instruments::classic::audio::controls::SourceLevels& levels = *block.levels;
	const int32_t num_samples = block.num_samples;
	Pass pass;

	// Each carrier's amplitude, with the voice's worked in: no multiplication per sample at the end. Clipped below
	// "4" in the oscillators' terms.
	for (int32_t s = 0; s < instruments::classic::types::kNumSources; s++) {
		// The product's word, Q30, is the carrier's level as the operators take it
		pass.source_amplitudes[s] = dsp::reinterpret_bits<Q<31>>(
		    clamp_high(mul(c.carrier_volume[s], c.overall_osc_amplitude), scale_shr_floor<4>(Q<30>::max())));
	}

	// A new filter gain, or an instant attack on the first block, jumps to the new levels rather than ramping to them
	if (levels.take_filter_gain(c.first_render, c.env0_attack, c.filter_gain)) {
		levels.amplitudes_last_time = pass.source_amplitudes;
	}
	for (int32_t s = 0; s < instruments::classic::types::kNumSources; s++) {
		pass.source_amplitude_increments[s] =
		    dsp::ramp_step(levels.amplitudes_last_time[s], pass.source_amplitudes[s], num_samples);
	}

	// Whether each modulator sounds this block
	for (int32_t m = 0; m < instruments::classic::types::kNumModulators; m++) {
		const Q<31> last = modulator_amplitude_last_time_[m];
		pass.modulators_active[m] = (c.modulator_volume[m] != Q<31>{} || last != Q<31>{});
		if (pass.modulators_active[m]) {
			pass.modulator_amplitude_increments[m] = dsp::ramp_step(last, c.modulator_volume[m], num_samples);
		}
	}

	pass.source_amplitudes_now = levels.amplitudes_last_time;
	return pass;
}

std::array<UQ<32>, instruments::classic::types::kNumSources>
FMEngine::carrier_increments(const instruments::classic::audio::backend::EngineBlock& block, int32_t u, Pass& pass) {
	const instruments::classic::audio::controls::FmControls& c = block.fm();
	std::array<UQ<32>, instruments::classic::types::kNumSources> phase_increments{};
	for (int32_t s = 0; s < instruments::classic::types::kNumSources; s++) {
		phase_increments[s] = block.parts[u].slots[s].phase_increment_stored_value;
		const bool too_high =
		    (c.overall_pitch_adjust != Q<24>::one()
		     && !instruments::classic::audio::controls::adjust_pitch(phase_increments[s], c.overall_pitch_adjust));
		if (too_high) {
			pass.source_amplitudes[s] = Q<31>{};
		}
	}
	for (int32_t s = 0; s < instruments::classic::types::kNumSources; s++) {
		if (!instruments::classic::audio::controls::adjust_pitch(phase_increments[s], c.carrier_pitch_adjust[s])) {
			pass.source_amplitudes[s] = Q<31>{};
		}
	}
	return phase_increments;
}

std::array<UQ<32>, instruments::classic::types::kNumModulators>
FMEngine::modulator_increments(const instruments::classic::audio::backend::EngineBlock& block, int32_t u,
                               Pass& pass) const {
	const instruments::classic::audio::controls::FmControls& c = block.fm();
	std::array<UQ<32>, instruments::classic::types::kNumModulators> increments{};
	for (int32_t m = 0; m < instruments::classic::types::kNumModulators; m++) {
		increments[m] = modulator_phase_increment_[u][m];
		if (increments[m] == kInactive) {
			pass.modulators_active[m] = false;
		}
	}
	if (c.overall_pitch_adjust != Q<24>::one()) {
		for (int32_t m = 0; m < instruments::classic::types::kNumModulators; m++) {
			if (pass.modulators_active[m]
			    && !instruments::classic::audio::controls::adjust_pitch(increments[m], c.overall_pitch_adjust)) {
				pass.modulators_active[m] = false;
			}
		}
	}
	for (int32_t m = 0; m < instruments::classic::types::kNumModulators; m++) {
		if (pass.modulators_active[m]
		    && !instruments::classic::audio::controls::adjust_pitch(increments[m], c.modulator_pitch_adjust[m])) {
			pass.modulators_active[m] = false;
		}
	}
	return increments;
}

bool FMEngine::render_modulators(const instruments::classic::audio::backend::EngineBlock& block, int32_t u,
                                 std::span<const UQ<32>, instruments::classic::types::kNumModulators> increments,
                                 const Pass& pass) {
	const instruments::classic::audio::controls::FmControls& c = block.fm();
	const int32_t num_samples = block.num_samples;
	Q<31>* const modulator_scratch = block.spare_buffers[2];
	const std::array<bool, instruments::classic::types::kNumModulators>& active = pass.modulators_active;

	// Modulator 1 into a silent modulator 0 sounds nothing
	const bool into_silent_modulator = block.config->engine.modulator1_to_modulator0 && !active[0];
	if (block.config->engine.modulator1_to_modulator0 && active[1] && active[0] && c.modulator_feedback[1] != Q<31>{}) {
		// Modulator 1 has feedback, so both take the scalar operator: the chain renders in one pass
		FeedbackOperator modulator1{.phase = modulator_phase_[u][1],
		                            .increment = increments[1],
		                            .amplitude = modulator_amplitude_last_time_[1],
		                            .amplitude_increment = pass.modulator_amplitude_increments[1],
		                            .feedback_amount = c.modulator_feedback[1],
		                            .feedback_value = modulator_feedback_[u][1]};
		FeedbackOperator modulator0{.phase = modulator_phase_[u][0],
		                            .increment = increments[0],
		                            .amplitude = modulator_amplitude_last_time_[0],
		                            .amplitude_increment = pass.modulator_amplitude_increments[0],
		                            .feedback_amount = c.modulator_feedback[0],
		                            .feedback_value = modulator_feedback_[u][0]};
		render_modulator_chain_with_feedback(modulator_scratch, num_samples, modulator1, modulator0);
		modulator_phase_[u][1] = modulator1.phase;
		modulator_phase_[u][0] = modulator0.phase;
		modulator_feedback_[u][1] = modulator1.feedback_value;
		modulator_feedback_[u][0] = modulator0.feedback_value;
		return true;
	}
	if (active[1] && !into_silent_modulator) {
		render_sine_wave_with_feedback(modulator_scratch, num_samples, &modulator_phase_[u][1],
		                               modulator_amplitude_last_time_[1], increments[1], c.modulator_feedback[1],
		                               &modulator_feedback_[u][1], false, pass.modulator_amplitude_increments[1]);
		if (block.config->engine.modulator1_to_modulator0) {
			// Modulator 0, frequency-modulated by modulator 1
			render_fm_with_feedback(modulator_scratch, num_samples, modulator_phase_[u].data(),
			                        modulator_amplitude_last_time_[0], increments[0], c.modulator_feedback[0],
			                        modulator_feedback_[u].data(), pass.modulator_amplitude_increments[0]);
		}
		else if (active[0]) {
			// Modulator 0 beside it, added
			render_sine_wave_with_feedback(modulator_scratch, num_samples, modulator_phase_[u].data(),
			                               modulator_amplitude_last_time_[0], increments[0], c.modulator_feedback[0],
			                               modulator_feedback_[u].data(), true, pass.modulator_amplitude_increments[0]);
		}
		return true;
	}
	if (!active[1] && active[0]) {
		render_sine_wave_with_feedback(modulator_scratch, num_samples, modulator_phase_[u].data(),
		                               modulator_amplitude_last_time_[0], increments[0], c.modulator_feedback[0],
		                               modulator_feedback_[u].data(), false, pass.modulator_amplitude_increments[0]);
		return true;
	}
	return false;
}

void FMEngine::render_unison_part(const instruments::classic::audio::backend::EngineBlock& block, int32_t u,
                                  std::span<const UQ<32>, instruments::classic::types::kNumSources> phase_increments,
                                  Pass& pass) {
	const instruments::classic::audio::controls::FmControls& c = block.fm();
	const int32_t num_samples = block.num_samples;
	Q<31>* const osc_buffer = block.osc_buffer;

	// The modulators' increments, with the overall and their own pitch adjust; one too high stops sounding, which
	// holds for the higher parts after this one
	const std::array<UQ<32>, instruments::classic::types::kNumModulators> increments =
	    modulator_increments(block, u, pass);

	Q<31>* fm_osc_buffer = osc_buffer;
	if (c.stereo_unison) {
		// buffer 0-1: stereo output, 2: modulators, 3: per-unison carriers
		fm_osc_buffer = block.spare_buffers[3];
		std::fill_n(fm_osc_buffer, num_samples, Q<31>{});
	}

	const bool modulated = render_modulators(block, u, increments, pass);

	// Both carriers sounding with feedback: their scalar feedback loops interleave in one pass
	const bool carrier_pair = pass.source_amplitudes[0] != Q<31>{} && pass.source_amplitudes[1] != Q<31>{}
	                          && c.carrier_feedback[0] != Q<31>{} && c.carrier_feedback[1] != Q<31>{};
	if (carrier_pair) {
		std::array<FeedbackOperator, 2> carriers{};
		for (int32_t s = 0; s < instruments::classic::types::kNumSources; s++) {
			const instruments::classic::audio::sources::SlotPhase& carrier = block.parts[u].slots[s];
			carriers[s] = {.phase = carrier.osc_pos,
			               .increment = phase_increments[s],
			               .amplitude = pass.source_amplitudes_now[s],
			               .amplitude_increment = pass.source_amplitude_increments[s],
			               .feedback_amount = c.carrier_feedback[s],
			               .feedback_value = carrier.carrier_feedback};
		}
		if (modulated) {
			render_carrier_pair_with_feedback<true>(fm_osc_buffer, num_samples, block.spare_buffers[2], carriers);
		}
		else {
			render_carrier_pair_with_feedback<false>(fm_osc_buffer, num_samples, nullptr, carriers);
		}
		for (int32_t s = 0; s < instruments::classic::types::kNumSources; s++) {
			instruments::classic::audio::sources::SlotPhase& carrier = block.parts[u].slots[s];
			carrier.osc_pos = carriers[s].phase;
			carrier.carrier_feedback = carriers[s].feedback_value;
		}
	}

	// The carriers: frequency-modulated by the modulators, else plain sines
	for (int32_t s = 0; s < instruments::classic::types::kNumSources && !carrier_pair; s++) {
		if (pass.source_amplitudes[s] == Q<31>{}) {
			continue;
		}
		instruments::classic::audio::sources::SlotPhase& carrier = block.parts[u].slots[s];
		if (modulated) {
			// The carriers render into their own buffer, modulated by the modulators'
			// NOLINTNEXTLINE(readability-suspicious-call-argument)
			render_fm_with_feedback_add(fm_osc_buffer, num_samples, block.spare_buffers[2], &carrier.osc_pos,
			                            pass.source_amplitudes_now[s], phase_increments[s], c.carrier_feedback[s],
			                            &carrier.carrier_feedback, pass.source_amplitude_increments[s]);
		}
		else {
			render_sine_wave_with_feedback(fm_osc_buffer, num_samples, &carrier.osc_pos, pass.source_amplitudes_now[s],
			                               phase_increments[s], c.carrier_feedback[s], &carrier.carrier_feedback, true,
			                               pass.source_amplitude_increments[s]);
		}
	}

	if (c.stereo_unison) {
		// Pan this part's carriers into the stereo buffer
		const dsp::fixed::PanAmplitudes pan = dsp::fixed::pan_amplitudes(block.config->voicing.unison.pans[u]);
		add_panned_block(osc_buffer, fm_osc_buffer, num_samples, pan);
	}
}

void FMEngine::render_sine_wave_with_feedback(Q<31>* buffer_start, int32_t num_samples, UQ<32>* phase, Q<31> amplitude,
                                              UQ<32> phase_increment, Q<31> feedback_amount, Q<31>* last_feedback_value,
                                              bool add, Q<31> amplitude_increment) {

	UQ<32> phase_now = *phase;
	*phase = dsp::advanced(*phase, phase_increment, static_cast<uint32_t>(num_samples));

	if (feedback_amount != Q<31>{}) {
		FeedbackOperator op{.phase = phase_now,
		                    .increment = phase_increment,
		                    .amplitude = amplitude,
		                    .amplitude_increment = amplitude_increment,
		                    .feedback_amount = feedback_amount,
		                    .feedback_value = *last_feedback_value};
		if (add) {
			render_operator_with_feedback<false, true>(buffer_start, num_samples, nullptr, op);
		}
		else {
			render_operator_with_feedback<false, false>(buffer_start, num_samples, nullptr, op);
		}
		*last_feedback_value = op.feedback_value;
	}
	else {
		render_sine_wave(buffer_start, num_samples, phase_now, amplitude, phase_increment, add, amplitude_increment);
	}
}

void FMEngine::render_sine_wave(Q<31>* buffer_start, int32_t num_samples, UQ<32> phase_now, Q<31> amplitude,
                                UQ<32> phase_increment, bool add, Q<31> amplitude_increment) {
	if (add) {
		sine_wave<true>(buffer_start, num_samples, phase_now, amplitude, phase_increment, amplitude_increment);
	}
	else {
		sine_wave<false>(buffer_start, num_samples, phase_now, amplitude, phase_increment, amplitude_increment);
	}
}

void FMEngine::render_fm_with_feedback(Q<31>* buffer_start, int32_t num_samples, UQ<32>* phase, Q<31> amplitude,
                                       UQ<32> phase_increment, Q<31> feedback_amount, Q<31>* last_feedback_value,
                                       Q<31> amplitude_increment) {

	UQ<32> phase_now = *phase;
	*phase = dsp::advanced(*phase, phase_increment, static_cast<uint32_t>(num_samples));

	if (feedback_amount != Q<31>{}) {
		FeedbackOperator op{.phase = phase_now,
		                    .increment = phase_increment,
		                    .amplitude = amplitude,
		                    .amplitude_increment = amplitude_increment,
		                    .feedback_amount = feedback_amount,
		                    .feedback_value = *last_feedback_value};
		// In place: each sample's modulation is read before its product is written over it
		render_operator_with_feedback<true, false>(buffer_start, num_samples, buffer_start, op);
		*last_feedback_value = op.feedback_value;
	}
	else {
		Q<31> amplitude_now = amplitude;
		Q<31>* this_sample = buffer_start;
		Q<31>* buffer_end = buffer_start + num_samples;
		do {
			amplitude_now = add_wrap(amplitude_now, amplitude_increment);
			phase_now = add_wrap(phase_now, phase_increment);
			const Q<31> fm_value = dsp::fixed::sine_fm_operator(phase_now, phase_shift(*this_sample));
			*this_sample = scaled(fm_value, amplitude_now);
		} while (++this_sample != buffer_end);
	}
}

void FMEngine::render_fm_with_feedback_add(Q<31>* buffer_start, int32_t num_samples, const Q<31>* fm_buffer,
                                           UQ<32>* phase, Q<31> amplitude, UQ<32> phase_increment,
                                           Q<31> feedback_amount, Q<31>* last_feedback_value,
                                           Q<31> amplitude_increment) {

	UQ<32> phase_now = *phase;
	*phase = dsp::advanced(*phase, phase_increment, static_cast<uint32_t>(num_samples));

	if (feedback_amount != Q<31>{}) {
		FeedbackOperator op{.phase = phase_now,
		                    .increment = phase_increment,
		                    .amplitude = amplitude,
		                    .amplitude_increment = amplitude_increment,
		                    .feedback_amount = feedback_amount,
		                    .feedback_value = *last_feedback_value};
		render_operator_with_feedback<true, true>(buffer_start, num_samples, fm_buffer, op);
		*last_feedback_value = op.feedback_value;
	}
	else {
		render_fm_add(buffer_start, num_samples, fm_buffer, phase_now, amplitude, phase_increment, amplitude_increment);
	}
}

void FMEngine::render_fm_add(Q<31>* buffer_start, int32_t num_samples, const Q<31>* fm_buffer, UQ<32> phase_now,
                             Q<31> amplitude, UQ<32> phase_increment, Q<31> amplitude_increment) {
	Q<31> amplitude_now = amplitude;
	Q<31>* this_sample = buffer_start;
	Q<31>* buffer_end = buffer_start + num_samples;
	const Q<31>* fm_sample = fm_buffer;
	Q<31>* buffer_pre_end = buffer_end - 4;

	// The carrier's phases on the core, one sample apart, starting a sample on; each lane adds its modulator's word,
	// its 24-bit units moved up to the carrier's 32. The core works the phases out and looks up the entries; NEON only
	// interpolates.
	uint32_t phase_word = phase_now.raw();
	const uint32_t increment_word = phase_increment.raw();

	if (amplitude_increment != Q<31>{}) {
		RampLanes ramp{amplitude_now, amplitude_increment};
		while (true) {
			const QVec<31> sine_value_vector =
			    sine_of_core_phases(phase_word + increment_word + (phase_shift(fm_sample[0]) << 8),
				                    phase_word + (2 * increment_word) + (phase_shift(fm_sample[1]) << 8),
				                    phase_word + (3 * increment_word) + (phase_shift(fm_sample[2]) << 8),
				                    phase_word + (4 * increment_word) + (phase_shift(fm_sample[3]) << 8));

			// Rounded, as a held level is
			add_into(this_sample, mul_doubling_r_sat(ramp.next(), sine_value_vector));

			if (this_sample >= buffer_pre_end) {
				break;
			}

			this_sample += 4;
			fm_sample += 4;
			phase_word += 4 * increment_word;
		}
	}

	else {
		while (true) {
			const QVec<31> sine_value_vector =
			    sine_of_core_phases(phase_word + increment_word + (phase_shift(fm_sample[0]) << 8),
				                    phase_word + (2 * increment_word) + (phase_shift(fm_sample[1]) << 8),
				                    phase_word + (3 * increment_word) + (phase_shift(fm_sample[2]) << 8),
				                    phase_word + (4 * increment_word) + (phase_shift(fm_sample[3]) << 8));

			// A held level rounds
			add_into(this_sample, mul_doubling_r_sat(sine_value_vector, as_floor<Q<30>>(amplitude_now)));

			if (this_sample >= buffer_pre_end) {
				break;
			}

			this_sample += 4;
			fm_sample += 4;
			phase_word += 4 * increment_word;
		}
	}
}

} // namespace deluge::synth
