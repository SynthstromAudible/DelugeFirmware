/*
 * Copyright © 2026 Mark Adams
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

#include "model/time_signature.h"

#include <cstdint>

/// The bars of the arrangement's timeline: where each starts, how long it is and its time signature, and the zoom
/// levels that keep the arranger's pads on them.
///
/// For now the whole timeline follows the song's signature. The plan is for each stretch to follow the clips placed
/// there (if they all have the same signature, theirs, otherwise the song's), with bars restarting where the signature
/// changes. Callers therefore ask by position, not for one signature.
class ArrangementMeter {
public:
	/// The smallest zoom, in ticks per pad.
	static constexpr uint32_t kMinZoom = 3;

	ArrangementMeter(const TimeSignature& songSignature, uint32_t fourFourBarLength)
	    : signature_(songSignature), fourFourBarLength_(fourFourBarLength) {}

	struct Bar {
		/// Counting from 0 at the start of the arrangement.
		uint32_t index;
		uint32_t start;
		uint32_t length;
		TimeSignature signature;
		/// The length of one of the bar's beats.
		uint32_t beatLength;
	};

	/// The bar holding pos.
	[[nodiscard]] Bar barAt(uint32_t pos) const;

	/// The zoom level at or below zoom, at pos. Levels shorter than a bar are 3 << n ticks that divide the bar, so a
	/// pad never straddles a barline; then come 1, 2, 4… bars. In 4/4, these are the powers of two the arranger always
	/// had.
	[[nodiscard]] uint32_t snapZoom(uint32_t zoom, uint32_t pos) const;
	/// The next level in from zoom, at pos, or kMinZoom if there's none.
	[[nodiscard]] uint32_t zoomIn(uint32_t zoom, uint32_t pos) const;
	/// The next level out from zoom, at pos.
	[[nodiscard]] uint32_t zoomOut(uint32_t zoom, uint32_t pos) const;
	/// How many bars a pad covers at zoom (a level, at pos), or 0 if a pad is shorter than a bar.
	[[nodiscard]] uint32_t barsPerPad(uint32_t zoom, uint32_t pos) const;

private:
	[[nodiscard]] uint32_t barLength() const { return signature_.barLength(fourFourBarLength_); }

	TimeSignature signature_;
	uint32_t fourFourBarLength_;
};
