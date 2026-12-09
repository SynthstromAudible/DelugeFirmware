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

/// @file
/// @brief What kind of track an output is, what tells tracks of one kind apart, and the kind's name as the menus and
///        the track's screen show it.

#include "project/audio_input.h"
#include "project/midi_channels.h"

#include <cstdint>
#include <iterator>
#include <string_view>
#include <variant>

namespace deluge::project {

/// @brief What kind of track an output is.
enum class TrackKind : uint8_t {
	SYNTH,    ///< a synth track
	KIT,      ///< a kit track
	MIDI_OUT, ///< a MIDI track, playing an external device
	CV,       ///< a CV/gate track
	AUDIO,    ///< an audio track
};

/// @brief One of the sixteen ordinary MIDI channels a MIDI track plays on, numbered from 0 as a message's channel.
struct MidiChannel {
	uint8_t index{0}; ///< 0 to 15
	friend constexpr bool operator==(MidiChannel, MidiChannel) = default;
};

/// @brief An MPE zone a MIDI track plays to.
enum class MpeZone : uint8_t {
	LOWER, ///< the lower zone
	UPPER, ///< the upper zone
};

/// @brief A destination inside the Deluge that a MIDI track plays to in place of a channel.
enum class MidiInternalDestination : uint8_t {
	TRANSPOSE, ///< the song's transpose
};

/// @brief The CV/gate outputs a CV track plays on.
enum class CvChannel : uint8_t {
	ONE,  ///< CV and gate 1
	TWO,  ///< CV and gate 2
	BOTH, ///< both: pitch on CV 1
};

/// @brief An audio track's monitoring mode; its value indexes kAudioModeWords.
enum class AudioMode : uint8_t {
	PLAYER,  ///< plays its clips
	SAMPLER, ///< records its input into clips
	LOOPER,  ///< loops its input, its effects on it
};
static_assert(std::size(kAudioModeWords) == static_cast<size_t>(AudioMode::LOOPER) + 1);

/// @brief What tells tracks of one kind apart, as the track's screen names them: a MIDI track's channel, MPE zone or
///        internal destination, a CV track's outputs, an audio track's mode; none for a synth or a kit track.
using TrackKindDetail =
    std::variant<std::monostate, MidiChannel, MpeZone, MidiInternalDestination, CvChannel, AudioMode>;

/// @brief The detail a track's stored value names, as the engine holds it: a MIDI or CV track's channel number
///        (`NonAudioInstrument::getChannel`), an audio track's mode (`AudioOutput::mode`).
/// @param kind The track's kind.
/// @param value For a MIDI track: an ordinary channel below kMidiChannelLowerZone (a value below 0, which no save
///              holds, reads as the first), an MPE zone at it or kMidiChannelUpperZone, an internal destination
///              above them. For a CV track: CvChannel's value, anything past BOTH reading as BOTH (below 0 as ONE).
///              For an audio track: its mode, read as its low byte, as the engine's enum holds it.
/// @return The detail; none for a synth or kit track, and for an audio mode past the last.
[[nodiscard]] constexpr TrackKindDetail track_kind_detail_of(TrackKind kind, int32_t value) {
	switch (kind) {
	case TrackKind::MIDI_OUT:
		if (value == kMidiChannelLowerZone) {
			return MpeZone::LOWER;
		}
		if (value == kMidiChannelUpperZone) {
			return MpeZone::UPPER;
		}
		if (value > kMidiChannelUpperZone) {
			return MidiInternalDestination::TRANSPOSE;
		}
		return MidiChannel{.index = static_cast<uint8_t>(value < 0 ? 0 : value)};
	case TrackKind::CV:
		return value >= static_cast<int32_t>(CvChannel::BOTH) ? CvChannel::BOTH
		       : value <= 0                                   ? CvChannel::ONE
		                                                      : CvChannel::TWO;
	case TrackKind::AUDIO:
		if (const auto mode = static_cast<uint8_t>(value); mode <= static_cast<uint8_t>(AudioMode::LOOPER)) {
			return AudioMode{mode};
		}
		return std::monostate{};
	case TrackKind::SYNTH:
	case TrackKind::KIT:
		break;
	}
	return std::monostate{};
}

/// @brief A track kind's name, as the menus and the track's screen show it.
/// @param kind The track's kind.
/// @param detail What tells the names within a kind apart: a MIDI track's MPE zone reads "MPE", its internal
///               destination "Internal", anything else "MIDI"; an audio track's mode names it, no mode names the kind
///               alone. Ignored for the other kinds.
/// @return The name, a string literal (so NUL-terminated) that lives for the program.
[[nodiscard]] constexpr std::string_view track_kind_name(TrackKind kind, TrackKindDetail detail) {
	switch (kind) {
	case TrackKind::SYNTH:
		return "Synth";
	case TrackKind::KIT:
		return "Kit";
	case TrackKind::MIDI_OUT:
		if (std::holds_alternative<MpeZone>(detail)) {
			return "MPE";
		}
		if (std::holds_alternative<MidiInternalDestination>(detail)) {
			return "Internal";
		}
		return "MIDI";
	case TrackKind::CV:
		return "CV / gate";
	case TrackKind::AUDIO:
		if (const AudioMode* const mode = std::get_if<AudioMode>(&detail)) {
			switch (*mode) {
			case AudioMode::PLAYER:
				return "Audio Player";
			case AudioMode::SAMPLER:
				return "Audio Sampler";
			case AudioMode::LOOPER:
				return "Audio Looper";
			}
		}
		return "Audio";
	}
	return "";
}

} // namespace deluge::project
