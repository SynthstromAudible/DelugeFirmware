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

/// @file
/// @brief deluge.instruments.classic.audio.sources:input: the live-input source, a voice-source playing the audio
/// input through the firmware's input port.
export module deluge.instruments.classic.audio.sources:input;

import std.compat;
import deluge.dsp.core;
import deluge.dsp.fixed.sample_read;
import deluge.instruments.classic.audio.backend;
import deluge.instruments.classic.audio.ports;
import deluge.instruments.classic.types;
import deluge.synth.source;

namespace deluge::instruments::classic::audio::sources::detail {

/// @brief How a block of live input plays.
enum class InputPlay : uint8_t {
	Natural,  ///< at the input's own rate, straight from the ring
	Shifting, ///< through the pitch shifter
	Silent,   ///< pitched with no shifter to be had: silence rather than the wrong pitch
};

} // namespace deluge::instruments::classic::audio::sources::detail

export namespace deluge::instruments::classic::audio::sources {

/// @brief The live-input source (OscType::InputL, InputR, InputStereo): one voice-source's share of the audio input,
/// read from the host's ring through a @ref ports::AudioInputPort and added into the voice's buffer.
///
/// Off the input's natural rate it plays through a pitch shifter reading the oscillator's live histories (@ref
/// ports::LiveInputs), taken from the host's pool on the first pitched block and given back once the note returns to
/// the natural rate and the shifter would not click. The shifter's ownership is explicit: @ref unassign frees it, as
/// the sources are pooled and reused. Whatever it plays, mono or stereo, is written in the layout of the voice's
/// buffer: mono, interleaved stereo, or panned across it for a stereo-unison part.
class InputSource final : public backend::Source {
public:
	/// @param in The input to read; it must outlive this source (null until bound).
	constexpr explicit InputSource(ports::AudioInputPort* in) noexcept : in_{in} {}

	/// @brief Reads through @p in and @p live_inputs, which must outlive this source.
	constexpr void bind_port(ports::AudioInputPort* in, const ports::LiveInputs* live_inputs) noexcept {
		in_ = in;
		live_inputs_ = live_inputs;
	}

	/// @brief Latches the sides of the input the note plays, from @c note.osc_type.
	/// @return True: a live input always starts.
	constexpr bool note_on(const backend::SourceNote& note) override {
		switch (note.osc_type) {
		case types::OscType::InputR:
			channels_ = dsp::ChannelSelect::Right;
			break;
		case types::OscType::InputStereo:
			channels_ = dsp::ChannelSelect::Both;
			break;
		default:
			channels_ = dsp::ChannelSelect::Left;
			break;
		}
		return true;
	}

	/// @brief Adds one block of the input into @c block.osc_buffer.
	/// @param block The voice's block; its @c phase_increment word is the input's increment, UQ8.24 (2^24 plays it at
	/// its natural rate).
	/// @return Active: a live input never ends by itself.
	synth::SourceRenderResult render(const backend::SourceBlock& block) override;

	/// @brief Gives the pitch shifter's block back to its pool, if one is held.
	void unassign(bool deleting_song) override;

private:
	/// @brief Makes or ends the shifter for a block at @p increment (UQ8.24) and says how the block plays.
	[[nodiscard]] detail::InputPlay prepare(dsp::fixed::sample_read::Increment increment);

	ports::AudioInputPort* in_;
	const ports::LiveInputs* live_inputs_ = nullptr;
	ports::PitchShifter shifter_{};
	dsp::ChannelSelect channels_ = dsp::ChannelSelect::Left;
};

} // namespace deluge::instruments::classic::audio::sources
