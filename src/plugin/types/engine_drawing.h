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

import std.compat;

/// @file
/// @brief Which drawing an engine shows: its overview, or what a turned param shows. Each engine's drawing library
/// names its own (the table lives with the engine); the engine-view port carries the name to the scenes as plain data.
namespace deluge::plugin {

/// @brief One engine drawing, as the views draw them (src/ui/views/oled/engines.cppm).
enum class DrawingKind : uint8_t {
	None,              ///< Nothing to draw.
	CyclePair,         ///< Two cycles, the first solid over the second dotted.
	Cycle,             ///< One cycle over a dotted one.
	OpGrid,            ///< Wavetable FM's from→to grid with each carrier's output.
	OpBoxes,           ///< Operator boxes, each filled to its level.
	Table,             ///< A wavetable's ridgeline at a position.
	ResonatorString,   ///< A string between two bridges.
	ResonatorObject,   ///< A struck object (bar, bell, drum, plate).
	ResonatorBowed,    ///< A bowed string.
	ResonatorBody,     ///< A body's modes.
	Sample,            ///< A waveform with a mark per sounding voice.
	TurnedCycle,       ///< The cycle as a turned value makes it.
	TurnedTable,       ///< The ridgeline at a turned position.
	TurnedObject,      ///< The object as a turned value makes it.
	TurnedModes,       ///< The first modes at a turned position.
	TurnedDecay,       ///< The decay from the strike, −60 dB marked.
	TurnedSignedDepth, ///< A signed depth, its sign shown.
	TurnedString,      ///< The string as a turned value makes it.
};

} // namespace deluge::plugin
