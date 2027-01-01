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

#include "plugin/types/voice_priority.h"
import std.compat;
import deluge.dsp.core;
import deluge.dsp.fixed.noise;
import deluge.dsp.fixed.sample_format;
import deluge.dsp.fixed.pitch;
import deluge.dsp.fixed.filter;
import deluge.dsp.fixed.wavetable;
import deluge.synth.voice;
import deluge.instruments.classic.types;
import deluge.instruments.classic.patch;
import deluge.instruments.classic.audio.matrix;

namespace deluge::synth {

/// @brief What one voice of a sound renders from, beyond its sound's config: what differs between the sound's voices,
/// or changes from one voice's render to the next.
struct VoiceBlock {
	/// Each Wavetable source's band data (empty for any other source, or a source with no table loaded).
	std::array<dsp::fixed::WaveTableData, instruments::classic::types::kNumSources> wave_tables{};
	/// Per source: a play-once sample may release itself before its end. False when no sample is playing, or while its
	/// loop end is still obeyed (until the note-off).
	std::array<bool, instruments::classic::types::kNumSources> sample_can_auto_release{};
	/// Per source: it renders in stereo (the engine renders in stereo, and the source spreads its unison or plays a
	/// stereo sample or input).
	std::array<bool, instruments::classic::types::kNumSources> source_in_stereo{};
	bool dx7_in_stereo{};       ///< DX7 mode: the DX7 renders in stereo (the engine does, and its unison spreads)
	size_t num_active_voices{}; ///< The sound's voice count, which the cull order ranks by.
	VoiceClock clock;
};

/// @brief One voice render's buffer and the sound-level scalars that go with it.
struct VoiceRenderArgs {
	dsp::Q<31>* buffer{};   ///< The sound's buffer, which the voice adds into (stereo pairs when @ref sound_in_stereo)
	int32_t num_samples{};  ///< Frames to render
	bool sound_in_stereo{}; ///< The sound renders its voices in stereo
	bool pan_at_voice_level{};  ///< Each voice pans itself (pan is patched), rather than the sound panning the sum
	uint32_t sources_changed{}; ///< Bit per patch source whose value changed since the last block
	dsp::Q<24> pitch_adjust{dsp::Q<24>::one()}; ///< The sound's pitch adjust
	/// Shared scratch, each SSI_TX_BUFFER_NUM_SAMPLES wide: the render's stereo, ring-mod and osc-sync work buffers.
	std::array<dsp::Q<31>*, 4> spare_buffers{};
	dsp::fixed::FilterScratch filter_scratch{}; ///< The filters' fade and parallel-route buffers
	std::span<dsp::Q<31>> sync_scratch;         ///< A synced oscillator's work buffer, a block and four samples long
	/// A stereo source's work buffer, 2 × SSI_TX_BUFFER_NUM_SAMPLES samples (see SourceBlock::stereo_scratch).
	std::span<dsp::Q<31>> stereo_scratch;
	dsp::fixed::Cong* noise{}; ///< The synth's one noise stream
};

/// A NoteSetup's @ref NoteSetup::last_note_code when the sound has played no note yet.
inline constexpr int32_t kNoLastNote = std::numeric_limits<int32_t>::min();

/// @brief One source as a note starts or changes.
struct SourceSetup {
	instruments::classic::types::OscType osc_type{
	    instruments::classic::types::OscType::Sine}; ///< The source's type as set; FM renders sines whatever it is
	bool ever_active{};                              ///< The source can sound at all at the sound's current settings
	/// A Sample or Wavetable source found a range holding a loaded file for the note. Always true for other sources.
	bool playable{true};
	int32_t transpose{};             ///< Semitones: the playing sample's own, else the source's
	dsp::fixed::FineTune fine_tuner; ///< Cents: the playing sample's own, else the source's
	/// The phase increment that plays the source at its root pitch: the playing sample's, else unity.
	int32_t neutral_phase_increment{dsp::fixed::kMaxSampleValue};
};

/// @brief What the DX7 engine's note-on reads: the patch, the DX7's pitch, and whether it can sound.
struct Dx7Setup {
	void* patch{};                   ///< The sound's DX7 patch, the handle the ports take
	int32_t transpose{};             ///< Semitones
	dsp::fixed::FineTune fine_tuner; ///< Cents
	bool ever_active{};              ///< The DX7 can sound at all at the sound's current settings
};

/// @brief What a note-on or a note change needs from its sound, beyond the sound's config.
struct NoteSetup {
	std::array<SourceSetup, instruments::classic::types::kNumSources> sources{};
	Dx7Setup dx7{};                      ///< The DX7 engine's note-on (DX7 mode)
	int32_t last_note_code{kNoLastNote}; ///< The sound's previous note, which portamento glides from
	bool porta{};                        ///< Glide from @ref last_note_code
	std::array<int32_t, instruments::classic::types::kNumExpressionDimensions>
	    monophonic_expression{}; ///< The sound's own MPE values
	/// The sound's global source values, which the initial patching starts the voice's copies from.
	std::array<dsp::Q<31>,
	           instruments::classic::audio::matrix::kSources<instruments::classic::audio::matrix::Scope::Sound>>
	    global_source_values{};
	std::array<bool, instruments::classic::types::kNumEnvelopes>
	    attack_is_zero{}; ///< Per envelope: its attack is at its minimum
	std::array<bool, instruments::classic::types::kNumModulators>
	    modulator_audible{}; ///< Per FM modulator: its volume is not silent
	/// The block the initial patching reads: every param's preset
	instruments::classic::audio::matrix::Block initial_patching{};
};

/// @brief One note-on as it reaches a voice.
struct NoteOnEvent {
	int32_t note_before_arp{};
	int32_t note_after_arp{};
	uint8_t velocity{};
	uint32_t samples_late{}; ///< How far into the note playback starts, for a note started late
	bool reset_envelopes{};  ///< A new voice; false when a voice is re-triggered and continues from where it was
	int32_t midi_channel{};
	std::span<const int16_t, instruments::classic::types::kNumExpressionDimensions> mpe; ///< The note's MPE values, Q15
};

/// @brief What a note-off needs from its sound.
struct ReleaseInfo {
	/// Per envelope: it has a sustain at the sound's current params, so it releases from its sustain.
	std::array<bool, instruments::classic::types::kNumEnvelopes> envelope_has_sustain{};
	bool note_tails_allowed{}; ///< When false, the note-off is only remembered
	std::array<instruments::classic::types::OscType, instruments::classic::types::kNumSources>
	    osc_types{}; ///< Each source's type as set
	instruments::classic::types::SynthMode synth_mode{instruments::classic::types::SynthMode::Subtractive};
	uint8_t num_unison{1};
	plugin::VoicePriority voice_priority{
	    plugin::VoicePriority::Medium}; ///< With @ref num_active_voices, ranks the voice to cull
	size_t num_active_voices{};         ///< The sound's voice count
};

} // namespace deluge::synth
