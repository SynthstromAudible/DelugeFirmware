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

import deluge.instruments.classic.audio.ports;
import std.compat;

/// @brief The firmware adapter behind @ref deluge::instruments::classic::audio::ports::AudioInputPort: exposes
/// AudioEngine's live-input ring, frame clock and plug-state to the (library) live-input DSP. Stateless — all of it
/// lives in AudioEngine; this is the thin seam that keeps the DSP free of that global.
class AudioInputAdapter final : public deluge::instruments::classic::audio::ports::AudioInputPort {
public:
	[[nodiscard]] uint32_t sample_time() const override;
	[[nodiscard]] bool stereo_input_available() const override;
	[[nodiscard]] const int32_t* ring_read_pos() const override;
	[[nodiscard]] const int32_t* ring_begin() const override;
	[[nodiscard]] const int32_t* ring_end() const override;
	void report_hops(int32_t hopsEnded) override;
	void report_shifter_refusal() override;
	/// @return The blocks pitch-shifted voices rendered silent for want of a shifter block, since boot.
	[[nodiscard]] static uint32_t shifterRefusals();
};
