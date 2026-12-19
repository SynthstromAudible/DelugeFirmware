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

#include "dsp/fixed/osc/sid/waves.h"

namespace deluge::dsp::fixed::sid {

float wave_mean(Wave wave, Chip chip, uint32_t pulse_width) {
	const CombinedWaves& waves = combined_waves(chip);
	pulse_width &= 0xFFF;
	uint32_t sum = 0;
	switch (wave) {
	case Wave::TRIANGLE:
	case Wave::SAW:
		return 2047.5f; // every value equally often
	case Wave::NOISE:
		return 2040.f; // 8 bits, the output's top 8: (0 to 255) · 16
	case Wave::PULSE:
		return static_cast<float>(4096 - pulse_width) * (4095.f / 4096.f);
	case Wave::SAW_TRIANGLE:
		sum = waves.saw_triangle.before(4096) << 4;
		break;
	case Wave::PULSE_TRIANGLE:
		// Entries 0 up to 2047 on the way up, then back down: from a pulse width in the first half, the rest of the way
		// up and all the way down; in the second, the last 4096 − pulse width entries of the way down
		sum = (pulse_width < 2048 ? (2 * waves.pulse_triangle.before(2048)) - waves.pulse_triangle.before(pulse_width)
		                          : waves.pulse_triangle.before(4096 - pulse_width))
		      << 4;
		break;
	case Wave::PULSE_SAW:
		sum = (waves.pulse_saw.before(4096) - waves.pulse_saw.before(pulse_width)) << 4;
		break;
	case Wave::PULSE_SAW_TRIANGLE:
		sum = (waves.pulse_saw_triangle.before(4096) - waves.pulse_saw_triangle.before(pulse_width)) << 4;
		break;
	}
	return static_cast<float>(sum) * (1.f / 4096.f);
}

} // namespace deluge::dsp::fixed::sid
