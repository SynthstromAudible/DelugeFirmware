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

/// @file
/// @brief Compiles a layer's cables into a Program (interaction tier).
export module deluge.instruments.modern.audio.matrix:compiler;

import std;
import :descriptors;
import :program;

export namespace deluge::instruments::modern::audio::matrix {

/// @brief The scopes of a layer's modulators: a part LFO or a part envelope is a part source.
struct ModulatorScopes {
	std::array<ModScope, 4> lfos{};
	std::array<ModScope, 4> envs{};
};

/// @brief @p cables over @p dests into @p out: each param cable in its destination's scope's pass, each depth cable
/// in the pass of the cable whose slot it targets, depth cables first, param cables by destination (in the order
/// given within one).
/// @return NONE, or why it refused (@p out is then empty).
[[nodiscard]] CompileError compile(std::span<const Cable> cables, std::span<const Destination> dests,
                                   const ModulatorScopes& scopes, Program& out);

/// @brief Whether @p source is a part source, given the modulators' scopes.
[[nodiscard]] bool is_part_source(Source source, const ModulatorScopes& scopes);

} // namespace deluge::instruments::modern::audio::matrix
