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
/// @brief The float voice pool's bank shapes: Poly4 banks for every four live parts, one bank for the rest.
export module deluge.instruments.modern.audio.pool:bank_shapes;

import std.compat;
import deluge.dsp.core;

export namespace deluge::instruments::modern::audio::pool {

/// @brief A bank's lane count; None for no remainder bank.
enum class Width : uint8_t {
	None = 0,  ///< No bank.
	Mono = 1,  ///< One lane, f32.
	Poly2 = 2, ///< Two lanes, Pack<f32, 2>.
	Poly4 = 4, ///< Four lanes, Pack<f32, 4>.
};

/// @brief The banks a pool renders: `poly4` full Poly4 banks and one remainder bank.
struct Shapes {
	std::size_t poly4 = 0;         ///< Full Poly4 banks.
	Width remainder = Width::None; ///< The bank for the last parts: Mono for 1, Poly2 for 2, Poly4 for 3 (one parked).

	/// @return The lanes the banks hold.
	[[nodiscard]] constexpr std::size_t lanes() const { return (4 * poly4) + std::to_underlying(remainder); }
	/// @return The Poly4 banks, a Poly4 remainder among them.
	[[nodiscard]] constexpr std::size_t poly4_banks() const { return poly4 + (remainder == Width::Poly4 ? 1 : 0); }
	friend constexpr bool operator==(const Shapes&, const Shapes&) = default;
};

/// @brief The shapes for @p parts live parts.
[[nodiscard]] constexpr Shapes shapes_for(std::size_t parts) {
	constexpr std::array<Width, 4> kRemainder{Width::None, Width::Mono, Width::Poly2, Width::Poly4};
	return {.poly4 = parts / 4, .remainder = kRemainder[parts % 4]};
}

/// @brief Cycles per sample of one bank of each width, as the chain's bench measures them.
struct CostTable {
	dsp::f32 mono = 0.f;  ///< A Mono bank.
	dsp::f32 poly2 = 0.f; ///< A Poly2 bank.
	dsp::f32 poly4 = 0.f; ///< A Poly4 bank.

	/// @brief Both tables' costs added, shape by shape: a voice's and what its parts add.
	[[nodiscard]] friend constexpr CostTable operator+(const CostTable& a, const CostTable& b) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		return {.mono = a.mono + b.mono, .poly2 = a.poly2 + b.poly2, .poly4 = a.poly4 + b.poly4};
	}
};

/// @brief Cycles per sample of rendering @p shapes.
[[nodiscard]] constexpr dsp::f32 cost_of(Shapes shapes, const CostTable& table) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	dsp::f32 cost = static_cast<dsp::f32>(shapes.poly4) * table.poly4;
	switch (shapes.remainder) {
	case Width::Mono:
		cost = cost + table.mono;
		break;
	case Width::Poly2:
		cost = cost + table.poly2;
		break;
	case Width::Poly4:
		cost = cost + table.poly4;
		break;
	case Width::None:
		break;
	}
	return cost;
}

} // namespace deluge::instruments::modern::audio::pool
