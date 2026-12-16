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

#include "effects/fx_section.h"
#include "dsp/core/fixed_point.h"
#include "dsp/core/stereo_sample.h"
#include "effects/chain_core.h"
#include "effects/compressor.h"
#include "effects/delay_arena.h"
#include "effects/granular.h"
#include "effects/mod_fx.h"
#include "effects/state.h"

#include <array>
#include <optional>
#include <span>
#include <string_view>

namespace deluge::effects {

namespace {
constexpr std::array<std::string_view, 6> kOrder{"bitcrush", "mod_fx", "eq", "delay", "stutter", "compressor"};
} // namespace

FxSection::FxSection(RingAllocator mod_fx_allocator, RingAllocator granular_allocator, DelayArena& arena)
    : core_{mod_fx_allocator, granular_allocator, EnterGrain::Clear, arena, std::nullopt} {
}

bool FxSection::process(std::span<dsp::StereoSample> block, const FxSectionInputs& in, ReverbSend send) {
	const EffectStates& settings = *in.fx.settings;
	core_.send_and_volume().prime(in.post_reverb_volume);

	dsp::Q<27> post_fx_volume =
	    scale_shr_floor(in.post_fx_volume, core_.bitcrush().process(block, in.bitcrush).volume_shift);
	// A sound's type in effect is its setting: it has no soft off.
	FxInputs fx = in.fx;
	fx.mod_fx_type = settings.mod_fx.type;
	core_.render_fx(block, fx, post_fx_volume, in.sound, send);
	if (in.stutter != nullptr) {
		in.stutter->render(block, in.stutter_rate);
	}

	const bool sent = core_.send_and_volume().process(block, send.first(block.size()),
	                                                  {.post_fx_volume = post_fx_volume,
	                                                   .post_reverb_volume = in.post_reverb_volume,
	                                                   .reverb_send = in.reverb_send,
	                                                   .pan = dsp::Q<31>{},
	                                                   .ramp = true,
	                                                   .stereo = in.fx.stereo});

	Compressor& compressor = core_.compressor();
	compressor.configure(settings.compressor);
	compressor.dsp().set_threshold(in.compressor_threshold); // a sound's threshold is its param
	if (in.compressor_threshold > dsp::Q<31>{}) {
		// The Q27 volume's word read as the 3.29 final volume, a quarter, as it is tuned.
		compressor.dsp().render_volume_neutral(block, reinterpret_bits<dsp::Q<29>>(post_fx_volume));
	}
	else {
		compressor.dsp().reset();
	}
	return sent;
}

std::span<const std::string_view> FxSection::order() {
	return kOrder;
}

} // namespace deluge::effects
