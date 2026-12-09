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

#include "definitions.h"

#include <cstdint>

namespace deluge::players {

/// @brief The reactions to a played value's change, counted by kind wherever their effect happens, whichever path
///        (a player's sink, or a set no player plays) asked for it (host and alpha builds; the render-song records
///        compare them with next's: RS-REACTIONS).
struct ReactionCounts {
	uint32_t lpf{};         ///< Sound::notifyValueChangeViaLPF
	uint32_t patching{};    ///< Sound::recalculatePatchingToParam
	uint32_t arp_rate{};    ///< ...of those, the arp rate's
	uint32_t reverb_flag{}; ///< a reaction raising AudioEngine::mustUpdateReverbParamsBeforeNextRender
	uint32_t expression{};  ///< an expression event sent to a drum or an instrument
	uint32_t cc_send{};     ///< a CC sent by MIDIInstrument::ccValueChanged
};

/// @brief The counts since boot.
[[nodiscard]] ReactionCounts& reactionCounts();

/// @brief Count one reaction of the kind @p field names (no-op on release builds).
#if ALPHA_OR_BETA_VERSION
#define DELUGE_COUNT_REACTION(field) (++::deluge::players::reactionCounts().field)
#else
#define DELUGE_COUNT_REACTION(field) ((void)0)
#endif

} // namespace deluge::players
