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

#include "dsp/core/fixed_point.h"
#include "dsp/core/mono.h"
#include "dsp/core/stereo_sample.h"
#include "dsp/fixed/vca/send_and_volume.h"

#include <cstdint>
#include <optional>
#include <span>

namespace deluge::effects {

/// @brief One block's send and volume: the volumes the owner resolved (Q27: 2^27 unity), its Q31 send, its pan (Q31, 0
/// is the centre), whether to ramp the post-reverb volume from the last block's, and whether the engine renders in
/// stereo (pan applies only then).
struct SendAndVolumeParams {
	dsp::Q<27> post_fx_volume{};
	dsp::Q<27> post_reverb_volume{};
	dsp::Q<31> reverb_send{};
	dsp::Q<31> pan{};
	bool ramp{false};
	bool stereo{true};
};

/// @brief Sends to the reverb, then applies the post-FX and post-reverb volume with pan, ramping the post-reverb
/// volume across the block from the last block's.
class SendAndVolume {
public:
	/// @brief Ramps first from @p last_post_reverb_volume; without one, prime() fills it in.
	/// @param last_post_reverb_volume The volume to ramp from, or std::nullopt for unset.
	explicit SendAndVolume(std::optional<dsp::Q<27>> last_post_reverb_volume = dsp::Q<27>{}) {
		gains_.on<&dsp::fixed::SendAndVolume::start_from>(
		    last_post_reverb_volume.value_or(dsp::fixed::SendAndVolume::kUnset));
	}

	/// @brief Adds the send to @p reverb and applies the volumes to @p block in place; returns whether anything was
	/// sent (the engine notes when reverb last ran).
	/// @param block  The frames to apply the volumes to, in place.
	/// @param reverb The reverb input the send is added to, one value per frame of @p block.
	/// @param params The block's volumes, send and pan.
	/// @return True if anything was sent to the reverb.
	[[nodiscard]] bool process(std::span<dsp::StereoSample> block, std::span<dsp::Q<31>> reverb,
	                           const SendAndVolumeParams& params);

	/// @brief Before a first block: ramp from @p post_reverb_volume, if nothing has been ramped from yet.
	/// @param post_reverb_volume The volume to ramp from, Q27.
	void prime(dsp::Q<27> post_reverb_volume) { gains_.on<&dsp::fixed::SendAndVolume::prime>(post_reverb_volume); }

	/// @brief Forget the last block's volume: the next prime() sets it.
	void forget() { gains_.on<&dsp::fixed::SendAndVolume::forget>(); }

private:
	dsp::Mono<dsp::fixed::SendAndVolume> gains_; ///< The volumes and the ramp's start.
};

} // namespace deluge::effects
