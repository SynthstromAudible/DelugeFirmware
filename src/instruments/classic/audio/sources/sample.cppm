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
/// @brief deluge.instruments.classic.audio.sources:sample: the sample source, a voice-source playing a sample through
/// the firmware's sample-playback port.
export module deluge.instruments.classic.audio.sources:sample;

import std.compat;
import deluge.dsp.core;
import deluge.dsp.fixed.sample_read;
import deluge.dsp.fixed.timestretch;
import deluge.instruments.classic.audio.backend;
import deluge.instruments.classic.audio.ports;
import deluge.synth.source;

namespace deluge::instruments::classic::audio::sources::detail {

/// @brief The pitch and stretch one block of a sample plays at.
struct Rate {
	dsp::fixed::sample_read::Increment increment; ///< UQ8.24; 2^24 plays the sample at its natural pitch
	dsp::fixed::timestretch::Ratio stretch;       ///< UQ8.24; 2^24 plays it unstretched
};

/// @brief The stretch that undoes the last pitch, kept: its quotient is a software divide and the pitch rarely moves
/// between blocks.
class PitchUndo {
public:
	/// @brief The ratio undoing @p increment against @p neutral, computed again only when either has moved.
	/// @param neutral The increment that plays the sample at its natural pitch, UQ8.24.
	/// @param increment The increment it plays at, UQ8.24; not 0.
	/// @return The ratio, UQ8.24, saturated.
	[[nodiscard]] dsp::fixed::timestretch::Ratio ratio(dsp::fixed::sample_read::Increment neutral,
	                                                   dsp::fixed::sample_read::Increment increment);

private:
	dsp::fixed::sample_read::Increment neutral_{};
	dsp::fixed::sample_read::Increment increment_{};
	dsp::fixed::timestretch::Ratio ratio_{};
};

} // namespace deluge::instruments::classic::audio::sources::detail

export namespace deluge::instruments::classic::audio::sources {

/// @brief The sample source (OscType::Sample): one voice-source's sample, played through a @ref
/// ports::SamplePlaybackPort.
///
/// Each block it works out the pitch and stretch to play at (the pitch undone by the stretch when pitch and speed are
/// independent, the manual stretch, a sequence sync by stretch or by pitch), starts a note late where it was unmuted
/// mid-note, sets up the port's resampling cache on the first block where nothing rules it out, and folds a
/// stereo-unison part across the voice's interleaved buffer. The reader, its cache, the stretcher, storage and the
/// transport are the port's; this class names none of them.
class SampleSource final : public backend::Source {
public:
	/// @param port The port to play through; it must outlive this source (null until bound).
	constexpr explicit SampleSource(ports::SamplePlaybackPort* port) noexcept : port_{port} {}

	/// @return The port this source plays through.
	[[nodiscard]] constexpr ports::SamplePlaybackPort* port() const noexcept { return port_; }
	/// @brief Plays through @p port, which must outlive this source.
	constexpr void bind_port(ports::SamplePlaybackPort* port) noexcept { port_ = port; }

	/// @brief Starts the port's reader for @p note, @c note.samples_late frames into it.
	/// @return False when the voice cannot sound at all.
	constexpr bool note_on(const backend::SourceNote& note) override {
		return port_->note_on(note.samples_late, note.priority_rating);
	}
	/// @brief The note-off: a sample with loop points plays on past its loop end.
	/// @return False when the note ends now.
	constexpr bool release(const backend::SourceRelease& release) override {
		return port_->note_off_at_loop_end(release.priority_rating);
	}
	/// @brief Lets go of the port's reader, if one is bound.
	constexpr void unassign(bool deleting_song) override {
		if (port_ != nullptr) {
			port_->unassign(deleting_song);
		}
	}

	/// @brief Renders one block of the sample into @c block.osc_buffer, adding it in.
	/// @param block The voice's block; its @c phase_increment word is the sample's increment, UQ8.24.
	/// @return Unassign when the sample has ended or cannot play, Skip while a late start waits, else Active.
	synth::SourceRenderResult render(const backend::SourceBlock& block) override;

private:
	/// @brief The block's pitch and stretch at @p increment (UQ8.24).
	/// @return Empty when a sequence sync would play the sample more than 32 times too fast.
	[[nodiscard]] std::optional<detail::Rate> rate(dsp::fixed::sample_read::Increment increment);
	/// @brief The stretch at @p increment (UQ8.24) with no sync: the pitch undone when pitch and speed are
	/// independent, then the manual stretch.
	/// @param neutral The increment that plays the sample at its natural pitch, UQ8.24.
	/// @return The ratio, UQ8.24.
	[[nodiscard]] dsp::fixed::timestretch::Ratio free_stretch(dsp::fixed::sample_read::Increment increment,
	                                                          dsp::fixed::sample_read::Increment neutral);
	/// @brief Where a late start begins: the synced position in stretch repeat mode, else the frames the
	/// unmodulated pitch would have played.
	/// @return Frames into the sample.
	[[nodiscard]] int32_t late_start_frames(const backend::SourceBlock& block);

	ports::SamplePlaybackPort* port_;
	detail::PitchUndo pitch_undo_{};
};

} // namespace deluge::instruments::classic::audio::sources
