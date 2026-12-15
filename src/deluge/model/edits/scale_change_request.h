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

#include "music/pitch_class_set.h"
#include "music/preset_scales.h"
#include "project/clip_address.h"

#include <cstdint>
#include <optional>
#include <variant>

/// @file
/// @brief What a scale change asks for: every way the song's key and scale change, as values.

namespace deluge::edits::scale {

/// @brief Sets the scale to @p target (the root is added). Refused only for a user scale of more than seven notes the
///        notes in use cannot be mapped onto.
struct SetScale {
	music::PitchClassSet target;
};

/// @brief Sets one of the preset scales, or the song's user scale (USER_SCALE).
struct SetPresetScale {
	music::Scale scale;
};

/// @brief Moves to the next of the song's active scales (SHIFT + SCALE's cycle).
struct CycleScale {};

/// @brief Learns a user scale from the in-key notes in use (each note counted as its anchor).
struct LearnUserScale {};

/// @brief Rotates the mode by @p steps scale steps, keeping the root.
struct RotateMode {
	int8_t steps;
};

/// @brief Sharpens (@p by > 0) or flattens one degree of the scale; accidentals keep their pitch.
struct ChangeDegree {
	uint8_t y_visual_within_octave;
	int8_t by;
};

/// @brief Sets the root; the scale is kept when the notes in use fit it, else implied from them.
struct ChangeRoot {
	int16_t root;
	/// The clip whose scroll the caller adjusts itself, if any.
	std::optional<project::ClipAddress> clip_keeping_scroll;
};

/// @brief Puts a clip into scale mode at @p root, keeping the song's scale whenever its notes fit it.
struct EnterScaleMode {
	project::ClipAddress clip;
	int16_t root;
};

/// @brief Transposes every scale-mode clip: in key by @p amount scale steps, or by @p amount semitones.
struct Transpose {
	int32_t amount;
	bool chromatic;
};

/// @brief Nudges one clip's rows by a scale degree (or an octave), accidentals following their anchor.
struct NudgeRows {
	project::ClipAddress clip;
	int32_t direction;
	bool by_octave;
};

} // namespace deluge::edits::scale

namespace deluge::edits {

/// @brief A scale change: what ChangeScale applies.
using ScaleChangeRequest =
    std::variant<scale::SetScale, scale::SetPresetScale, scale::CycleScale, scale::LearnUserScale, scale::RotateMode,
                 scale::ChangeDegree, scale::ChangeRoot, scale::EnterScaleMode, scale::Transpose, scale::NudgeRows>;

} // namespace deluge::edits
