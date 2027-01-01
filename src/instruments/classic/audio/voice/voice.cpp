/*
 * Copyright © 2014-2023 Synthstrom Audible Limited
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

#include "instruments/classic/audio/voice/voice.h"

#include "effects/saturation.h"
import deluge.instruments.classic.audio.controls;
import deluge.instruments.classic.audio.engine_table;
#include "instruments/classic/audio/matrix/matrix_block.h"
#include "instruments/classic/audio/matrix/param_format.h"
#include "instruments/classic/audio/matrix/program.h"
#include "instruments/classic/audio/modulation/patch_routing.h"
import deluge.instruments.classic.audio.backend;
import deluge.instruments.classic.audio.modulation;
import deluge.instruments.classic.audio.sources;
import deluge.instruments.classic.audio.ports;
import deluge.instruments.classic.audio.voicing;
#include "instruments/classic/audio/voice/voice_inputs.h"
#include "modulation/params/param.h"
#include "plugin/types/sync.h"
#include "plugin/types/voice_priority.h"
#include "util/lookuptables/lookuptables.h"

import std.compat;
import deluge.dsp.core;
import deluge.dsp.drivers;
import deluge.dsp.fixed.noise;
import deluge.dsp.fixed.vca;
import deluge.dsp.fixed.sample_format;
import deluge.dsp.fixed.interpolation;
import deluge.dsp.fixed.curves;
import deluge.dsp.fixed.shaping;
import deluge.synth.engine;
import deluge.synth.voice;
import deluge.instruments.classic.types;
import deluge.instruments.classic.state;
import deluge.instruments.classic.patch;

using namespace deluge;
using deluge::dsp::fixed::get_decay4;
namespace params = deluge::modulation::params;

namespace deluge::synth {

using dsp::StereoSample;

namespace {
constexpr int32_t kQ31Max = std::numeric_limits<int32_t>::max();
constexpr int32_t kQ31Min = std::numeric_limits<int32_t>::min();
/// The bits of a priority rating that rank voices in one envelope stage by when they entered it.
constexpr uint32_t kTimeEnteredMask = 0x00FFFFFF;

using deluge::dsp::Q;
using deluge::dsp::UQ;
using deluge::instruments::classic::audio::modulation::AttackStart;
using deluge::instruments::classic::audio::modulation::EnvelopeParams;
using deluge::instruments::classic::audio::modulation::EnvelopeStage;
using deluge::instruments::classic::audio::modulation::HasSustain;
using deluge::instruments::classic::audio::modulation::kEnvelopeStageCount;
using deluge::instruments::classic::audio::modulation::ReleaseFrom;

/// A rate param's or a rate contract's word as an envelope rate (stages a sample, UQ9.23).
[[nodiscard]] UQ<23> envelope_rate(uint32_t word) {
	return UQ<23>::from_raw(word); // Raw: the param's word is the rate
}

} // namespace

int32_t Voice::combine_expression_values(int32_t synth_level_value, int32_t expression_dimension) const {
	int32_t voice_level_value = this->local_expression_source_values_before_smoothing_[expression_dimension];
	// The two Q31 values' halves summed and saturate-doubled: their sum within 2 LSBs, saturating at 2^31 − 2. The
	// expression values are the source values' words
	return add_halves_sat(Q<31>::from_raw(synth_level_value), Q<31>::from_raw(voice_level_value)).raw();
}

Voice::Voice() = default;

// Returns false if the note cannot play and the voice must be unassigned again
bool Voice::note_on(const deluge::synth::NoteSetup& setup,
                    const instruments::classic::audio::voicing::SoundConfig& config,
                    const deluge::synth::NoteOnEvent& event, deluge::synth::VoiceClock clock, size_t num_active_voices,
                    dsp::fixed::Cong& noise) {
	noise_ = &noise;
	input_characteristics_[std::to_underlying(instruments::classic::types::MidiCharacteristic::Note)] =
	    event.note_before_arp;
	input_characteristics_[std::to_underlying(instruments::classic::types::MidiCharacteristic::Channel)] =
	    event.midi_channel;
	note_code_after_arpeggiation_ = event.note_after_arp;
	override_amplitude_envelope_release_rate_.reset();

	if (event.note_after_arp >= 128) {
		params_.source_values[std::to_underlying(instruments::classic::patch::PatchSource::Note)] = kQ31Max;
	}
	else if (event.note_after_arp <= 0) {
		params_.source_values[std::to_underlying(instruments::classic::patch::PatchSource::Note)] = kQ31Min;
	}
	else {
		params_.source_values[std::to_underlying(instruments::classic::patch::PatchSource::Note)] =
		    (event.note_after_arp - 64) * 33554432;
	}

	// Setup and render local LFO
	// The source values are Q31 words
	params_.source_values[std::to_underlying(instruments::classic::patch::PatchSource::LfoLocal1)] =
	    lfo2_.note_on(config.lfos[instruments::classic::types::kLfo2].shape, *noise_).raw();
	params_.source_values[std::to_underlying(instruments::classic::patch::PatchSource::LfoLocal2)] =
	    lfo4_.note_on(config.lfos[instruments::classic::types::kLfo4].shape, *noise_).raw();

	// Setup some sources which won't change for the duration of this note
	params_.source_values[std::to_underlying(instruments::classic::patch::PatchSource::Velocity)] =
	    (event.velocity == 128) ? kQ31Max : (static_cast<int32_t>(event.velocity) - 64) * 33554432;

	// "Random" source
	params_.source_values[std::to_underlying(instruments::classic::patch::PatchSource::Random)] = next_noise();

	for (int32_t m = 0; m < instruments::classic::types::kNumExpressionDimensions; m++) {
		local_expression_source_values_before_smoothing_[m] = event.mpe[m] << 16;
		params_.source_values[std::to_underlying(instruments::classic::patch::PatchSource::X) + m] =
		    combine_expression_values(setup.monophonic_expression[m], m);
	}

	if (event.reset_envelopes) {
		source_levels_.amplitudes_last_time.fill(Q<31>{});
		engines_.fm().reset_levels();
		overall_osc_amplitude_last_time_ = Q<31>{};
		done_first_render_ = false;
		filter_set_.reset();

		output_saturation_.reset();
	}

	if (setup.porta) [[unlikely]] {
		setup_porta(setup.last_note_code);
	}
	else {
		porta_envelope_pos_ = instruments::classic::audio::backend::kNoPorta;
	}

	// Patch all sources to exclusive params, to give them an initial value. Exclusive params (params with just 1
	// source) aren't continuously recalculated, so they need that initial value. Remember, calculating that initial
	// value also takes into account the "preset value". This probably isn't strictly necessary for sources which we
	// know will be constantly changing, because that would make patching constantly calculate too. But that's only
	// really the envelopes, plus the LFOs (just the local one?) if they're not square
	std::ranges::copy(setup.global_source_values, std::begin(params_.source_values));
	Evaluator::run_initial(matrix_pass(), setup.initial_patching);

	// Setup and render envelopes - again. Because they're local params (since mid-late 2017), we really need to render
	// them *after* initial patching is performed.
	for (int32_t e = 0; e < instruments::classic::types::kNumEnvelopes; e++) {
		const int32_t attack =
		    matrix::param_value_at<params::LOCAL_ENV_0_ATTACK, instruments::classic::types::kNumEnvelopes>(
		        params_.param_final_values, e);
		const Q<31> sustain =
		    matrix::param_value_at<params::LOCAL_ENV_0_SUSTAIN, instruments::classic::types::kNumEnvelopes>(
		        params_.param_final_values, e);
		const bool directly_to_decay =
		    (attack > instruments::classic::state::kInstantAttack); // Skip a (near-)instant attack straight to decay.
		// The source values are Q31 words
		const auto out = envelopes_[e].start({
		    .attack = directly_to_decay ? AttackStart::SkipToDecay : AttackStart::Attack,
		    .sustain = sustain,
		    .shape = config.envelopes[e],
		});
		params_.source_values[std::to_underlying(instruments::classic::patch::PatchSource::Envelope0) + e] =
		    out.level.raw();
		if (e == 0) {
			mark_envelope0(out.change);
		}
		envelope_sources_unpatched_ |= 1U
		                               << (std::to_underlying(instruments::classic::patch::PatchSource::Envelope0) + e);
	}
	stamp_envelope0_stage_entry(clock);

	if (event.reset_envelopes) {
		for (int32_t s = 0; s < instruments::classic::types::kNumSources; s++) {
			source_levels_.wave_indexes_last_time[s] = params_.param_final_values[params::LOCAL_OSC_A_WAVE_INDEX + s];
		}
	}

	// The engine marks each source active where it can sound, works out the phase increments and starts the sources
	const instruments::classic::audio::backend::EngineNote note{
	    .parts = unison_parts,
	    .setup = &setup,
	    .config = &config,
	    .note_code = note_code_after_arpeggiation_,
	    .velocity = event.velocity,
	    .samples_late = event.samples_late,
	    .priority_rating = static_cast<int32_t>(priority_rating(config.voicing.priority, num_active_voices)),
	    .reset = event.reset_envelopes,
	    .noise = noise_,
	};
	if (!engines_.for_mode(config.engine.mode).note_on(note)) {
		return false;
	}

	previously_ignored_note_off_ = false;
	expression_sources_currently_smoothing_.reset();
	source_levels_.filter_gain_last_time = Q<28>{};

	return true;
}

void Voice::expression_event_immediate(int32_t monophonic_value, int32_t voice_level_value, int32_t s) {
	const int32_t expression_dimension = s - std::to_underlying(instruments::classic::patch::PatchSource::X);
	local_expression_source_values_before_smoothing_[expression_dimension] = voice_level_value;
	expression_sources_final_value_changed_[expression_dimension] = true;

	params_.source_values[s] = combine_expression_values(monophonic_value, expression_dimension);
}

void Voice::expression_event_smooth(int32_t new_value, int32_t s) {
	const int32_t expression_dimension = s - std::to_underlying(instruments::classic::patch::PatchSource::X);
	local_expression_source_values_before_smoothing_[expression_dimension] = new_value;
	expression_sources_currently_smoothing_[expression_dimension] = true;
}

void Voice::change_note(const deluge::synth::NoteSetup& setup,
                        const instruments::classic::audio::voicing::SoundConfig& config,
                        int32_t note_before_arpeggiation, int32_t note_after_arpeggiation, int32_t midi_channel,
                        std::span<const int16_t, instruments::classic::types::kNumExpressionDimensions> mpe) {
	input_characteristics_[std::to_underlying(instruments::classic::types::MidiCharacteristic::Note)] =
	    note_before_arpeggiation;
	input_characteristics_[std::to_underlying(instruments::classic::types::MidiCharacteristic::Channel)] = midi_channel;
	note_code_after_arpeggiation_ = note_after_arpeggiation;

	// We definitely want to go to these values smoothly. Probably wish it was even smoother... Actually nah this sounds
	// / feels great!
	for (int32_t m = 0; m < instruments::classic::types::kNumExpressionDimensions; m++) {
		local_expression_source_values_before_smoothing_[m] = mpe[m] << 16;
		// TODO: what if there's just channel aftertouch, and it's still held down...
	}
	expression_sources_currently_smoothing_ = 0b111;

	if (setup.porta) {
		setup_porta(setup.last_note_code);
	}

	calculate_phase_increments(setup, config);
}

void Voice::setup_porta(int32_t last_note_code) {
	porta_envelope_pos_ = 0;
	int32_t semitone_adjustment = last_note_code - note_code_after_arpeggiation_;

	// Two notes can be more than 120 semitones apart, and a signed % would then give a negative table index
	int32_t note_within_octave = static_cast<uint16_t>(semitone_adjustment + 240) % 12;
	int32_t octave = static_cast<uint16_t>(semitone_adjustment + 240) / 12 - 10;

	int32_t phase_increment = noteIntervalTable[note_within_octave];

	int32_t shift_right_amount = 16 - octave;
	if (shift_right_amount >= 0) {
		phase_increment >>= shift_right_amount;
	}
	else {
		phase_increment = kQ31Max;
	}

	// The interval table's word is the pitch factor at Q24 (2^24 unison); the depth is it less one
	porta_envelope_max_amplitude_ = sub_wrap(Q<24>::from_raw(phase_increment), Q<24>::one());
}

void Voice::bind_dx7(int32_t u, instruments::classic::audio::ports::DxVoicePort* port) {
	engines_.of<instruments::classic::audio::engine_table::Dx7Row>().bind(u, port);
}

void Voice::dx7_op_levels(instruments::classic::types::SynthMode mode, std::span<float, 6> out) {
	const instruments::classic::audio::ports::DxVoicePort* port = nullptr;
	if (mode == instruments::classic::types::SynthMode::Dx7) {
		port = engines_.of<instruments::classic::audio::engine_table::Dx7Row>().port(0);
	}
	else if (instruments::classic::audio::backend::Source* source =
	             unison_parts[0].slots[0].source_for(instruments::classic::types::OscType::Dx7);
	         source != nullptr) {
		port = static_cast<instruments::classic::audio::sources::DX7Source*>(source)->port();
	}
	if (port == nullptr) {
		std::ranges::fill(out, std::numeric_limits<float>::quiet_NaN());
		return;
	}
	port->op_levels(out);
}

float Voice::sample_play_fraction() {
	// A slot playing a sample plays it through its sample source
	instruments::classic::audio::sources::SourceSlot& slot = unison_parts[0].slots[0];
	const instruments::classic::audio::ports::SamplePlaybackPort* port =
	    slot.source_for(instruments::classic::types::OscType::Sample) != nullptr ? slot.sample().port() : nullptr;
	return port != nullptr ? port->play_fraction() : std::numeric_limits<float>::quiet_NaN();
}

void Voice::randomize_osc_phases(const instruments::classic::audio::voicing::SoundConfig& config,
                                 dsp::fixed::Cong& noise) {
	noise_ = &noise;
	for (int32_t u = 0; u < config.voicing.unison.count; u++) {
		for (int32_t s = 0; s < instruments::classic::types::kNumSources; s++) {
			unison_parts[u].slots[s].osc_pos = dsp::UQ<32>::from_raw(next_noise()); // a random word, a random phase
			// TODO: we should do sample play pos, too
		}
		engines_.for_mode(config.engine.mode).randomize_part(u, *noise_);
	}
}

void Voice::calculate_phase_increments(const deluge::synth::NoteSetup& setup,
                                       const instruments::classic::audio::voicing::SoundConfig& config) {
	engines_.for_mode(config.engine.mode)
	    .calculate_phase_increments({
	        .parts = unison_parts,
	        .setup = &setup,
	        .config = &config,
	        .note_code = note_code_after_arpeggiation_,
	    });
}

void Voice::note_off(const deluge::synth::ReleaseInfo& release, bool allow_release_stage,
                     deluge::synth::VoiceClock clock) {

	// Only do it if note-offs are meant to be processed for this sound. Otherwise ignore it.
	if (release.note_tails_allowed) {

		// If no release-stage, we'll stop as soon as we can
		if (!allow_release_stage || !has_release_stage()) {
			mark_envelope0(envelopes_[0].fast_release());
		}

		// Or, do the release-stage
		else {
			mark_envelope0(envelopes_[0].key_up(static_cast<HasSustain>(release.envelope_has_sustain[0])));

			// Only start releasing envelope 2 if its release isn't at the maximum. LOCAL_ENV_1_RELEASE is a local
			// param, so it is read from the voice's own final values.
			if (matrix::param_value<params::LOCAL_ENV_1_RELEASE>(params_.param_final_values) >= 9) {
				std::ignore = envelopes_[1].key_up(static_cast<HasSustain>(release.envelope_has_sustain[1]));
			}
		}
		stamp_envelope0_stage_entry(clock);
	}

	else {
		previously_ignored_note_off_ = true;
	}

	// The parts' sources' releases: a sample's loop end, a DX7's key-up (none in FM)
	engines_.for_mode(release.synth_mode)
	    .release(unison_parts, release,
		         static_cast<int32_t>(priority_rating(release.voice_priority, release.num_active_voices)));
}

dsp::UQ<32> Voice::get_local_lfo_phase_increment(const instruments::classic::state::LfoState& config,
                                                 deluge::modulation::params::Local param,
                                                 dsp::UQ<32> synced_phase_increment) {
	if (config.sync_level == deluge::plugin::SyncLevel::None) {
		// The LFO rate params' words are phase increments (param_format.h)
		return dsp::UQ<32>::from_raw(static_cast<uint32_t>(params_.param_final_values[param]));
	}
	return synced_phase_increment;
}

// Returns false if became inactive and needs unassigning
[[gnu::hot]] bool Voice::render(const matrix::MatrixBlock& control_block,
                                const instruments::classic::audio::voicing::SoundConfig& config,
                                const instruments::classic::audio::backend::BlockValues& cfg, const VoiceBlock& block,
                                const VoiceRenderArgs& args) {
	spare_buffers_ = args.spare_buffers; // the render helpers read these
	sync_scratch_ = args.sync_scratch;
	stereo_scratch_ = args.stereo_scratch;
	noise_ = args.noise;
	dsp::Q<31>* sound_buffer = args.buffer;
	const int32_t num_samples = args.num_samples;
	const bool sound_rendering_in_stereo = args.sound_in_stereo;
	const bool applying_pan_at_voice_level = args.pan_at_voice_level;
	const Q<24> external_pitch_adjust = args.pitch_adjust;

	bool did_stereo_temp_buffer = false;

	bool unassign_voice_after = render_modulation(control_block, config, cfg, block, num_samples, args.sources_changed);

	const Q<24> overall_pitch_adjust = pitch_adjust(cfg, num_samples, external_pitch_adjust);

	// Auto-release for a play-once sample. Despite this being envelope-related, meaning we'd ideally prefer to do it
	// before patching, we can only do it after because we need to know pitch
	auto_release_if_due(config, cfg, block, overall_pitch_adjust);

	if (!done_first_render_
	    && matrix::param_value<params::LOCAL_ENV_0_ATTACK>(params_.param_final_values)
	           > instruments::classic::state::kInstantAttack) {
		engines_.fm().set_levels(modulator_volumes());
	}

	// Apply envelope 0 to volume. This takes effect as a cut only; when the envelope is at max height, volume is
	// unaffected. Important that the quadrupling saturates - otherwise, number can overflow if combining high
	// velocity patching with big LFO
	// The volume times envelope 0 made unipolar (halved, plus a half): the high word, held to 30 bits and quadrupled
	// in the volume's units, so twice the volume at the envelope's top. The source values are Q31 words
	const Q<31> envelope =
	    add_wrap(halve_floor(Q<31>::from_raw(
	                 params_.source_values[std::to_underlying(instruments::classic::patch::PatchSource::Envelope0)])),
		         dsp::q<31>(0.5));
	const Q<30> product = mul(matrix::param_value<params::LOCAL_VOLUME>(params_.param_final_values), envelope);
	// The quadrupled Q30 product's word is the voice's amplitude
	auto overall_osc_amplitude = dsp::reinterpret_bits<Q<31>>(scale_shl_wrap<2>(clamp_bits<30>(product)));

	// Prepare the filters. Level adjustment for unison happens before the filters, so the gain going in is neutral.
	// The gain they return compensates for any change in gain the filters cause; its word is Q28 (2^28 unity)
	const bool allow_oversampling = cfg.cpu_direness < 14;
	const Q<28> filter_gain = Q<28>::from_raw(filter_set_.configure(
	    // The filter set takes the gain's word
	    scale_shl_wrap<1>(config.voicing.unison.level).raw(),
	    {
	        .frequency = matrix::param_value<params::LOCAL_LPF_FREQ>(params_.param_final_values),
	        .resonance = matrix::param_value<params::LOCAL_LPF_RESONANCE>(params_.param_final_values),
	        .morph = matrix::param_value<params::LOCAL_LPF_MORPH>(params_.param_final_values),
	        .allow_oversampling = allow_oversampling,
	    },
	    cfg.low_pass,
	    {
	        .frequency = matrix::param_value<params::LOCAL_HPF_FREQ>(params_.param_final_values),
	        .resonance = matrix::param_value<params::LOCAL_HPF_RESONANCE>(params_.param_final_values),
	        .morph = matrix::param_value<params::LOCAL_HPF_MORPH>(params_.param_final_values),
	        .allow_oversampling = allow_oversampling,
	    },
	    cfg.high_pass, cfg.filter_route));

	const instruments::classic::types::SynthMode synth_mode = config.engine.mode;

	Q<31> overall_oscillator_amplitude_increment{};
	const bool first_render = !done_first_render_;

	if (synth_mode == instruments::classic::types::SynthMode::Fm) {
		// FM works the overall amplitude, compensated for unison, into each carrier's, saving a multiplication per
		// sample at the end
		// The amplitude times the unison's neutral (2^27 for one part): the rounded high word, Q30 of the amplitude's
		// units, ×8
		// The Q30 product's word is the amplitude the carriers take
		overall_osc_amplitude =
		    dsp::reinterpret_bits<Q<31>>(scale_shl_wrap<3>(mul_r(overall_osc_amplitude, config.voicing.unison.level)));
	}
	else {
		if (first_render
		    && matrix::param_value<params::LOCAL_ENV_0_ATTACK>(params_.param_final_values)
		           > instruments::classic::state::kInstantAttack) {
			overall_osc_amplitude_last_time_ = overall_osc_amplitude;
		}
		overall_oscillator_amplitude_increment =
		    dsp::ramp_step(overall_osc_amplitude_last_time_, overall_osc_amplitude, num_samples);
	}

	done_first_render_ = true;

	// whether stereo unison actually is active. if stereo is being vetoed from higher up, don't do it.
	bool stereo_unison =
	    (config.voicing.unison_spread != 0u) && config.voicing.unison.count > 1 && sound_rendering_in_stereo;

	const VoicePan pan = voice_pan(cfg, applying_pan_at_voice_level);

	// two first indicies are reserved in case we need stereo for unison spread
	dsp::Q<31>* osc_buffer = spare_buffers_[0];

	instruments::classic::audio::backend::EngineBlock engine_block{
	    .osc_buffer = osc_buffer,
	    .num_samples = num_samples,
	    .parts = unison_parts,
	    .levels = &source_levels_,
	    .config = &config,
	    .values = &cfg,
	    .voice_block = &block,
	    .spare_buffers = spare_buffers_,
	    .sync_scratch = sync_scratch_,
	    .stereo_scratch = stereo_scratch_,
	    .noise = noise_,
	    .controls = {},
	};
	if (synth_mode == instruments::classic::types::SynthMode::Fm) {
		engine_block.controls =
		    fm_controls(overall_osc_amplitude, filter_gain, overall_pitch_adjust, first_render, stereo_unison);
	}
	else if (synth_mode == instruments::classic::types::SynthMode::Dx7) {
		engine_block.controls = dx7_controls(block, filter_gain, overall_pitch_adjust, first_render, stereo_unison);
	}
	else {
		engine_block.controls = dual_source_controls(control_block, config, cfg, block, filter_gain,
		                                             overall_pitch_adjust, first_render, stereo_unison);
	}
	const EngineRenderResult result = engines_.for_mode(synth_mode).render(engine_block);
	did_stereo_temp_buffer = result.did_stereo_buffer;

	if (result.all_parts_ended && end_with_parts()) {
		unassign_voice_after = true;
	}

	const VoiceOutput output{
	    .buffer = osc_buffer,
	    .num_samples = num_samples,
	    .sound_buffer = sound_buffer,
	    .amplitude_start = overall_osc_amplitude_last_time_,
	    .amplitude_increment = overall_oscillator_amplitude_increment,
	    .fm = synth_mode == instruments::classic::types::SynthMode::Fm,
	    .pan = pan,
	    .sound_in_stereo = sound_rendering_in_stereo,
	    .clipping_amount = cfg.clipping_amount,
	};
	if (did_stereo_temp_buffer) {
		const std::span<dsp::Q<31>> stereo{osc_buffer, osc_buffer + (num_samples << 1)};
		if (matrix::param_value<params::LOCAL_FOLD>(params_.param_final_values) > Q<31>{}) {
			dsp::Mono<dsp::fixed::Wavefolder>{
			    {.amount = matrix::param_value<params::LOCAL_FOLD>(params_.param_final_values)}}
			    .render_block(stereo, stereo);
		}
		filter_set_.render_stereo(stereo, args.filter_scratch, *noise_);
		if (cfg.clipping_amount == 0u) {
			write_stereo<false>(output);
		}
		else {
			write_stereo<true>(output);
		}
	}
	else {
		const std::span<dsp::Q<31>> mono{osc_buffer, osc_buffer + num_samples};
		// wavefolding pre filter
		if (matrix::param_value<params::LOCAL_FOLD>(params_.param_final_values) > Q<31>{}) {
			dsp::Mono<dsp::fixed::Wavefolder>{
			    {.amount = matrix::param_value<params::LOCAL_FOLD>(params_.param_final_values)}}
			    .render_block(mono, mono);
		}
		filter_set_.render_mono(mono, args.filter_scratch, *noise_);
		if (cfg.clipping_amount == 0u) {
			write_mono<false>(output);
		}
		else {
			write_mono<true>(output);
		}
	}

	engines_.fm().set_levels(modulator_volumes());
	overall_osc_amplitude_last_time_ = overall_osc_amplitude;

	return !unassign_voice_after;
}

bool Voice::render_modulation(const matrix::MatrixBlock& control_block,
                              const instruments::classic::audio::voicing::SoundConfig& config,
                              const instruments::classic::audio::backend::BlockValues& cfg, const VoiceBlock& block,
                              int32_t num_samples, uint32_t sources_changed) {
	// Do envelopes - if they're patched to something (always do the first one though)
	for (int32_t e = 0; e < instruments::classic::types::kNumEnvelopes; e++) {
		if (e == 0
		    || ((cfg.local_sources_patched_to_anything
		         & (1 << (std::to_underlying(instruments::classic::patch::PatchSource::Envelope0) + e)))
		        != 0u)) {
			const int32_t old =
			    params_.source_values[std::to_underlying(instruments::classic::patch::PatchSource::Envelope0) + e];
			UQ<23> release = envelope_rate(
			    matrix::param_value_at<params::LOCAL_ENV_0_RELEASE, instruments::classic::types::kNumEnvelopes>(
			        params_.param_final_values, e));
			if (e == 0 && override_amplitude_envelope_release_rate_) {
				release = *override_amplitude_envelope_release_rate_;
			}
			// What MPE mode follows: pressure (aftertouch, MPE Z) or Y (the mod wheel, MPE Y), as main reads them
			const instruments::classic::patch::PatchSource follow =
			    config.envelopes[e].follow == instruments::classic::state::EnvelopeFollow::Y
			        ? instruments::classic::patch::PatchSource::Y
			        : instruments::classic::patch::PatchSource::Aftertouch;
			// The source values are Q31 words, the follow input's among them
			const auto out = envelopes_[e].render(
			    num_samples,
			    EnvelopeParams{
			        .attack = envelope_rate(
			            matrix::param_value_at<params::LOCAL_ENV_0_ATTACK, instruments::classic::types::kNumEnvelopes>(
			                params_.param_final_values, e)),
			        .decay = envelope_rate(
			            matrix::param_value_at<params::LOCAL_ENV_0_DECAY, instruments::classic::types::kNumEnvelopes>(
			                params_.param_final_values, e)),
			        .release = release,
			        .sustain =
			            matrix::param_value_at<params::LOCAL_ENV_0_SUSTAIN, instruments::classic::types::kNumEnvelopes>(
			                params_.param_final_values, e),
			        .shape = config.envelopes[e],
			        .follow_input = Q<31>::from_raw(params_.source_values[std::to_underlying(follow)]),
			    });
			params_.source_values[std::to_underlying(instruments::classic::patch::PatchSource::Envelope0) + e] =
			    out.level.raw();
			if (e == 0) {
				mark_envelope0(out.change);
			}
			const auto any_change = static_cast<uint32_t>(
			    old
			    != params_.source_values[std::to_underlying(instruments::classic::patch::PatchSource::Envelope0) + e]);
			sources_changed |= any_change
			                   << (std::to_underlying(instruments::classic::patch::PatchSource::Envelope0) + e);
		}
	}
	// The note-on's levels came after its initial patching: patch from them now, though they may not have moved
	sources_changed |= envelope_sources_unpatched_;
	envelope_sources_unpatched_ = 0;
	stamp_envelope0_stage_entry(block.clock);

	const bool envelope_ended =
	    (envelopes_[0].stage() == EnvelopeStage::Off)
	    || (envelopes_[0].stage() > EnvelopeStage::Decay
	        && params_.source_values[std::to_underlying(instruments::classic::patch::PatchSource::Envelope0)]
	               == std::numeric_limits<int32_t>::min());
	// Local LFO
	if ((cfg.local_sources_patched_to_anything
	     & (1 << std::to_underlying(instruments::classic::patch::PatchSource::LfoLocal1)))
	    != 0u) {
		const int32_t old =
		    params_.source_values[std::to_underlying(instruments::classic::patch::PatchSource::LfoLocal1)];
		// TODO: Same as with LFO1, there should be no reason to recompute the phase increment
		// for every sample.
		// The source values are Q31 words
		params_.source_values[std::to_underlying(instruments::classic::patch::PatchSource::LfoLocal1)] =
		    lfo2_
		        .render({.samples = static_cast<uint32_t>(num_samples),
				         .shape = config.lfos[instruments::classic::types::kLfo2].shape,
				         .increment = get_local_lfo_phase_increment(config.lfos[instruments::classic::types::kLfo2],
				                                                    params::LOCAL_LFO_LOCAL_FREQ_1,
				                                                    cfg.lfo2_synced_phase_increment)},
				        *noise_)
		        .raw();
		const auto any_change = static_cast<uint32_t>(
		    old != params_.source_values[std::to_underlying(instruments::classic::patch::PatchSource::LfoLocal1)]);
		sources_changed |= any_change << std::to_underlying(instruments::classic::patch::PatchSource::LfoLocal1);
	}
	if ((cfg.local_sources_patched_to_anything
	     & (1 << std::to_underlying(instruments::classic::patch::PatchSource::LfoLocal2)))
	    != 0u) {
		const int32_t old =
		    params_.source_values[std::to_underlying(instruments::classic::patch::PatchSource::LfoLocal2)];
		// TODO: Same as with LFO1, there should be no reason to recompute the phase increment
		// for every sample.
		// The source values are Q31 words
		params_.source_values[std::to_underlying(instruments::classic::patch::PatchSource::LfoLocal2)] =
		    lfo4_
		        .render({.samples = static_cast<uint32_t>(num_samples),
				         .shape = config.lfos[instruments::classic::types::kLfo4].shape,
				         .increment = get_local_lfo_phase_increment(config.lfos[instruments::classic::types::kLfo4],
				                                                    params::LOCAL_LFO_LOCAL_FREQ_2,
				                                                    cfg.lfo4_synced_phase_increment)},
				        *noise_)
		        .raw();
		const auto any_change = static_cast<uint32_t>(
		    old != params_.source_values[std::to_underlying(instruments::classic::patch::PatchSource::LfoLocal2)]);
		sources_changed |= any_change << std::to_underlying(instruments::classic::patch::PatchSource::LfoLocal2);
	}

	// MPE params

	smooth_expression(cfg, num_samples);

	sources_changed |= expression_sources_final_value_changed_.to_ulong()
	                   << std::to_underlying(instruments::classic::patch::PatchSource::X);

	expression_sources_final_value_changed_.reset();

	// Patch all the sources to their parameters
	if (sources_changed != 0u) {
		for (int32_t s = 0; s < std::to_underlying(instruments::classic::patch::kFirstLocalSource); s++) {
			params_.source_values[s] = cfg.global_source_values[s];
		}
		Evaluator::run(matrix_pass(), control_block, sources_changed);
	}
	return envelope_ended;
}

namespace {
/// @brief Two Q24 pitch multipliers' product, Q24: the rounded Q16 high word held under 2^23 (128×), so its move back
/// to Q24 cannot wrap.
Q<24> pitch_product(Q<24> a, Q<24> b) {
	const Q<16> product = mul_r(a, b);
	return as_wrap<Q<24>>(clamp_high(product, scale_shr_floor<8>(Q<16>::max())));
}
} // namespace

Q<24> Voice::pitch_adjust(const instruments::classic::audio::backend::BlockValues& cfg, int32_t num_samples,
                          Q<24> external_pitch_adjust) {
	// Sort out pitch
	Q<24> overall_pitch_adjust = matrix::param_value<params::LOCAL_PITCH_ADJUST>(params_.param_final_values);

	// Pitch adjust from "external" - e.g. the Kit
	if (external_pitch_adjust != Q<24>::one()) {
		overall_pitch_adjust = pitch_product(overall_pitch_adjust, external_pitch_adjust);
	}

	// Pitch adjust via MIDI pitch bend and MPE
	int32_t total_bend_amount = // Comes out as a 32-bit number representing a range of +-192 semitones
	    (cfg.monophonic_expression_values[0] / 192) * cfg.bend_ranges[instruments::classic::types::kBendRangeMain]
	    + (local_expression_source_values_before_smoothing_[0] / 192)
	          * cfg.bend_ranges[instruments::classic::types::kBendRangeFingerLevel];

	// The halved bend is the pitch's octaves at Q26
	overall_pitch_adjust = deluge::dsp::fixed::exp_curve(overall_pitch_adjust, Q<26>::from_raw(total_bend_amount >> 1));

	// Porta
	if (porta_envelope_pos_ < 8388608) {
		// The decay table's words are Q31 levels
		const auto env_value = Q<31>::from_raw(get_decay4(porta_envelope_pos_, 23));
		// One plus the decay times the porta depth
		const auto porta = mul_r_as_wrap<Q<24>>(env_value, porta_envelope_max_amplitude_);
		const Q<24> pitch_adjustment_here = add_wrap(Q<24>::one(), porta);
		overall_pitch_adjust = pitch_product(overall_pitch_adjust, pitch_adjustment_here);

		// Move envelope on. Using the "release rate" lookup table gives by far the best range of speed values
		// Raw: the rate's word, shifted, is the envelope position's step; the portamento is its param's stored word
		int32_t envelope_speed =
		    deluge::dsp::fixed::release_rate(deluge::dsp::fixed::preset_combination(Q<31>::from_raw(cfg.portamento)))
		        .raw()
		    >> 13;
		porta_envelope_pos_ += envelope_speed * num_samples;
	}
	return overall_pitch_adjust;
}

Voice::VoicePan Voice::voice_pan(const instruments::classic::audio::backend::BlockValues& cfg,
                                 bool applying_pan_at_voice_level) const {
	// Even if first rendering into a local Voice buffer, we'll very often still just do panning at the Sound level
	if (!applying_pan_at_voice_level || !cfg.engine_rendering_in_stereo) {
		return {};
	}
	const Q<31> pan = matrix::param_value<params::LOCAL_PAN>(params_.param_final_values);
	const deluge::dsp::fixed::PanAmplitudes amplitudes = deluge::dsp::fixed::pan_amplitudes(pan);
	return {.do_panning = pan != Q<31>{}, .amplitude_l = amplitudes.left, .amplitude_r = amplitudes.right};
}

template <bool kClipping>
void Voice::write_stereo(const VoiceOutput& output) {
	[[maybe_unused]] const deluge::effects::SaturationParams saturation{
	    .clipping_amount = output.clipping_amount, .variant = deluge::effects::SaturationVariant::Voice};
	dsp::Q<31> const* __restrict__ osc_buffer_pos = output.buffer;
	dsp::Q<31> const* const osc_buffer_end = output.buffer + (output.num_samples << 1);
	auto* __restrict__ output_sample = reinterpret_cast<StereoSample*>(output.sound_buffer);
	Q<31> overall_osc_amplitude_now = output.amplitude_start;

	do {
		Q<31> left = *(osc_buffer_pos++);
		Q<31> right = *(osc_buffer_pos++);

		overall_osc_amplitude_now = add_wrap(overall_osc_amplitude_now, output.amplitude_increment);
		if (!output.fm) {
			left = mul_r_as_wrap<Q<31>>(left, overall_osc_amplitude_now);
			right = mul_r_as_wrap<Q<31>>(right, overall_osc_amplitude_now);
		}

		if constexpr (kClipping) {
			left = output_saturation_.saturate(left, 0, saturation);
			right = output_saturation_.saturate(right, 1, saturation);
		}

		// Write to the output buffer, panning or not
		if (output.pan.do_panning) {
			*output_sample += deluge::dsp::panned_stereo(left, right, output.pan.amplitude_l, output.pan.amplitude_r);
		}
		else {
			*output_sample += StereoSample{.l = left, .r = right};
		}

		output_sample++;
	} while (osc_buffer_pos != osc_buffer_end);
}

template <bool kClipping>
void Voice::write_mono(const VoiceOutput& output) {
	[[maybe_unused]] const deluge::effects::SaturationParams saturation{
	    .clipping_amount = output.clipping_amount, .variant = deluge::effects::SaturationVariant::Voice};
	dsp::Q<31> const* __restrict__ osc_buffer_pos = output.buffer;
	dsp::Q<31> const* const osc_buffer_end = output.buffer + output.num_samples;
	dsp::Q<31>* __restrict__ output_sample = output.sound_buffer;
	Q<31> overall_osc_amplitude_now = output.amplitude_start;

	do {
		Q<31> sample = *osc_buffer_pos;

		if (!output.fm) {
			overall_osc_amplitude_now = add_wrap(overall_osc_amplitude_now, output.amplitude_increment);
			sample = mul_r_as_wrap<Q<31>>(sample, overall_osc_amplitude_now);
		}

		if constexpr (kClipping) {
			sample = output_saturation_.saturate(sample, 0, saturation);
		}

		if (output.sound_in_stereo) {
			if (output.pan.do_panning) {
				*(reinterpret_cast<StereoSample*>(output_sample)) +=
				    deluge::dsp::panned_mono(sample, output.pan.amplitude_l, output.pan.amplitude_r);
			}
			else {
				*(reinterpret_cast<StereoSample*>(output_sample)) += StereoSample::from_mono(sample);
			}
			output_sample += 2;
		}
		else {
			*output_sample = add_wrap(*output_sample, sample);
			output_sample++;
		}
	} while (++osc_buffer_pos != osc_buffer_end);
}

void Voice::smooth_expression(const instruments::classic::audio::backend::BlockValues& cfg, int32_t num_samples) {
	expression_sources_currently_smoothing_ |= cfg.expression_sources_changed_at_synth_level;

	if (expression_sources_currently_smoothing_.any()) {
		expression_sources_final_value_changed_ |= expression_sources_currently_smoothing_;

		for (int32_t i = 0; i < instruments::classic::types::kNumExpressionDimensions; i++) {
			if (expression_sources_currently_smoothing_[i]) {

				int32_t target_value = combine_expression_values(cfg.monophonic_expression_values[i], i);

				int32_t diff =
				    (target_value >> 8)
				    - (params_.source_values[i + std::to_underlying(instruments::classic::patch::PatchSource::X)] >> 8);

				if (diff == 0) {
					expression_sources_currently_smoothing_[i] = false;
				}
				else {
					int32_t amount_to_add = diff * num_samples / 4;
					params_.source_values[i + std::to_underlying(instruments::classic::patch::PatchSource::X)] +=
					    amount_to_add;
				}
			}
		}
	}
}

uint32_t Voice::play_once_sample_sources(const instruments::classic::audio::voicing::SoundConfig& config,
                                         const instruments::classic::audio::backend::BlockValues& cfg,
                                         const VoiceBlock& block) {
	uint32_t which_sources_need_attention = 0;

	// Only if all active sources are play-once samples
	for (int32_t s = 0; s < instruments::classic::types::kNumSources; s++) {
		if (!cfg.source_ever_active[s]) {
			continue;
		}

		// Not for anything but a play-once sample (Stretch is too hard to calculate), nor for one whose loop end is
		// still obeyed
		if (config.sources[s].osc_type != instruments::classic::types::OscType::Sample
		    || config.sources[s].repeat_mode != instruments::classic::types::SampleRepeatMode::Once
		    || !block.sample_can_auto_release[s]) {
			return 0;
		}

		which_sources_need_attention |= (1 << s);
	}
	return which_sources_need_attention;
}

bool Voice::end_with_parts() {
	// Without filters the voice can unassign at once; with them it fast-releases first, to avoid a click
	if (!filter_set_.is_on()) {
		return true;
	}
	if (envelopes_[0].stage() < EnvelopeStage::FastRelease) {
		mark_envelope0(envelopes_[0].fast_release());
	}
	return false;
}

// A voice whose every active source is a play-once sample starts its release so that it ends with the sample: once the
// highest-pitched unison part has less left than the release takes.
void Voice::auto_release_if_due(const instruments::classic::audio::voicing::SoundConfig& config,
                                const instruments::classic::audio::backend::BlockValues& cfg, const VoiceBlock& block,
                                Q<24> overall_pitch_adjust) {
	// Not if already releasing, or with no release set, or a noise source
	if (config.engine.mode == instruments::classic::types::SynthMode::Fm
	    || envelopes_[0].stage() >= EnvelopeStage::Release || !has_release_stage()
	    || cfg.noise_volume_contains_something) {
		return;
	}

	const uint32_t which_sources_need_attention = play_once_sample_sources(config, cfg, block);
	if (which_sources_need_attention == 0u) [[likely]] {
		return;
	}

	const auto release_stage_length_samples = static_cast<int32_t>(
	    static_cast<uint32_t>(8388608)
	    / static_cast<uint32_t>(matrix::param_value<params::LOCAL_ENV_0_RELEASE>(params_.param_final_values)));

	int32_t highest_num_samples_left = 0;

	for (int32_t s = 0; s < instruments::classic::types::kNumSources; s++) {
		if ((which_sources_need_attention & (1 << s)) == 0u) {
			continue;
		}

		// Calculated for the last unison part, which has the highest pitch, so ends soonest
		instruments::classic::audio::sources::SourceSlot* slot =
		    &unison_parts[config.voicing.unison.count - 1].slots[s];
		if (!slot->active) {
			continue;
		}

		const deluge::instruments::classic::audio::ports::SamplePlaybackPort& port = *slot->sample().port();
		const int32_t bytes_left = port.bytes_left_to_end();
		int32_t bytes_per_sample = port.bytes_per_frame();

		int32_t release_stage_length_bytes = release_stage_length_samples * bytes_per_sample;

		// The actual read rate: the last unison part's native rate, with the overall and this source's pitch adjust.
		// If the pitch goes crazy-high, this source does not hold the auto-release back
		const std::optional<dsp::UQ<32>> adjusted_rate =
		    instruments::classic::audio::controls::adjusted_pitch(slot->phase_increment_stored_value,
			                                                      overall_pitch_adjust)
		        .and_then([&](dsp::UQ<32> rate) {
			        return instruments::classic::audio::controls::adjusted_pitch(
			            rate, matrix::param_value_at<params::LOCAL_OSC_A_PITCH_ADJUST,
						                             instruments::classic::types::kNumSources>(
			                      params_.param_final_values, s));
		        });
		if (!adjusted_rate.has_value()) {
			continue;
		}
		const dsp::UQ<32> actual_sample_read_rate = *adjusted_rate;
		// The read rate leaves time stretching out, which songs made since V3.0 rely on.

		// Scale that according to our resampling rate
		// Raw: the read rate's word is the resampling ratio at 2^24, an integer product with the length
		if (actual_sample_read_rate.raw() != dsp::fixed::kMaxSampleValue) {
			release_stage_length_bytes = static_cast<int32_t>(
			    (static_cast<int64_t>(release_stage_length_bytes) * actual_sample_read_rate.raw()) >> 24);
		}

		// Not yet, while this sample has more left than the release takes
		if (bytes_left >= release_stage_length_bytes) {
			return;
		}

		// How many samples are left for this source, worked out only here because it divides
		int32_t samples_left = bytes_left / bytes_per_sample;

		// Scale that according to our resampling rate
		if (actual_sample_read_rate.raw() != dsp::fixed::kMaxSampleValue) {
			samples_left =
			    static_cast<int32_t>((static_cast<int64_t>(samples_left) << 24) / actual_sample_read_rate.raw());
		}

		highest_num_samples_left = std::max(highest_num_samples_left, samples_left);
	}

	// Every source that needed attention says now: release the amplitude envelope
	// No source with samples left (each was skipped, or has under a frame left) leaves the release rate alone, as the
	// device's integer division by zero gives 0. One division at the release, never per block
	const int32_t release = highest_num_samples_left != 0 ? 8388608 / highest_num_samples_left : 0;
	override_amplitude_envelope_release_rate_ =
	    release != 0 ? std::optional{envelope_rate(static_cast<uint32_t>(release))} : std::nullopt;
	mark_envelope0(envelopes_[0].release(ReleaseFrom::FullIfUnstarted));
	stamp_envelope0_stage_entry(block.clock);
}

instruments::classic::audio::controls::DualSourceControls Voice::dual_source_controls(
    const matrix::MatrixBlock& control_block, const instruments::classic::audio::voicing::SoundConfig& config,
    const instruments::classic::audio::backend::BlockValues& cfg, const VoiceBlock& block, Q<28> filter_gain,
    Q<24> overall_pitch_adjust, bool first_render, bool stereo_unison) const {
	instruments::classic::audio::controls::DualSourceControls controls{
	    .noise_volume = matrix::param_value<params::LOCAL_NOISE_VOLUME>(params_.param_final_values),
	    .env0_attack = matrix::param_value<params::LOCAL_ENV_0_ATTACK>(params_.param_final_values),
	    .filter_gain = filter_gain,
	    .overall_pitch_adjust = overall_pitch_adjust,
	    .porta_envelope_pos = porta_envelope_pos_,
	    .priority_rating = static_cast<int32_t>(priority_rating(config.voicing.priority, block.num_active_voices)),
	    .note_code = note_code_after_arpeggiation_,
	    .first_render = first_render,
	    .stereo_unison = stereo_unison,
	};
	for (int32_t s = 0; s < instruments::classic::types::kNumSources; s++) {
		controls.volume[s] =
		    matrix::param_value_at<params::LOCAL_OSC_A_VOLUME, instruments::classic::types::kNumSources>(
		        params_.param_final_values, s);
		controls.pitch_adjust[s] =
		    matrix::param_value_at<params::LOCAL_OSC_A_PITCH_ADJUST, instruments::classic::types::kNumSources>(
		        params_.param_final_values, s);
		controls.phase_width[s] = params_.param_final_values[params::LOCAL_OSC_A_PHASE_WIDTH + s];
		controls.wave_index[s] = params_.param_final_values[params::LOCAL_OSC_A_WAVE_INDEX + s];
		controls.pitch_mod_disallows_cache[s] =
		    config.sources[s].osc_type == instruments::classic::types::OscType::Sample
		    && pitch_mod_disallows_cache(control_block, cfg, s);
	}
	return controls;
}

// The DX7's level, pitch adjust and amplitude modulation are its own params
instruments::classic::audio::controls::Dx7Controls Voice::dx7_controls(const VoiceBlock& block, Q<28> filter_gain,
                                                                       Q<24> overall_pitch_adjust, bool first_render,
                                                                       bool stereo_unison) const {
	return {
	    .volume = matrix::param_value<params::LOCAL_DX7_LEVEL>(params_.param_final_values),
	    .pitch_adjust = matrix::param_value<params::LOCAL_DX7_PITCH_ADJUST>(params_.param_final_values),
	    .amp_mod = params_.param_final_values[params::LOCAL_DX7_AMP_MOD],
	    .env0_attack = matrix::param_value<params::LOCAL_ENV_0_ATTACK>(params_.param_final_values),
	    .filter_gain = filter_gain,
	    .overall_pitch_adjust = overall_pitch_adjust,
	    .note_code = note_code_after_arpeggiation_,
	    .first_render = first_render,
	    .stereo_unison = stereo_unison,
	    .in_stereo = block.dx7_in_stereo,
	};
}

instruments::classic::audio::controls::FmControls Voice::fm_controls(Q<31> overall_osc_amplitude, Q<28> filter_gain,
                                                                     Q<24> overall_pitch_adjust, bool first_render,
                                                                     bool stereo_unison) const {
	instruments::classic::audio::controls::FmControls controls{
	    .overall_osc_amplitude = overall_osc_amplitude,
	    .env0_attack = matrix::param_value<params::LOCAL_ENV_0_ATTACK>(params_.param_final_values),
	    .filter_gain = filter_gain,
	    .overall_pitch_adjust = overall_pitch_adjust,
	    .first_render = first_render,
	    .stereo_unison = stereo_unison,
	};
	for (int32_t s = 0; s < instruments::classic::types::kNumSources; s++) {
		controls.carrier_volume[s] =
		    matrix::param_value_at<params::LOCAL_OSC_A_VOLUME, instruments::classic::types::kNumSources>(
		        params_.param_final_values, s);
		controls.carrier_pitch_adjust[s] =
		    matrix::param_value_at<params::LOCAL_OSC_A_PITCH_ADJUST, instruments::classic::types::kNumSources>(
		        params_.param_final_values, s);
		controls.carrier_feedback[s] =
		    matrix::param_value_at<params::LOCAL_CARRIER_0_FEEDBACK, instruments::classic::types::kNumSources>(
		        params_.param_final_values, s);
		controls.wave_index[s] = params_.param_final_values[params::LOCAL_OSC_A_WAVE_INDEX + s];
	}
	for (int32_t m = 0; m < instruments::classic::types::kNumModulators; m++) {
		controls.modulator_volume[m] =
		    matrix::param_value_at<params::LOCAL_MODULATOR_0_VOLUME, instruments::classic::types::kNumModulators>(
		        params_.param_final_values, m);
		controls.modulator_pitch_adjust[m] =
		    matrix::param_value_at<params::LOCAL_MODULATOR_0_PITCH_ADJUST, instruments::classic::types::kNumModulators>(
		        params_.param_final_values, m);
		controls.modulator_feedback[m] =
		    matrix::param_value_at<params::LOCAL_MODULATOR_0_FEEDBACK, instruments::classic::types::kNumModulators>(
		        params_.param_final_values, m);
	}
	return controls;
}

bool Voice::pitch_mod_disallows_cache(const matrix::MatrixBlock& control_block,
                                      const instruments::classic::audio::backend::BlockValues& cfg, int32_t s) const {
	// A sample is not cached when a source that can change during the note modulates its pitch: only the two pitch
	// destinations' cables are scanned.
	if (control_block.program == nullptr) {
		return false;
	}
	const matrix::ScopeView& scope = control_block.program->scopes[GlobalityLocal];
	for (int32_t k = scope.num_depth_destinations; k < scope.num_destinations; k++) {
		const matrix::Destination& d = scope.destinations[k];
		if (d.param != params::LOCAL_PITCH_ADJUST && d.param != params::LOCAL_OSC_A_PITCH_ADJUST + s) {
			continue;
		}
		for (int32_t c = d.first_cable; c < d.first_cable + d.num_cables; c++) {
			const auto from =
			    static_cast<instruments::classic::patch::PatchSource>(scope.read_source[scope.cable_read[c]]);
			if (from == instruments::classic::patch::PatchSource::Envelope0
			    || from == instruments::classic::patch::PatchSource::Envelope1
			    || from == instruments::classic::patch::PatchSource::LfoGlobal1
			    || from == instruments::classic::patch::PatchSource::LfoLocal1
			    || from == instruments::classic::patch::PatchSource::LfoGlobal2
			    || from == instruments::classic::patch::PatchSource::LfoLocal2
			    || from == instruments::classic::patch::PatchSource::Random
			    || (from == instruments::classic::patch::PatchSource::Aftertouch
			        && (params_.source_values[std::to_underlying(instruments::classic::patch::PatchSource::Aftertouch)]
			            != 0))
			    || (from == instruments::classic::patch::PatchSource::Sidechain
			        && (cfg.global_source_values[std::to_underlying(
			                instruments::classic::patch::PatchSource::Sidechain)]
			            != 0))) {
				return true;
			}
		}
	}
	return false;
}

bool Voice::do_fast_release(uint32_t release_increment, deluge::synth::VoiceClock clock) {
	if (done_first_render_) {
		mark_envelope0(envelopes_[0].fast_release(envelope_rate(release_increment)));
		stamp_envelope0_stage_entry(clock);
		return true;
	}

	// Or if first render not done yet, we actually don't want to hear anything at all, so just unassign it

	return false;
}

bool Voice::speed_up_release(deluge::synth::VoiceClock clock, uint32_t min_fast_release_increment) {
	if (!done_first_render_) {
		return false;
	}

	const UQ<23> least = envelope_rate(min_fast_release_increment);
	const EnvelopeStage current_stage = envelopes_[0].stage();
	// Twice the release it is in. The doubling wraps as the pool's word does, so a rate doubled past full scale comes
	// back below it and the floor at `least` holds it
	if (current_stage == EnvelopeStage::Release) {
		const UQ<23> current_release =
		    envelope_rate(matrix::param_value<params::LOCAL_ENV_0_RELEASE>(params_.param_final_values));
		mark_envelope0(envelopes_[0].fast_release(std::max(scale_shl_wrap<1>(current_release), least)));
	}
	else if (current_stage == EnvelopeStage::FastRelease) {
		mark_envelope0(envelopes_[0].fast_release(std::max(scale_shl_wrap<1>(envelopes_[0].fast_rate), least)));
	}
	// Cull-driven release must not inherit a patch's long musical release, or culled voices can stack up.
	else {
		mark_envelope0(envelopes_[0].fast_release(least));
	}
	stamp_envelope0_stage_entry(clock);
	return true;
}

bool Voice::do_immediate_release(deluge::synth::VoiceClock clock) {
	if (done_first_render_) {
		mark_envelope0(envelopes_[0].stop());
		stamp_envelope0_stage_entry(clock);
		return true;
	}

	// Or if first render not done yet, we actually don't want to hear anything at all, so just unassign it
	return false;
}

bool Voice::has_release_stage() {
	return (matrix::param_value<params::LOCAL_ENV_0_RELEASE>(params_.param_final_values) <= 18359);
}

// if more added, need to change the shifts around
static_assert(kEnvelopeStageCount <= 8, "Too many envelope stages");
static_assert(plugin::kNumVoicePriorities < 4, "Too many priority options");

// Higher numbers are lower priority. 1 is top priority. Will never return 0, because the voice clock starts at 1
uint32_t Voice::priority_rating(plugin::VoicePriority voice_priority, size_t num_active_voices) const {
	return
	    // Bits 30-31 - manual priority setting
	    (static_cast<uint32_t>(3 - std::to_underlying(voice_priority)) << 30)

	    // Bits 27-29 - how many voices that Sound has
	    // - that one really does need to go above state, otherwise "once" samples can still cut out synth drones.
	    // In a perfect world, culling for the purpose of "soliciting" a Voice would also count the new Voice being
	    // solicited, preferring to cut out that same Sound's old, say, one Voice, than another Sound's only Voice
	    + (static_cast<uint32_t>(std::min<size_t>(num_active_voices, 7)) << 27)

	    // Bits 24-26 - envelope state
	    + (static_cast<uint32_t>(envelopes_[0].stage()) << 24)

	    // Bits  0-23 - time entered
	    + ((-envelope0_time_entered_) & kTimeEnteredMask);
}

void Voice::stamp_envelope0_stage_entry(deluge::synth::VoiceClock clock) {
	if (std::exchange(envelope0_unstamped_, false)) {
		envelope0_time_entered_ = clock.tick();
	}
}

void Voice::reset_envelope0_time_entered(deluge::synth::VoiceClock clock) {
	if (envelopes_[0].stage() == EnvelopeStage::Sustain) {
		envelope0_time_entered_ = clock.tick();
	}
}

} // namespace deluge::synth
