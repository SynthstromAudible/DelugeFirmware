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

export module deluge.instruments.classic.patch:source;

import std.compat;

export namespace deluge::instruments::classic::patch {

/// @brief What a patch cable carries: the synth's modulation sources, numbered as the runtime and the files number
/// them. None also stands for a source a file names that the instrument does not know.
enum class PatchSource : uint8_t {
	LfoGlobal1 = 0,
	LfoGlobal2 = 1,
	Sidechain = 2,
	Envelope0 = 3,
	Envelope1 = 4,
	Envelope2 = 5,
	Envelope3 = 6,
	LfoLocal1 = 7,
	LfoLocal2 = 8,
	X = 9,
	Y = 10,
	Aftertouch = 11,
	Velocity = 12,
	Note = 13,
	Random = 14,
	None = 15,

	/// Placeholders the runtime's lookups use, never a cable's source: a source not yet known, and no source at all.
	Soon = 254,
	NotAvailable = 255,
};

/// One past the last real source (`None`); its number is the count of real sources.
constexpr PatchSource kLastPatchSource = PatchSource::None;
/// How many sources a cable can carry.
constexpr int32_t kNumPatchSources = std::to_underlying(kLastPatchSource);
/// The first source each voice computes for itself; those before it are the sound's.
constexpr PatchSource kFirstLocalSource = PatchSource::Envelope0;

} // namespace deluge::instruments::classic::patch
