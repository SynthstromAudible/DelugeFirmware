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
#include "project/cv_mode.h"

import std.compat;

class Output;

#ifdef DELUGE_HOST
namespace deluge {
/// @brief A read of an output's or a drum's plays before anything set them: counted when on the render
///        (render_plays_unseeded(), util/render_model_writes.h).
void note_plays_unseeded() noexcept;
} // namespace deluge
#endif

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

} // namespace deluge::model
