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

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"

import std.compat;

class Song;

namespace deluge::edits {

/// @brief A change to the song's settings, as Song's setters make it: the step holds the record's version before.
///        Its change runs inside the apply, so a step it opens holds every settings write it makes.
/// @tparam F Called with the song; returns void, or an Error that refuses the edit.
template <std::invocable<::Song&> F>
class SetSongSettings final : public Edit {
public:
	explicit SetSongSettings(F change) : change_(std::move(change)) {}

	/// @copydoc Edit::apply
	Error apply(Context& ctx) override {
		if constexpr (std::same_as<std::invoke_result_t<F, ::Song&>, Error>) {
			return change_(ctx.song);
		}
		else {
			change_(ctx.song);
			return Error::NONE;
		}
	}

private:
	F change_;
};

/// @brief A tempo turned to @p tempoBPM: the set tempo, opening or joining a step by @p opening, then the master tempo
///        lane, folded into it.
/// @return The tempo's apply.
Error set_tempo_bpm(::Song& song, float tempoBPM, StepOpening opening);

/// @brief The song's sync-scaling clip set to the clip numbered @p clip_id (none for nullopt), the clock resynced to
///        its input, in a step opened or joined by @p opening.
/// @return Error::UNSPECIFIED, changing nothing, when no clip is numbered @p clip_id.
Error set_sync_scaling_clip(::Song& song, std::optional<uint32_t> clip_id, StepOpening opening);

} // namespace deluge::edits
