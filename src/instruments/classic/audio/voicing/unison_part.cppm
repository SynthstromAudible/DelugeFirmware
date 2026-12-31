/*
 * Copyright © 2014-2023 Synthstrom Audible Limited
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

export module deluge.instruments.classic.audio.voicing:unison_part;

import std;
import deluge.instruments.classic.audio.sources;
import deluge.instruments.classic.types;

// global-module attachment: backend forward-declares this type; the cycle is removed in classic's rewrites
// NOLINTBEGIN(misc-use-internal-linkage): the block exports them; the check misses an export of a linkage block
export extern "C++" {
	namespace deluge::instruments::classic::audio::voicing {

	/// One unison part's source slots, the same in every synth mode: FM's per-part modulator state lives in FMEngine.
	struct UnisonPart {
		std::array<sources::SourceSlot, instruments::classic::types::kNumSources> slots;
	};

	} // namespace deluge::instruments::classic::audio::voicing
}
// NOLINTEND(misc-use-internal-linkage)
