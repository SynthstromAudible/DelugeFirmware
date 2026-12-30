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

#include "definitions_cxx.hpp"
#include "modulation/arpeggiator.h"
#include "project/cv_mode.h"

import std.compat;

class Drum;
class Output;
class Song;

namespace deluge::model {

/// @brief What the render plays from one track: the values its MIDI, CV and audio paths and its monitoring read. A
///        value a track's type does not play keeps its default.
struct OutputPlays {
	/// An audio track renders this one, so the song does not (Output::shouldRenderInSong). The records' rule: while any
	/// listed audio track in a sampler or looper mode records it. The engine's claim is the last claimant's, so two
	/// such tracks on one source, the claimant letting go, differ (accepted; W6a-ii plays the records' rule).
	bool monitored{false};
	int32_t channel{0};                      ///< A MIDI or CV track's channel.
	bool collapse_aftertouch{false};         ///< A MIDI track's.
	bool collapse_mpe{true};                 ///< A MIDI track's.
	uint8_t output_mpe_y{CC_EXTERNAL_MPE_Y}; ///< A MIDI track's MPE Y CC.
	/// A CV track's CV outputs and gates. The engine reads only the second CV's mode (cv[1]); the rest follows the
	/// channel by the one rule both sides use (project::cv_channel_modes).
	project::CvPlayModes cv{};
	AudioInputChannel input_channel{AudioInputChannel::UNSET}; ///< An audio track's input.
	uint8_t audio_mode{0};                                     ///< An audio track's AudioOutputMode.
	::Output* recording_from{nullptr}; ///< The track an audio track records from, where the engine may record from it.

	bool operator==(const OutputPlays&) const = default;
};

/// @brief What the render plays from one kit row: its MIDI or gate channel, its MIDI note and its arp's settings.
struct DrumPlays {
	uint8_t channel{0}; ///< A MIDI or gate row's.
	uint8_t note{0};    ///< A MIDI row's.
	/// The arp's settings. A sound row's host values are not what it plays (its arp values are its ArpParamSet's):
	/// they hold the defaults here and in the engine alike.
	ArpSettings arp;

	bool operator==(const DrumPlays&) const = default;
};

/// @brief [interaction] What the render plays from @p output, built from @p song's records alone.
/// @param song   The song @p output is listed in: its records name the track an audio track records from, and which
///               audio tracks monitor @p output.
/// @param output A listed output, bound to its record.
[[nodiscard]] OutputPlays plays_from_records(::Song& song, const ::Output& output);

/// @brief [interaction] What the render plays from @p drum, built from its record alone: the record's arp applied to
///        the arp a row of its type starts with (new_row_arp), or that arp where the record holds none.
/// @param drum A kit row bound to its record.
[[nodiscard]] DrumPlays plays_from_records(const ::Drum& drum);

/// @brief [interaction] The arp a new kit row of @p type plays before anything is written to it: the arp its type
///        constructs (a gate row's kGateRowArpOctaves), whose sync level follows the song being loaded, else the
///        current song (the ArpeggiatorSettings constructor).
[[nodiscard]] ArpeggiatorSettings new_row_arp(DrumType type);

#ifdef DELUGE_HOST
/// @brief What the render plays from @p output today: its engine fields.
[[nodiscard]] OutputPlays plays_from_engine(::Output& output);
/// @brief What the render plays from @p drum today: its engine fields.
[[nodiscard]] DrumPlays plays_from_engine(::Drum& drum);

/// @brief One value the records would play otherwise than the engine does.
struct PlaysMismatch {
	std::string owner; ///< "output <id>" or "drum <id>".
	std::string field; ///< The value's name.
};

/// @brief Every value of @p song's listed tracks, and of their kits' rows, that the records would play otherwise
///        than the engine does. A listed track or row with no record is one: "<owner>:record".
[[nodiscard]] std::vector<PlaysMismatch> audit_plays(::Song& song);
#endif

} // namespace deluge::model

#ifdef DELUGE_HOST
/// @brief Audit the current song's plays (deluge::model::audit_plays) and print
///        `PLAYS-RECORD-AUDIT <scene> mismatch=<n> first=<owner>:<field>`.
/// @param scene The scene or run the line names.
/// @return The mismatches found; 0 with no current song.
extern "C" uint32_t deluge_plays_record_audit(const char* scene);
#endif
