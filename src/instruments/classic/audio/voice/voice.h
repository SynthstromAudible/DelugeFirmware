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

#pragma once

#include "effects/saturation.h"
#include "instruments/classic/audio/engines/dx7_engine.h" // IWYU pragma: keep — the voice's engine set holds the DX7 engine by value
import deluge.instruments.classic.audio.controls;
import deluge.instruments.classic.audio.engines;
#include "instruments/classic/audio/matrix/evaluator.h"
#include "instruments/classic/audio/matrix/matrix_block.h"
#include "instruments/classic/audio/matrix/matrix_fixed.h"
#include "instruments/classic/audio/matrix/param_format.h"
#include "instruments/classic/audio/modulation/param_plane.h"
#include "instruments/classic/audio/modulation/patch_routing.h" // Globality*
import deluge.instruments.classic.audio.modulation;
import deluge.instruments.classic.audio.ports;
import deluge.instruments.classic.audio.backend;
import deluge.instruments.classic.audio.voicing;
#include "instruments/classic/audio/voice/voice_inputs.h"
#include "modulation/params/param.h"
#include "plugin/types/voice_priority.h"
import std.compat;
import deluge.dsp.core;
import deluge.dsp.fixed.noise;
import deluge.dsp.fixed.envelope;
import deluge.dsp.fixed.filter;
import deluge.synth.voice;
import deluge.instruments.classic.types;
import deluge.instruments.classic.state;

namespace deluge::synth {

/// @brief One voice of a synth sound: its sources in each unison part, envelopes, local LFOs, modulation and filters,
/// played from what it is handed — the sound's config and per-block config, a NoteSetup at each note, and the
/// sources' ports. The app's voice slot holds one beside its part: the ports and the playback guides.
class Voice final {
public:
	Voice();
	Voice(const Voice&) = delete;
	Voice& operator=(const Voice&) = delete;
	Voice(Voice&&) = delete;
	Voice& operator=(Voice&&) = delete;
	~Voice() = default;
	// Each unison part's source slots. Public: the app's slicer, sample marker editor and unison-count change read
	// the parts' samples through it.
	// NOLINTBEGIN(cppcoreguidelines-non-private-member-variables-in-classes)
	std::array<instruments::classic::audio::voicing::UnisonPart, instruments::classic::types::kMaxNumVoicesUnison>
	    unison_parts{};
	// NOLINTEND(cppcoreguidelines-non-private-member-variables-in-classes)

	/// Envelope @p e: 0 the amplitude envelope, 1 the second.
	[[nodiscard]] const instruments::classic::audio::modulation::Envelope& envelope(int32_t e) const {
		return envelopes_[e];
	}
	/// The playing note, after the arpeggiator.
	[[nodiscard]] int32_t note_code() const { return note_code_after_arpeggiation_; }
	/// The note before the arpeggiator, or the MIDI channel it came on.
	[[nodiscard]] int32_t input_characteristic(instruments::classic::types::MidiCharacteristic which) const {
		return input_characteristics_[std::to_underlying(which)];
	}
	/// A note-off came while note tails were not allowed, and was only remembered.
	[[nodiscard]] bool previously_ignored_note_off() const { return previously_ignored_note_off_; }
	/// Recomputes param @p param's final value from its preset alone (it has no cables), from @p control_block.
	void recalculate_param_with_no_cables(int32_t param, const matrix::MatrixBlock& control_block) {
		Evaluator::run_uncabled_param(matrix_pass(), control_block, param);
	}

	dsp::UQ<32> get_local_lfo_phase_increment(const instruments::classic::state::LfoState& config,
	                                          deluge::modulation::params::Local param,
	                                          dsp::UQ<32> synced_phase_increment);
	/// Renders one block, adding into @p args.buffer. @return false once the voice has ended and must be unassigned.
	bool render(const matrix::MatrixBlock& control_block,
	            const instruments::classic::audio::voicing::SoundConfig& config,
	            const instruments::classic::audio::backend::BlockValues& cfg, const VoiceBlock& block,
	            const VoiceRenderArgs& args);

	/// Starts @p event's note. @p num_active_voices is the sound's voice count, which the cull order ranks by.
	/// @return false if the note cannot play and the voice must be unassigned again.
	bool note_on(const NoteSetup& setup, const instruments::classic::audio::voicing::SoundConfig& config,
	             const NoteOnEvent& event, VoiceClock clock, size_t num_active_voices, dsp::fixed::Cong& noise);
	/// Moves the playing note to another, gliding when @p setup says to.
	void change_note(const NoteSetup& setup, const instruments::classic::audio::voicing::SoundConfig& config,
	                 int32_t note_before_arpeggiation, int32_t note_after_arpeggiation, int32_t midi_channel,
	                 std::span<const int16_t, instruments::classic::types::kNumExpressionDimensions> mpe);
	/// Each source's phase increment for the playing note, in each unison part; a source too high to render is made
	/// inactive.
	void calculate_phase_increments(const NoteSetup& setup,
	                                const instruments::classic::audio::voicing::SoundConfig& config);
	/// Releases the note: each envelope from its sustain where it has one, or at once when there is no release stage.
	/// With note tails not allowed, the note-off is only remembered.
	void note_off(const ReleaseInfo& release, bool allow_release_stage, VoiceClock clock);
	void randomize_osc_phases(const instruments::classic::audio::voicing::SoundConfig& config, dsp::fixed::Cong& noise);
	/// @brief Plays unison part @p u's DX7 (DX7 mode) through @p port, which must outlive this voice.
	void bind_dx7(int32_t u, instruments::classic::audio::ports::DxVoicePort* port);
	/// @brief [audio] Unison part 0's DX7 op levels, op k + 1 at @p out[k] (DxVoicePort::op_levels): DX7 mode's
	/// engine in @p mode Dx7, else source 0's DX7 oscillator; NaN for a voice with no DX7 port.
	void dx7_op_levels(instruments::classic::types::SynthMode mode, std::span<float, 6> out);
	/// @brief [audio] Unison part 0's source 0 sample's play position, 0 to 1 (SamplePlaybackPort::play_fraction);
	/// NaN for no sample port.
	[[nodiscard]] float sample_play_fraction();
	void expression_event_immediate(int32_t monophonic_value, int32_t voice_level_value, int32_t s);
	bool has_release_stage();
	/// @brief Whether the amplitude envelope is releasing, or past its release.
	[[nodiscard]] bool releasing() const {
		return envelopes_[0].stage() >= instruments::classic::audio::modulation::EnvelopeStage::Release;
	}
	/// @brief Whether the amplitude envelope is in its fast release.
	[[nodiscard]] bool fast_releasing() const {
		return envelopes_[0].stage() == instruments::classic::audio::modulation::EnvelopeStage::FastRelease;
	}
	/// @brief Each envelope's output level now, for a re-triggered note to resume from.
	/// @return The levels, by envelope.
	[[nodiscard]] std::array<dsp::Q<31>, instruments::classic::types::kNumEnvelopes> envelope_levels() const {
		std::array<dsp::Q<31>, instruments::classic::types::kNumEnvelopes> levels{};
		for (size_t e = 0; e < instruments::classic::types::kNumEnvelopes; e++) {
			levels[e] = envelopes_[e].run.level;
		}
		return levels;
	}
	/// @brief Each envelope's attack resumes from @p levels (envelope_levels() before the re-trigger).
	/// @param levels The levels, by envelope.
	void resume_attack(const std::array<dsp::Q<31>, instruments::classic::types::kNumEnvelopes>& levels) {
		for (size_t e = 0; e < instruments::classic::types::kNumEnvelopes; e++) {
			envelopes_[e].resume_attack(levels[e]);
		}
	}
	/// @brief Unassigns every source of the first @p num_unison unison parts (their files and adapters let go).
	/// @param num_unison The sound's unison count.
	/// @param deleting_song True when the song is going, so nothing is handed back.
	void unassign_sources(int32_t num_unison, bool deleting_song) {
		for (int32_t s = 0; s < instruments::classic::types::kNumSources; s++) {
			for (int32_t u = 0; u < num_unison; u++) {
				unison_parts[u].slots[s].unassign(deleting_song);
			}
		}
	}
	/// The cull order's rating: higher is culled sooner. Ranks by @p voice_priority, then by @p num_active_voices (the
	/// sound's voice count), then by the amplitude envelope's stage, then by when it entered it.
	[[nodiscard]] uint32_t priority_rating(plugin::VoicePriority voice_priority, size_t num_active_voices) const;

	/// Stamp @ref envelope0_time_entered_ from @p clock if the amplitude envelope (envelopes_[0]) has just changed
	/// stage — call after any operation that may transition it.
	void stamp_envelope0_stage_entry(VoiceClock clock);
	/// Re-stamp while in sustain, to lower a drone note's cull likelihood.
	void reset_envelope0_time_entered(VoiceClock clock);

	void expression_event_smooth(int32_t new_value, int32_t s);

	/// Release immediately with provided release rate
	/// Returns whether voice should still be left active
	bool do_fast_release(uint32_t release_increment, VoiceClock clock);

	/// Sets envelope to off (will interpolate through this render window).
	/// Returns whether voice should still be left active
	bool do_immediate_release(VoiceClock clock);

	/// Already fading at (or faster than) the soft-cull rate. Cull victim selection and the voice limit
	/// must treat such a voice as already gone, or it soaks up culls meant for live voices (issue #4721).
	[[nodiscard]] bool is_cull_fading() const {
		return envelopes_[0].stage() >= instruments::classic::audio::modulation::EnvelopeStage::FastRelease
		       && envelopes_[0].fast_rate >= instruments::classic::audio::modulation::kSoftCullRate;
	}

	/// Raw: @p min_fast_release_increment is the envelope's rate as the pool's word.
	bool speed_up_release(VoiceClock clock, uint32_t min_fast_release_increment =
	                                            instruments::classic::audio::modulation::kSoftCullRate.raw());

	/// The voice's local params' final values, indexed by param, as its last matrix pass left them. Always inlined, so
	/// a call whose result goes unused leaves nothing behind in app code, which inlines only the cheapest calls.
	[[nodiscard, gnu::always_inline]] std::span<const int32_t> param_final_values() const {
		return params_.param_final_values;
	}
	/// Whether a source that can change during the note modulates source @p s's pitch, so its sample is not cached.
	[[nodiscard]] bool pitch_mod_disallows_cache(const matrix::MatrixBlock& control_block,
	                                             const instruments::classic::audio::backend::BlockValues& cfg,
	                                             int32_t s) const;

private:
	using Evaluator = matrix::Evaluator<matrix::MatrixFixed>;
	/// The voice's patching pass over its param plane: the local params from every source.
	[[nodiscard]] matrix::ScopePass matrix_pass() {
		return {.scope = GlobalityLocal, .sources = params_.source_values, .final_values = params_.param_final_values};
	}

	// The per-voice modulation data plane: the *local* param final values (specific to this Voice) plus the patch
	// source values. At the start of source_values are local copies of the "global" sources — cheaper to copy them
	// here than to make the matrix pick and choose where to look.
	VoiceParams params_;

	std::bitset<instruments::classic::types::kNumExpressionDimensions> expression_sources_currently_smoothing_;
	std::bitset<instruments::classic::types::kNumExpressionDimensions> expression_sources_final_value_changed_;
	std::array<int32_t, instruments::classic::types::kNumExpressionDimensions>
	    local_expression_source_values_before_smoothing_{};

	std::array<instruments::classic::audio::modulation::Envelope, instruments::classic::types::kNumEnvelopes>
	    envelopes_{};

	// Voice-cull timestamp for the amplitude envelope (envelopes_[0]): the voice clock's tick when it entered its
	// stage. A voice-scheduling concern, not envelope DSP: the envelope's events and blocks report a stage change, the
	// voice keeps it until its next stamp point. Read by priority_rating().
	uint32_t envelope0_time_entered_{};
	bool envelope0_unstamped_{}; ///< Envelope 0 entered a stage since the last stamp.
	instruments::classic::audio::modulation::Lfo lfo2_;
	instruments::classic::audio::modulation::Lfo lfo4_;

	dsp::fixed::FilterSet filter_set_;

	// The note before the arpeggiator and the MIDI channel it came on, indexed by MidiCharacteristic
	std::array<int32_t, 2> input_characteristics_{};
	int32_t note_code_after_arpeggiation_{};

	uint32_t porta_envelope_pos_{};
	dsp::Q<24> porta_envelope_max_amplitude_{}; ///< The glide's depth: the interval's pitch factor less one

	dsp::Q<31> overall_osc_amplitude_last_time_{};

	bool done_first_render_{};
	/// The envelopes' patch sources a note-on set after its initial patching, which the next render patches from
	/// whether or not they move in it.
	uint32_t envelope_sources_unpatched_{};
	bool previously_ignored_note_off_{};

	/// The release a play-once sample's end sets for the amplitude envelope, in place of its param.
	std::optional<dsp::UQ<23>> override_amplitude_envelope_release_rate_;

	/// One of each engine; the sound's synth mode picks the one that plays.
	instruments::classic::audio::engines::EngineSet engines_;
	instruments::classic::audio::controls::SourceLevels
	    source_levels_; ///< The source levels' de-zipper, which FM and the dual-source engines share
	/// The output stage's saturation; its memory starts at 0 and is set silent when the envelopes reset.
	deluge::effects::Saturation output_saturation_{0u};

	// The shared render scratch the render arguments carry, set at the top of render() for the render helpers. Each
	// entry is SSI_TX_BUFFER_NUM_SAMPLES wide.
	std::array<dsp::Q<31>*, 4> spare_buffers_{};
	std::span<dsp::Q<31>> sync_scratch_;   ///< Set with the spare buffers at the top of render()
	std::span<dsp::Q<31>> stereo_scratch_; ///< Set with the spare buffers at the top of render()
	/// The noise stream of the call in progress (render, note-on, phase randomizing), set at its top: the synth's one
	/// stream, which each call is handed.
	dsp::fixed::Cong* noise_{};

	[[nodiscard]] int32_t next_noise() { return static_cast<int32_t>(noise_->next()); }

	/// The controls a dual-source engine renders this block from, derived from the voice's params.
	[[nodiscard]] instruments::classic::audio::controls::DualSourceControls dual_source_controls(
	    const matrix::MatrixBlock& control_block, const instruments::classic::audio::voicing::SoundConfig& config,
	    const instruments::classic::audio::backend::BlockValues& cfg, const VoiceBlock& block, dsp::Q<28> filter_gain,
	    dsp::Q<24> overall_pitch_adjust, bool first_render, bool stereo_unison) const;
	/// The controls the DX7 engine renders this block from, derived from the voice's params.
	[[nodiscard]] instruments::classic::audio::controls::Dx7Controls
	dx7_controls(const VoiceBlock& block, dsp::Q<28> filter_gain, dsp::Q<24> overall_pitch_adjust, bool first_render,
	             bool stereo_unison) const;
	/// The controls FM renders this block from, derived from the voice's params.
	[[nodiscard]] instruments::classic::audio::controls::FmControls
	fm_controls(dsp::Q<31> overall_osc_amplitude, dsp::Q<28> filter_gain, dsp::Q<24> overall_pitch_adjust,
	            bool first_render, bool stereo_unison) const;
	/// The voice-level pan: whether to pan, and the gains (none when the sound pans, or renders the engine in mono).
	struct VoicePan {
		bool do_panning{};
		dsp::Q<30> amplitude_l{};
		dsp::Q<30> amplitude_r{};
	};
	/// What the output stage writes from: the voice's filtered buffer, into the sound's.
	struct VoiceOutput {
		const dsp::Q<31>* buffer{}; ///< The voice's buffer, stereo pairs when the engine rendered stereo
		int32_t num_samples{};
		dsp::Q<31>* sound_buffer{};       ///< The sound's buffer, stereo pairs when @ref sound_in_stereo
		dsp::Q<31> amplitude_start{};     ///< The overall amplitude at block start
		dsp::Q<31> amplitude_increment{}; ///< Its per-sample increment
		bool fm{};                        ///< FM worked the overall amplitude into its carriers already
		VoicePan pan;
		bool sound_in_stereo{};
		uint8_t clipping_amount{};
	};

	/// The envelopes, local LFOs, MPE smoothing and patching for this block. @return whether the amplitude envelope
	/// has ended, so the voice is done after this block.
	bool render_modulation(const matrix::MatrixBlock& control_block,
	                       const instruments::classic::audio::voicing::SoundConfig& config,
	                       const instruments::classic::audio::backend::BlockValues& cfg, const VoiceBlock& block,
	                       int32_t num_samples, uint32_t sources_changed);
	/// Moves the MPE sources that are smoothing towards their targets for this block.
	void smooth_expression(const instruments::classic::audio::backend::BlockValues& cfg, int32_t num_samples);
	/// The sources a play-once sample's auto-release would follow: each active one, when every active one is a
	/// play-once sample that may release itself; else none.
	[[nodiscard]] static uint32_t
	play_once_sample_sources(const instruments::classic::audio::voicing::SoundConfig& config,
	                         const instruments::classic::audio::backend::BlockValues& cfg, const VoiceBlock& block);
	/// Every unison part's sources ended. @return true to unassign at once; with filters on, it fast-releases instead.
	[[nodiscard]] bool end_with_parts();
	/// Keeps envelope 0's @p change for the next stamp.
	void mark_envelope0(dsp::fixed::StageChange change) {
		envelope0_unstamped_ = envelope0_unstamped_ || change == dsp::fixed::StageChange::Yes;
	}
	/// The voice's pitch adjust this block: the patched one, the kit's, bend and MPE, and portamento (which advances).
	dsp::Q<24> pitch_adjust(const instruments::classic::audio::backend::BlockValues& cfg, int32_t num_samples,
	                        dsp::Q<24> external_pitch_adjust);
	[[nodiscard]] VoicePan voice_pan(const instruments::classic::audio::backend::BlockValues& cfg,
	                                 bool applying_pan_at_voice_level) const;
	/// Adds the voice's stereo buffer into the sound's, with the overall amplitude, saturation and pan.
	template <bool kClipping>
	void write_stereo(const VoiceOutput& output);
	/// Adds the voice's mono buffer into the sound's (panned to stereo when the sound renders stereo).
	template <bool kClipping>
	void write_mono(const VoiceOutput& output);
	/// Each FM modulator's volume param this block.
	[[nodiscard]] std::array<dsp::Q<31>, instruments::classic::types::kNumModulators> modulator_volumes() const {
		return {matrix::param_value<deluge::modulation::params::LOCAL_MODULATOR_0_VOLUME>(params_.param_final_values),
		        matrix::param_value<deluge::modulation::params::LOCAL_MODULATOR_1_VOLUME>(params_.param_final_values)};
	}
	void setup_porta(int32_t last_note_code);
	/// Starts the release of a voice of play-once samples so that it ends with them.
	void auto_release_if_due(const instruments::classic::audio::voicing::SoundConfig& config,
	                         const instruments::classic::audio::backend::BlockValues& cfg, const VoiceBlock& block,
	                         dsp::Q<24> overall_pitch_adjust);
	[[nodiscard]] int32_t combine_expression_values(int32_t synth_level_value, int32_t expression_dimension) const;
};

} // namespace deluge::synth
