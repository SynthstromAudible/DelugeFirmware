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

export module deluge.instruments.classic.audio.ports:input_ring;

import deluge.dsp.fixed.pitch_shift;
import :audio_input;

export namespace deluge::instruments::classic::audio::ports {

/// @brief The block's view of the input ring through @p port, as the live-input kernels read it.
[[nodiscard]] inline dsp::fixed::pitch_shift::InputRing ring_of(const AudioInputPort& port) {
	return {.begin = port.ring_begin(),
	        .end = port.ring_end(),
	        .read_pos = port.ring_read_pos(),
	        .now = port.sample_time()};
}

} // namespace deluge::instruments::classic::audio::ports
