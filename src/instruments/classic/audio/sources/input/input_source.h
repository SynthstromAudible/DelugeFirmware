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

import deluge.instruments.classic.audio.backend;
import deluge.instruments.classic.audio.ports;
import std.compat;
import deluge.dsp.core;
import deluge.dsp.fixed.noise;
import deluge.dsp.fixed.pitch_shift;
import deluge.synth.source;

namespace deluge::synth {

/// @brief The live-input source (InputL / InputR / InputStereo) for one voice-source — a @ref
/// instruments::classic::audio::backend::Source.
///
/// Reads the host's live-input ring (through the injected @ref AudioInputPort — the ring + frame
/// clock + plug-state) and sums it into the voice's oscBuffer, pitch-shifting from the oscillator's own histories
/// (@ref LiveInputs) through a lazily-created @ref PitchShifter when the played note is off the input's natural
/// rate. The port keeps the source free of `AudioEngine`. It owns the pooled pitch-shifter; ownership is
/// **explicit** (freed in @ref unassign, never in a destructor) — the per-source objects are pooled and reused.
class InputSource : public instruments::classic::audio::backend::Source {
	instruments::classic::audio::ports::AudioInputPort* in_;
	/// The oscillator's histories, which the pitch shifter reads.
	const instruments::classic::audio::ports::LiveInputs* live_inputs_ = nullptr;
	instruments::classic::audio::ports::PitchShifter live_pitch_shifter_{};
	/// Which sides of the live input this source plays: latched once at note-on (see @ref note_on), so the per-block
	/// render context need not carry it. Both folds to the left side at render time when the host has no stereo
	/// input.
	dsp::ChannelSelect channels_ = dsp::ChannelSelect::Left;

public:
	explicit InputSource(instruments::classic::audio::ports::AudioInputPort* in) : in_(in) {}
	/// Reads through @p in and @p live_inputs, which must outlive this source.
	void bind_port(instruments::classic::audio::ports::AudioInputPort* in,
	               const instruments::classic::audio::ports::LiveInputs* live_inputs) {
		in_ = in;
		live_inputs_ = live_inputs;
	}

	/// Latches the input channel for the note about to start, from the source's type.
	bool note_on(const instruments::classic::audio::backend::SourceNote& note) override;

	/// Renders this live-input source's contribution into @c block.osc_buffer (always Active: live input never
	/// ends by itself). The channel routing and pitch shift are @ref render_input below.
	SourceRenderResult render(const instruments::classic::audio::backend::SourceBlock& block) override;

	/// Frees the pooled pitch-shifter (no-op if none held).
	void unassign(bool deleting_song) override;

private:
	/// Render one block, *summing* the live input into @p oscBuffer. Channel routing follows the latched
	/// @ref channels_ (L / R / stereo, with the internal-mic + condense rules); @p phaseIncrement != unity engages
	/// the pitch-shifter. @p interpolationBufferSize is precomputed by Voice (only used on the pitch-shift arm).
	/// When @p stereoUnison is set, oscBuffer is an interleaved stereo buffer and this unison part's mono input
	/// is panned across it with @p amplitudeL / @p amplitudeR (the stereo-unison-spread fix).
	void render_input(dsp::Q<31>* osc_buffer, int32_t num_samples, uint32_t phase_increment,
	                  dsp::Q<31> source_amplitude, dsp::Q<31> amplitude_increment, bool stereo_buffer,
	                  bool stereo_unison, dsp::Q<30> amplitude_l, dsp::Q<30> amplitude_r,
	                  int32_t interpolation_buffer_size, dsp::fixed::Cong& noise, dsp::Q<31>* mono_scratch);
};

} // namespace deluge::synth
