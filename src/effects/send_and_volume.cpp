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

#include "effects/send_and_volume.h"
#include "dsp/core/fixed_point_names.h"
#include "dsp/core/stereo_sample.h"
#include "dsp/fixed/vca/send_and_volume.h"
import std;

namespace deluge::effects {

bool SendAndVolume::process(std::span<dsp::StereoSample> block, std::span<dsp::Q<31>> reverb,
                            const SendAndVolumeParams& params) {
	gains_.on<&dsp::fixed::SendAndVolume::set_send>(reverb.data());
	gains_.configure({
	    .post_fx_volume = params.post_fx_volume,
	    .post_reverb_volume = params.post_reverb_volume,
	    .reverb_send = params.reverb_send,
	    .pan = params.pan,
	    .ramp = params.ramp,
	    .stereo = params.stereo,
	});
	gains_.render_block(block, block);
	return params.reverb_send != dsp::Q<31>{};
}

} // namespace deluge::effects
