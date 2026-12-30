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

#include "modulation/params/param.h"
#include "plugin/types/engine_drawing.h"
#include "plugin/types/engine_view.h"

/// @file
/// @brief The classic engines' drawing data: a source's cycle, ring mod's product, and the FM and DX7 operator boxes.
/// Pure, on the UI task, into the caller's buffers; `params` is the engine-view record's: the matrix's values by
/// local param id, as floats.
export module deluge.instruments.classic.drawing:classic;

import std.compat;
import deluge.instruments.classic.types;

export namespace deluge::instruments::classic::drawing {

/// @brief One operator box: its level and whether it is heard.
struct OpBoxLevel {
	float level;  ///< 0..1.
	bool carrier; ///< It writes the output.
};

/// @brief A modulation link between two DX7 operators, by index (op 1 at 0).
struct DxLink {
	uint8_t from;
	uint8_t to;
};

/// @brief One cycle of source @p source (0 or 1), `out.size()` samples at the note's pitch, through the classic
/// source's own render at its pulse width, scaled to peak 1. A type with no cycle of its own (wavetable, sample,
/// DX7, the inputs) fills NaN; a supersaw draws its saw.
void source_cycle(instruments::classic::types::OscType type, std::span<const float> params, uint8_t source,
                  std::span<float> out);

/// @brief Ring mod's cycle: source 0 as @p a times source 1 as @p b, both at the note's pitch, scaled to peak 1;
/// NaN when either has no cycle of its own.
void ring_cycle(instruments::classic::types::OscType a, instruments::classic::types::OscType b,
                std::span<const float> params, std::span<float> out);

/// @brief Classic FM's boxes: `[0]`, `[1]` modulators 1 and 2, `[2]`, `[3]` carriers 1 and 2; each level its volume
/// param (÷ 2^31) times its envelope level in @p extra at the same index (NaN or missing reads 1), held to 0..1.
void fm_boxes(std::span<const float> params, std::span<const float> extra, std::array<OpBoxLevel, 4>& out);

/// @brief DX7 @p algorithm (0 to 31; past it, the last)'s boxes, op k + 1 at k, each level `extra[k]` (0..1, NaN
/// reads 0), carriers those writing the output; @p links the modulation links, @p link_count of them, from the
/// engine's own routing table; @p feedback the operator reading the feedback loop, −1 for none.
void dx7_boxes(uint8_t algorithm, std::span<const float> extra, std::array<OpBoxLevel, 6>& out,
               std::array<DxLink, 8>& links, uint8_t& link_count, int8_t& feedback);

/// @brief The overview @p kind's classic engine shows: two cycles (subtractive), the product over osc 1 (ring mod),
/// the op boxes (FM, DX7), the ridgeline (a wavetable oscillator), the waveform (a sample); None for any other kind.
[[nodiscard]] plugin::DrawingKind overview_for(plugin::EngineKind kind);
/// @brief What @p kind's classic engine shows while local param @p param_id is turned: the cycle for a pulse width
/// (subtractive, ring mod), the ridgeline for a wave index (a wavetable oscillator); None for any other.
[[nodiscard]] plugin::DrawingKind drawing_for(plugin::EngineKind kind, uint32_t param_id);

/// @brief How many local params a classic sound's engine view carries.
inline constexpr std::size_t kLocalParams = modulation::params::LOCAL_LAST;
/// @brief The source a turned local param @p param_id draws: 1 for oscillator B's pulse width or wave index, else 0.
[[nodiscard]] uint8_t turned_source(uint32_t param_id);
/// @brief Where source @p source's wave index stands across a table's frames, 0 to 1, from @p params (the bipolar
/// word, the middle at 0); 0.5 when it is missing.
[[nodiscard]] float table_position(std::span<const float> params, uint8_t source);

/// @brief Lays out a sample's play positions for the record's `extra`: the newest at [0], then older, NaN past them.
/// @param oldest_first The voices' positions in the voice list's order, oldest first; past @p out 's size, the
///        oldest are dropped.
/// @note Inline: the render calls it, and this library's code is placed in SDRAM.
inline void newest_first(std::span<const float> oldest_first, std::span<float, 8> out) {
	std::ranges::fill(out, std::numeric_limits<float>::quiet_NaN());
	const size_t count = std::min(oldest_first.size(), out.size());
	for (size_t k = 0; k < count; ++k) {
		out[k] = oldest_first[oldest_first.size() - 1 - k];
	}
}

} // namespace deluge::instruments::classic::drawing
