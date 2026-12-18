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

#include "model/arrangement_meter.h"

ArrangementMeter::Bar ArrangementMeter::barAt(uint32_t pos) const {
	const uint32_t length = barLength();
	const uint32_t index = pos / length;
	return Bar{
	    .index = index,
	    .start = index * length,
	    .length = length,
	    .signature = signature_,
	    .beatLength = fourFourBarLength_ / signature_.unit,
	};
}

uint32_t ArrangementMeter::snapZoom(uint32_t zoom, uint32_t /*pos*/) const {
	const uint32_t bar = barLength();
	if (zoom >= bar) {
		uint32_t level = bar;
		while ((level << 1) <= zoom) {
			level <<= 1;
		}
		return level;
	}
	// The largest 3 << n at or below zoom that divides the bar. Once one doesn't divide it, none larger does.
	uint32_t level = kMinZoom;
	while ((level << 1) <= zoom && (bar % (level << 1)) == 0) {
		level <<= 1;
	}
	return level;
}

uint32_t ArrangementMeter::zoomIn(uint32_t zoom, uint32_t pos) const {
	const uint32_t bar = barLength();
	const uint32_t level = snapZoom(zoom, pos);
	if (level > bar) {
		return level >> 1;
	}
	if (level == bar) {
		return snapZoom(bar - 1, pos);
	}
	return (level > kMinZoom) ? (level >> 1) : kMinZoom;
}

uint32_t ArrangementMeter::zoomOut(uint32_t zoom, uint32_t pos) const {
	const uint32_t bar = barLength();
	const uint32_t level = snapZoom(zoom, pos);
	if (level >= bar) {
		return level << 1;
	}
	const uint32_t next = level << 1;
	return (next < bar && (bar % next) == 0) ? next : bar;
}

uint32_t ArrangementMeter::barsPerPad(uint32_t zoom, uint32_t /*pos*/) const {
	return zoom / barLength();
}
