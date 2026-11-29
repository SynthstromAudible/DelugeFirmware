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

#include "synth/engines/fm_engine.h"
#include "arm_neon_shim.h" // NEON intrinsics (SIMDe on host) for the operator renders
#include "definitions_cxx.hpp"
#include "dsp/core/divide.h"
#include "dsp/core/fixed_point.h"
#include "dsp/core/fixed_point_neon.h"
#include "dsp/core/phasor.h"
#include "dsp/core/stereo_sample.h"
#include "dsp/fixed/osc/sine.h" // deluge::dsp::fixed::sine / sine_fm_operator
#include "dsp/fixed/vca/pan.h"
#include "synth/engines/pitch.h"
#include "synth/sources/va/va_shapes.h" // va_shape::initial_phase_for_zero
#include "synth/voice/sound_config.h"
#include "util/lookuptables/lookuptables.h" // noteFrequencyTable
#include <algorithm>
#include <utility>

using namespace deluge;

namespace deluge::synth {

namespace {
using dsp::Q;
using dsp::QVec;
using dsp::UQ;

/// @brief Four lanes of @p phase stepped by @p increment, one to four samples on: the sine's NEON steps the words.
[[gnu::always_inline]] inline Argon<uint32_t> phase_lanes(UQ<32> phase, UQ<32> increment) {
	return Argon<uint32_t>{phase.raw()}.MultiplyAdd(uint32x4_t{1, 2, 3, 4}, increment.raw());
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

/// @brief Four lanes of the ramping amplitude, each read at Q30 (halved), so the doubling multiply gives the high word.
[[gnu::always_inline]] inline QVec<30> ramp_lanes(Q<31>& amplitude_now, Q<31> amplitude_increment) {
	int32x4_t lanes;
	for (int32_t i = 0; i < 4; i++) {
		amplitude_now = add_wrap(amplitude_now, amplitude_increment);
		// Raw: the lanes are set one by one as words
		lanes[i] = as_floor<Q<30>>(amplitude_now).raw();
	}
	return QVec<30>::from_raw(lanes);
}

/// @brief Four operator products as their buffer holds them (@ref buffer_sample).
[[gnu::always_inline]] inline QVec<31> buffer_samples(QVec<30> products) {
	return dsp::reinterpret_bits<QVec<31>>(products);
}

/// @brief The sine of four phases: dsp::fixed::sine gives its Q31 words.
[[gnu::always_inline]] inline QVec<31> sine_lanes(Argon<uint32_t> phases) {
	return QVec<31>::from_raw(dsp::fixed::sine(phases));
}

/// @brief @p result added into the buffer's four samples at @p sample, wrapping.
[[gnu::always_inline]] inline void add_into(Q<31>* sample, QVec<30> result) {
	buffer_samples(add_wrap(dsp::reinterpret_bits<QVec<30>>(QVec<31>::load(sample)), result)).store(sample);
}
} // namespace

bool FMEngine::note_on(const EngineNote& note) {
	if (!SlotEngine::note_on(note)) {
		return false;
	}
	const int32_t num_unison = note.config->voicing.unison.count;
	const bool reset = note.reset;
	const uint32_t initial_phase = va_shape::initial_phase_for_zero(OscType::SINE);
	for (int32_t u = 0; u < num_unison; u++) {
		for (int32_t m = 0; m < kNumModulators; m++) {
			const uint32_t retrigger_phase = note.config->engine.modulators[m].retrigger_phase;
			if (retrigger_phase != kFreeRunningPhase) {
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
	for (int32_t m = 0; m < kNumModulators; m++) {
		modulator_phase_[u][m] = UQ<32>::from_raw(noise.next()); // a random word, a random phase
	}
}

void FMEngine::calculate_phase_increments(const EngineNote& note) {
	SlotEngine::calculate_phase_increments(note);

	const SoundConfig& config = *note.config;
	const int32_t note_code_with_master_transpose = note.note_code + config.voicing.transpose;
	const std::array<bool, kNumModulators>& modulator_audible = note.setup->modulator_audible;
	for (int32_t m = 0; m < kNumModulators; m++) {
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

void FMEngine::set_levels(std::span<const Q<31>, kNumModulators> modulator_volume) {
	std::ranges::copy(modulator_volume, modulator_amplitude_last_time_.begin());
}

EngineRenderResult FMEngine::render(const EngineBlock& block) {
	const FmControls& c = block.fm();
	const bool stereo_unison = c.stereo_unison;

	// FM renders no noise
	std::fill_n(block.osc_buffer, (stereo_unison ? 2 : 1) * block.num_samples, Q<31>{});

	Pass pass = begin(block);

	// The unison parts ascend in frequency, so a carrier too high in one is too high in the rest: its amplitude is
	// knocked to 0 for them all
	for (int32_t u = 0; u < block.config->voicing.unison.count; u++) {
		const std::array<UQ<32>, kNumSources> phase_increments = carrier_increments(block, u, pass);
		render_unison_part(block, u, phase_increments, pass);
	}

	// The source levels every engine keeps current: the carriers' (0 where too high) and the wavetable indexes
	block.levels->amplitudes_last_time = pass.source_amplitudes;
	for (int32_t s = 0; s < kNumSources; s++) {
		block.levels->wave_indexes_last_time[s] = c.wave_index[s];
	}
	// osc_buffer is always a stereo buffer when the unison is spread
	return EngineRenderResult{.did_stereo_buffer = stereo_unison};
}

FMEngine::Pass FMEngine::begin(const EngineBlock& block) const {
	const FmControls& c = block.fm();
	SourceLevels& levels = *block.levels;
	const int32_t num_samples = block.num_samples;
	Pass pass;

	// Each carrier's amplitude, with the voice's worked in: no multiplication per sample at the end. Clipped below
	// "4" in the oscillators' terms.
	for (int32_t s = 0; s < kNumSources; s++) {
		// The product's word, Q30, is the carrier's level as the operators take it
		pass.source_amplitudes[s] = dsp::reinterpret_bits<Q<31>>(
		    clamp_high(mul(c.carrier_volume[s], c.overall_osc_amplitude), scale_shr_floor<4>(Q<30>::max())));
	}

	// A new filter gain, or a slow attack on the first block, jumps to the new levels rather than ramping to them
	const bool hold = c.first_render ? (c.env0_attack > 245632) : (levels.filter_gain_last_time != c.filter_gain);
	if (hold) {
		levels.amplitudes_last_time = pass.source_amplitudes;
	}
	for (int32_t s = 0; s < kNumSources; s++) {
		// Raw: the increment is an integer division of the levels' difference
		pass.source_amplitude_increments[s] = Q<31>::from_raw(dsp::divide_by_small(
		    static_cast<int32_t>(pass.source_amplitudes[s].raw() - levels.amplitudes_last_time[s].raw()), num_samples));
	}
	levels.filter_gain_last_time = c.filter_gain;

	// Whether each modulator sounds this block
	for (int32_t m = 0; m < kNumModulators; m++) {
		const Q<31> last = modulator_amplitude_last_time_[m];
		pass.modulators_active[m] = (c.modulator_volume[m] != Q<31>{} || last != Q<31>{});
		if (pass.modulators_active[m]) {
			// Raw: the increment is an integer division of the levels' difference
			pass.modulator_amplitude_increments[m] = Q<31>::from_raw(
			    dsp::divide_by_small(static_cast<int32_t>(c.modulator_volume[m].raw() - last.raw()), num_samples));
		}
	}

	pass.source_amplitudes_now = levels.amplitudes_last_time;
	return pass;
}

std::array<UQ<32>, kNumSources> FMEngine::carrier_increments(const EngineBlock& block, int32_t u, Pass& pass) {
	const FmControls& c = block.fm();
	std::array<UQ<32>, kNumSources> phase_increments{};
	for (int32_t s = 0; s < kNumSources; s++) {
		phase_increments[s] = block.parts[u].slots[s].phase_increment_stored_value;
		const bool too_high =
		    (c.overall_pitch_adjust != Q<24>::one() && !adjust_pitch(phase_increments[s], c.overall_pitch_adjust));
		if (too_high) {
			pass.source_amplitudes[s] = Q<31>{};
		}
	}
	for (int32_t s = 0; s < kNumSources; s++) {
		if (!adjust_pitch(phase_increments[s], c.carrier_pitch_adjust[s])) {
			pass.source_amplitudes[s] = Q<31>{};
		}
	}
	return phase_increments;
}

std::array<UQ<32>, kNumModulators> FMEngine::modulator_increments(const EngineBlock& block, int32_t u,
                                                                  Pass& pass) const {
	const FmControls& c = block.fm();
	std::array<UQ<32>, kNumModulators> increments{};
	for (int32_t m = 0; m < kNumModulators; m++) {
		increments[m] = modulator_phase_increment_[u][m];
		if (increments[m] == kInactive) {
			pass.modulators_active[m] = false;
		}
	}
	if (c.overall_pitch_adjust != Q<24>::one()) {
		for (int32_t m = 0; m < kNumModulators; m++) {
			if (pass.modulators_active[m] && !adjust_pitch(increments[m], c.overall_pitch_adjust)) {
				pass.modulators_active[m] = false;
			}
		}
	}
	for (int32_t m = 0; m < kNumModulators; m++) {
		if (pass.modulators_active[m] && !adjust_pitch(increments[m], c.modulator_pitch_adjust[m])) {
			pass.modulators_active[m] = false;
		}
	}
	return increments;
}

bool FMEngine::render_modulators(const EngineBlock& block, int32_t u,
                                 std::span<const UQ<32>, kNumModulators> increments, const Pass& pass) {
	const FmControls& c = block.fm();
	const int32_t num_samples = block.num_samples;
	Q<31>* const modulator_scratch = block.spare_buffers[2];
	const std::array<bool, kNumModulators>& active = pass.modulators_active;

	// Modulator 1 into a silent modulator 0 sounds nothing
	const bool into_silent_modulator = block.config->engine.modulator1_to_modulator0 && !active[0];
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

void FMEngine::render_unison_part(const EngineBlock& block, int32_t u,
                                  std::span<const UQ<32>, kNumSources> phase_increments, Pass& pass) {
	const FmControls& c = block.fm();
	const int32_t num_samples = block.num_samples;
	Q<31>* const osc_buffer = block.osc_buffer;

	// The modulators' increments, with the overall and their own pitch adjust; one too high stops sounding, which
	// holds for the higher parts after this one
	const std::array<UQ<32>, kNumModulators> increments = modulator_increments(block, u, pass);

	Q<31>* fm_osc_buffer = osc_buffer;
	if (c.stereo_unison) {
		// buffer 0-1: stereo output, 2: modulators, 3: per-unison carriers
		fm_osc_buffer = block.spare_buffers[3];
		std::fill_n(fm_osc_buffer, num_samples, Q<31>{});
	}

	const bool modulated = render_modulators(block, u, increments, pass);

	// The carriers: frequency-modulated by the modulators, else plain sines
	for (int32_t s = 0; s < kNumSources; s++) {
		if (pass.source_amplitudes[s] == Q<31>{}) {
			continue;
		}
		SlotPhase& carrier = block.parts[u].slots[s];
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
		for (int32_t i = 0; i < num_samples; i++) {
			add_panned(&osc_buffer[i << 1], fm_osc_buffer[i], pan.left, pan.right);
		}
	}
}

void FMEngine::render_sine_wave_with_feedback(Q<31>* buffer_start, int32_t num_samples, UQ<32>* phase, Q<31> amplitude,
                                              UQ<32> phase_increment, Q<31> feedback_amount, Q<31>* last_feedback_value,
                                              bool add, Q<31> amplitude_increment) {

	UQ<32> phase_now = *phase;
	*phase = dsp::advanced(*phase, phase_increment, static_cast<uint32_t>(num_samples));

	if (feedback_amount != Q<31>{}) {
		Q<31> amplitude_now = amplitude;
		Q<31>* this_sample = buffer_start;
		Q<31> feedback_value = *last_feedback_value;
		Q<31>* buffer_end = buffer_start + num_samples;
		do {
			amplitude_now = add_wrap(amplitude_now, amplitude_increment);
			const Q<30> feedback = feedback_modulation(feedback_value, feedback_amount);

			phase_now = add_wrap(phase_now, phase_increment);
			feedback_value = dsp::fixed::sine_fm_operator(phase_now, phase_shift(feedback));

			*this_sample =
			    add ? accumulated(*this_sample, feedback_value, amplitude_now) : scaled(feedback_value, amplitude_now);
		} while (++this_sample != buffer_end);

		*last_feedback_value = feedback_value;
	}
	else {
		render_sine_wave(buffer_start, num_samples, phase_now, amplitude, phase_increment, add, amplitude_increment);
	}
}

void FMEngine::render_sine_wave(Q<31>* buffer_start, int32_t num_samples, UQ<32> phase_now, Q<31> amplitude,
                                UQ<32> phase_increment, bool add, Q<31> amplitude_increment) {
	Q<31> amplitude_now = amplitude;
	Q<31>* this_sample = buffer_start;
	Q<31>* buffer_end = buffer_start + num_samples;

	if (amplitude_increment != Q<31>{}) {
		do {
			const Argon<uint32_t> phase_vector = phase_lanes(phase_now, phase_increment);
			phase_now = dsp::advanced(phase_now, phase_increment, 4);
			const QVec<31> sine_value_vector = sine_lanes(phase_vector);

			// Rounded, as a held level is
			const QVec<30> result =
			    mul_doubling_r_sat(ramp_lanes(amplitude_now, amplitude_increment), sine_value_vector);
			if (add) {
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
			const QVec<31> sine_value_vector = sine_lanes(phase_vector);
			// A held level rounds
			const QVec<30> result = mul_doubling_r_sat(sine_value_vector, as_floor<Q<30>>(amplitude_now));
			if (add) {
				add_into(this_sample, result);
			}
			else {
				buffer_samples(result).store(this_sample);
			}

			this_sample += 4;
		} while (this_sample < buffer_end);
	}
}

void FMEngine::render_fm_with_feedback(Q<31>* buffer_start, int32_t num_samples, UQ<32>* phase, Q<31> amplitude,
                                       UQ<32> phase_increment, Q<31> feedback_amount, Q<31>* last_feedback_value,
                                       Q<31> amplitude_increment) {

	UQ<32> phase_now = *phase;
	*phase = dsp::advanced(*phase, phase_increment, static_cast<uint32_t>(num_samples));

	if (feedback_amount != Q<31>{}) {
		Q<31> amplitude_now = amplitude;
		Q<31>* this_sample = buffer_start;
		Q<31>* buffer_end = buffer_start + num_samples;

		Q<31> feedback_value = *last_feedback_value;
		do {
			amplitude_now = add_wrap(amplitude_now, amplitude_increment);

			const Q<30> feedback = feedback_modulation(feedback_value, feedback_amount);

			phase_now = add_wrap(phase_now, phase_increment);
			feedback_value = dsp::fixed::sine_fm_operator(phase_now, phase_shift(*this_sample, feedback));
			*this_sample = scaled(feedback_value, amplitude_now);
		} while (++this_sample != buffer_end);

		*last_feedback_value = feedback_value;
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
		Q<31> amplitude_now = amplitude;
		Q<31>* this_sample = buffer_start;
		const Q<31>* fm_sample = fm_buffer;
		Q<31>* buffer_end = buffer_start + num_samples;

		Q<31> feedback_value = *last_feedback_value;
		do {
			amplitude_now = add_wrap(amplitude_now, amplitude_increment);

			const Q<30> feedback = feedback_modulation(feedback_value, feedback_amount);

			phase_now = add_wrap(phase_now, phase_increment);
			feedback_value = dsp::fixed::sine_fm_operator(phase_now, phase_shift(*(fm_sample++), feedback));
			*this_sample = accumulated(*this_sample, feedback_value, amplitude_now);
		} while (++this_sample != buffer_end);

		*last_feedback_value = feedback_value;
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

	// The four lanes' phases, one sample apart, starting a sample on
	dsp::UQVec<32> phase_vector = dsp::UQVec<32>::from_raw(phase_lanes(phase_now, phase_increment));
	const auto phase_increment_vector = dsp::UQVec<32>::splat(scale_shl_wrap<2>(phase_increment));

	if (amplitude_increment != Q<31>{}) {
		while (true) {
			// The modulators' words are the phase modulation, its 24-bit units moved up to the carrier's 32
			uint32x4_t phase_shift = vreinterpretq_u32_s32(QVec<31>::load(fm_sample).raw());
			const QVec<31> sine_value_vector =
			    sine_lanes(Argon<uint32_t>{phase_vector.raw()} + (Argon<uint32_t>{phase_shift} << 8));

			// Rounded, as a held level is
			add_into(this_sample,
			         mul_doubling_r_sat(ramp_lanes(amplitude_now, amplitude_increment), sine_value_vector));

			if (this_sample >= buffer_pre_end) {
				break;
			}

			this_sample += 4;
			fm_sample += 4;
			phase_vector = add_wrap(phase_vector, phase_increment_vector);
		}
	}

	else {
		while (true) {
			// The modulators' words are the phase modulation, its 24-bit units moved up to the carrier's 32
			uint32x4_t phase_shift = vreinterpretq_u32_s32(QVec<31>::load(fm_sample).raw());
			const QVec<31> sine_value_vector =
			    sine_lanes(Argon<uint32_t>{phase_vector.raw()} + (Argon<uint32_t>{phase_shift} << 8));

			// A held level rounds
			add_into(this_sample, mul_doubling_r_sat(sine_value_vector, as_floor<Q<30>>(amplitude_now)));

			if (this_sample >= buffer_pre_end) {
				break;
			}

			this_sample += 4;
			fm_sample += 4;
			phase_vector = add_wrap(phase_vector, phase_increment_vector);
		}
	}
}

} // namespace deluge::synth
