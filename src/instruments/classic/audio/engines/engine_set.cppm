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

export module deluge.instruments.classic.audio.engines:engine_set;

import std;
import deluge.instruments.classic.audio.backend;
import deluge.instruments.classic.audio.engine_table;
import deluge.instruments.classic.types;
import :dx7;
import :fm;
import :ring_mod;
import :subtractive;

namespace deluge::instruments::classic::audio::engines::detail {

/// @brief The engine that plays a row of the engine table: one specialisation per row, so a row with none fails to
/// compile here.
template <class Row>
struct EngineOf;

template <>
struct EngineOf<engine_table::SubtractiveRow> {
	using type = SubtractiveEngine;
};

template <>
struct EngineOf<engine_table::RingModRow> {
	using type = RingModEngine;
};

template <>
struct EngineOf<engine_table::FmRow> {
	using type = FMEngine;
};

template <>
struct EngineOf<engine_table::Dx7Row> {
	using type = Dx7Engine;
};

template <class Rows>
struct EnginesOf;

template <class... Rows>
struct EnginesOf<std::tuple<Rows...>> {
	using type = std::tuple<typename EngineOf<Rows>::type...>;
};

} // namespace deluge::instruments::classic::audio::engines::detail

export namespace deluge::instruments::classic::audio::engines {

/// @brief One of each engine in the engine table, and the factory that picks one by synth mode. Every engine keeps
/// its state while another plays, so a voice whose sound changes mode while it sounds (an undo, a preset applied)
/// carries each engine's state over the change.
class EngineSet {
public:
	/// @brief The engine of @p mode's row; the first row's for a mode no row names.
	[[nodiscard]] constexpr backend::Engine& for_mode(instruments::classic::types::SynthMode mode) {
		backend::Engine* chosen = &std::get<0>(engines_);
		(void)backend::find_row<engine_table::EngineRows>([&]<class Row>(Row) {
			if (Row::kMode != mode) {
				return false;
			}
			chosen = &of<Row>();
			return true;
		});
		return *chosen;
	}
	/// @brief The engine of @p Row.
	template <class Row>
	[[nodiscard]] constexpr detail::EngineOf<Row>::type& of() {
		return std::get<typename detail::EngineOf<Row>::type>(engines_);
	}
	/// @brief FM, whose modulator levels the voice keeps current in every mode.
	[[nodiscard]] constexpr FMEngine& fm() { return of<engine_table::FmRow>(); }

private:
	detail::EnginesOf<engine_table::EngineRows>::type engines_;
};

} // namespace deluge::instruments::classic::audio::engines
