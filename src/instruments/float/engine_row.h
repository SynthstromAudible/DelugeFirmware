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

import deluge.instruments.modern.state;
#include "plugin/instrument.h"
#include "plugin/types/param.h"
#include "serialization/value.h"
import deluge.instruments.modern.audio.pool;

import std.compat;
import deluge.dsp.vector;
import deluge.dsp.fp.envelope;

/// @file
/// @brief A float engine row: a whole voice chain for the float voice pool, its sound (the choices that pick code),
/// its own params, the per-part numbers it writes each block, and what it books.
namespace deluge::instruments::fp {

/// @brief What a part's controls read besides the params: its note and its note's expressions.
struct PartInput {
	instruments::modern::audio::pool::NoteOn on{}; ///< The part's note, velocity and unison place.
	float tuning = 0.f;                            ///< Semitones, −128 to 128 (MPE X).
	float brightness = 0.f;                        ///< 0 to 1 (MPE Y).
	float pressure = 0.f;                          ///< 0 to 1 (MPE Z).
	bool released = false;                         ///< Its note is off.
	uint32_t release_at = 0;                       ///< In the block its note goes off: the sample it goes off on.
};

/// @brief What a row's conversions read from the instrument's activation.
struct RowContext {
	float sample_rate = 44100.f; ///< Hz.
	uint32_t max_block = 128;    ///< The instrument's block: a steal's, cull's or replaced pool's fade lasts one.
};

/// @brief A float engine row.
/// @details Chain is the pool's stages; Sound the code-path choices; Shared the pool's per-stage code paths, built from
/// the sound and the params that live in it (shared_param); Settings what a part runs its amp envelope by, built from
/// the program the instrument hands it; BlocksT<V> a bank's block controls (Blocks one part's). controls builds a
/// bank's at once, lane l from the row's values (by id, as V) and the note of parts[l]. params() are the row's own,
/// numbered from 0; values holds them by id. encode_sound and decode_sound write and read the sound in the instrument's
/// state (decode keeps what the value lacks; false on a value it cannot read). prepare() builds what the row's voices
/// read and no one else does yet (tables), once, off the audio tier; a second call does nothing. reads_table says
/// whether oscillator k (any k below kMaxRowTables: a row answers false past its own) of a sound reads a user table
/// (the layer then leases its path); set_table gives it the table's view (a ResourceKind::FloatWavetable or
/// FloatWavetable2D view, or null: silence). table_kind says which kind
/// oscillator k's table is, table_rate the render rate it reads it at (1 or 2: its request carries the rate a built-in
/// is built for), and default_tables a new layer's table paths (built-ins), by slot.
template <class R>
concept float_engine_row =
    requires(const R::Sound& sound, const R::Shared& shared, std::span<const float> values,
	         std::span<const dsp::Pack<float, 2>> pair_values, std::span<const dsp::Pack<float, 4>> bank_values,
	         std::span<const PartInput, 1> part, std::span<const PartInput, 2> pair, std::span<const PartInput, 4> bank,
	         const RowContext& context, R::Blocks& blocks, R::template BlocksT<dsp::Pack<float, 2>>& pair_blocks,
	         R::template BlocksT<dsp::Pack<float, 4>>& bank_blocks, plugin::ParamId id, const dsp::fp::Program& amp) {
	    typename R::Chain;
	    { R::kName } -> std::convertible_to<std::string_view>;
	    { R::params() } -> std::same_as<std::span<const plugin::FloatParam>>;
	    { R::shared_for(sound, values, context) } -> std::same_as<typename R::Shared>;
	    { R::settings_for(sound, amp, context) } -> std::same_as<typename R::Settings>;
	    { R::line_bytes(sound) } -> std::same_as<std::size_t>;
	    { R::costs_for(sound) } -> std::same_as<instruments::modern::audio::pool::CostTable>;
	    R::template controls<float>(shared, values, part, context, blocks);
	    R::template controls<dsp::Pack<float, 2>>(shared, pair_values, pair, context, pair_blocks);
	    R::template controls<dsp::Pack<float, 4>>(shared, bank_values, bank, context, bank_blocks);
	    { R::shared_param(id) } -> std::same_as<bool>;
	    { R::reads_table(sound, std::size_t{}) } -> std::same_as<bool>;
	    R::set_table(std::declval<typename R::Sound&>(), std::size_t{}, static_cast<const void*>(nullptr));
	    { R::table_kind(sound, std::size_t{}) } -> std::same_as<plugin::ResourceKind>;
	    { R::table_rate(sound, std::size_t{}) } -> std::same_as<uint32_t>;
	    { R::default_tables() } -> std::same_as<std::array<std::string_view, modern::state::kMaxRowTables>>;
	    { R::encode_sound(sound) } -> std::same_as<serialization::Value>;
	    {
		    R::decode_sound(std::declval<const serialization::Value&>(), std::declval<typename R::Sound&>())
	    } -> std::same_as<bool>;
    };

} // namespace deluge::instruments::fp
