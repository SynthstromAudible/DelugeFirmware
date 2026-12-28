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

module;

/// @file
/// @brief Each modern row's sound in the instrument's saved state.
export module deluge.instruments.modern.codec:rows;

import std.compat;
import deluge.instruments.modern.audio.rows;
import deluge.serialization.value;

export namespace deluge::instruments::modern::codec {

/// @brief A row's sound in the instrument's state: a row the instrument saves specialises it, beside the instrument's
/// codec (encode: the sound as the state's value; decode: reads a value into a sound, keeping what it lacks, false on
/// a value it cannot read).
template <class R>
struct RowCodec; // undefined: a row the instrument saves specialises it

/// @brief A row whose sound the instrument's state saves and loads.
template <class R>
concept saved_row = requires(const R::Sound& sound, R::Sound& out, const serialization::Value& value) {
	{ RowCodec<R>::encode(sound) } -> std::same_as<serialization::Value>;
	{ RowCodec<R>::decode(value, out) } -> std::same_as<bool>;
};

/// @brief The warp row's sound in the instrument's state.
template <>
struct RowCodec<audio::rows::WarpRow> {
	/// @return @p sound as the state's value: each oscillator's shape, slots and SUPER count, the noise and the tone.
	[[nodiscard]] static serialization::Value encode(const audio::rows::WarpRow::Sound& sound);
	/// @brief Reads @p value into @p sound, keeping what it lacks. @return false on a value it cannot read.
	static bool decode(const serialization::Value& value, audio::rows::WarpRow::Sound& sound);
};

/// @brief The Wavetable FM row's sound in the instrument's state.
template <>
struct RowCodec<audio::rows::WfmRow> {
	/// @return @p sound as the state's value: each operator's on, shape and fixed pitch, the phase and position cells
	/// and the tone.
	[[nodiscard]] static serialization::Value encode(const audio::rows::WfmRow::Sound& sound);
	/// @brief Reads @p value into @p sound, keeping what it lacks. @return false on a value it cannot read.
	static bool decode(const serialization::Value& value, audio::rows::WfmRow::Sound& sound);
};

/// @brief The resonator row's sound in the instrument's state.
template <>
struct RowCodec<audio::rows::ResonatorRow> {
	/// @return @p sound as the state's value: its exciter and resonator kinds and the tone.
	[[nodiscard]] static serialization::Value encode(const audio::rows::ResonatorRow::Sound& sound);
	/// @brief Reads @p value into @p sound, keeping what it lacks. @return false on a value it cannot read.
	static bool decode(const serialization::Value& value, audio::rows::ResonatorRow::Sound& sound);
};

} // namespace deluge::instruments::modern::codec
