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
#include "project/cv_mode.h"

import std.compat;

namespace deluge::project {

CvPlayModes cv_channel_modes(int32_t channel) noexcept {
	CvPlayModes modes;
	switch (channel) {
	case 1:
		modes.gate[1] = CvGate::Gate;
		modes.cv[1] = CVMode::PITCH;
		break;
	case 2:
		modes.gate = {CvGate::Gate, CvGate::Trigger};
		modes.cv = {CVMode::PITCH, CVMode::AFTERTOUCH};
		break;
	default:
		modes.gate[0] = CvGate::Gate;
		modes.cv[0] = CVMode::PITCH;
		break;
	}
	return modes;
}

CvPlayModes cv_play_modes(int32_t channel, CVMode cv2_source) noexcept {
	CvPlayModes modes = cv_channel_modes(channel);
	modes.cv[1] = cv2_source;
	return modes;
}

} // namespace deluge::project
