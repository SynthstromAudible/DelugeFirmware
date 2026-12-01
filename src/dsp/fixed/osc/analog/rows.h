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

#include "dsp/fixed/osc/analog/cores/saw.h"
#include "dsp/fixed/osc/analog/cores/sine.h"
#include "dsp/fixed/osc/analog/cores/square.h"
#include "dsp/fixed/osc/analog/warps/fm.h"
#include "dsp/fixed/osc/analog/warps/ring.h"
#include "dsp/fixed/osc/analog/warps/sync.h"
#include <cstddef>
#include <cstdint>
#include <tuple>
#include <utility>

/// @file
/// @brief The oscillators and warps there are, one row each. Adding one is its struct and its row here.
namespace deluge::dsp::fixed::analog {

/// The oscillator type pad
enum class Model : uint8_t {
	SAW,
	SINE,
	SQUARE,
};
inline constexpr size_t kNumModels = 3;

/// The warper type pad
enum class WarpType : uint8_t {
	OFF,
	FM,
	SYNC,
	RING,
};
inline constexpr size_t kNumWarpTypes = 4; // OFF has no row

/// A row: the enum value a pad sets, and the type it stands for
template <auto kKey, class T>
struct Row {
	static constexpr auto key = kKey;
	using Type = T;
};

using CoreRows = std::tuple<Row<Model::SAW, SawCore>, Row<Model::SINE, SineCore>, Row<Model::SQUARE, SquareCore>>;
using WarpRows = std::tuple<Row<WarpType::FM, FmWarp>, Row<WarpType::SYNC, SyncWarp>, Row<WarpType::RING, RingWarp>>;

namespace rows_internal {

/// Whether every value from @p first to @p count − 1 has exactly one row in @p Rows
template <class Rows, class Key>
constexpr bool covers(size_t first, size_t count) {
	return [&]<size_t... I>(std::index_sequence<I...>) {
		for (size_t value = first; value < count; value++) {
			const size_t rows =
			    (static_cast<size_t>(std::tuple_element_t<I, Rows>::key == static_cast<Key>(value)) + ... + 0);
			if (rows != 1) {
				return false;
			}
		}
		return std::tuple_size_v<Rows> == count - first;
	}(std::make_index_sequence<std::tuple_size_v<Rows>>{});
}

} // namespace rows_internal

static_assert(rows_internal::covers<CoreRows, Model>(0, kNumModels), "every Model needs exactly one row");
static_assert(rows_internal::covers<WarpRows, WarpType>(1, kNumWarpTypes), "every WarpType but OFF needs one row");

/// Call @p f.template operator()<Type>() with the type of @p key's row in @p Rows.
/// @return false if no row has @p key
template <class Rows, class Key, class F>
[[gnu::always_inline]] inline bool with_row(Key key, F&& f) {
	// The inner lambda forced inline too: with a few rows GCC otherwise makes it a call, every block
	return [&]<size_t... I>(std::index_sequence<I...>) __attribute__((always_inline)) {
		return ((key == std::tuple_element_t<I, Rows>::key
		             ? (f.template operator()<typename std::tuple_element_t<I, Rows>::Type>(), true)
		             : false)
		        || ...);
	}(std::make_index_sequence<std::tuple_size_v<Rows>>{});
}

} // namespace deluge::dsp::fixed::analog
