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

#include "effects/chain_core.h"

#include "dsp/core/fixed_point.h"
#include "dsp/core/stereo_sample.h"
#include "effects/delay_arena.h"
#include "effects/granular.h"
#include "effects/mod_fx.h"
#include "effects/state.h"
#include "effects/words.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace deluge::effects {

CoreChange ChainCore::prepare(const EffectStates& next) {
	return {.ring = mod_fx_.prepare(next.mod_fx.type),
	        .grain = granular_.prepare(next.mod_fx.type),
	        .delay = delay_.prepare(next.delay.type)};
}

void ChainCore::commit(const EffectStates& next, CoreChange& change, std::size_t delay_reserve) {
	mod_fx_.commit(next.mod_fx.type, change.ring);
	granular_.commit(next.mod_fx.type, change.grain);
	delay_.commit(next.delay.type, change.delay, delay_reserve);
}

void ChainCore::finish(CoreChange& change) {
	delay_.finish(change.delay);
	granular_.finish(change.grain);
	mod_fx_.finish(change.ring);
}

ChainCore::ChainCore(RingAllocator mod_fx_allocator, RingAllocator granular_allocator, EnterGrain enter,
                     DelayArena& arena, std::optional<dsp::Q<27>> last_post_reverb_volume)
    : delay_{arena}, mod_fx_{mod_fx_allocator}, granular_{granular_allocator, enter},
      send_and_volume_{last_post_reverb_volume} {
}

void ChainCore::render_fx(std::span<dsp::StereoSample> block, const FxInputs& in, dsp::Q<27>& post_fx_volume,
                          bool sound, ReverbSend send) {
	if (in.mod_fx_type == ModFxType::Grain) {
		granular_.render(block,
		                 {
		                     // The grain reads the rate param's word as a signed knob.
		                     .rate = dsp::reinterpret_bits<dsp::Q<31>>(in.mod_fx_rate),
		                     .mix = in.mod_fx_depth,
		                     .density = in.mod_fx_offset,
		                     .randomness = in.mod_fx_feedback,
		                     .send_amount = grain_send_amount(post_fx_volume, in.grain_send),
		                     .sound = sound,
		                 },
		                 post_fx_volume, send.first(block.size()), *in.noise);
	}
	else {
		mod_fx_.render(block,
		               {
		                   .active = in.mod_fx_type,
		                   .rate = in.mod_fx_rate,
		                   .depth = in.mod_fx_depth,
		                   .offset = in.mod_fx_offset,
		                   .feedback = in.mod_fx_feedback,
		                   .stereo = in.stereo,
		                   .sound = sound,
		               },
		               post_fx_volume, *in.noise);
	}
	equalizer_.process(block, in.eq);
	delay_.process(block, in.delay, in.stereo);
}

void ChainCore::soft_off_grain(const FxInputs& in) {
	if (in.mod_fx_type != ModFxType::Grain && in.settings->mod_fx.type == ModFxType::Grain) {
		granular_.start_skipping_rendering();
	}
}

bool ChainCore::has_tail(ModFxType type) const {
	return type != ModFxType::None || compressor_.dsp().threshold() > dsp::Q<31>{};
}

int32_t ChainCore::tail_frames(ModFxType type) const {
	// A dimension rings on as briefly as a chorus, where it took the feedback types' tail before main #5385
	const int32_t mod_fx_frames = type == ModFxType::Grain ? granular_.samples_to_shutdown() : mod_fx_tail_frames(type);
	return std::max(mod_fx_frames, static_cast<int32_t>(compressor_.dsp().release_ms() * kFramesPerMs));
}

void ChainCore::start_skipping() {
	granular_.start_skipping_rendering();
}

void ChainCore::catch_up(int32_t frames_off, dsp::UQ<32> mod_fx_rate, const SidechainState& sidechain,
                         uint32_t tick_inverse, dsp::Q<31> last_hit_strength, uint32_t frames_since_hit) {
	mod_fx_.tick(frames_off, mod_fx_rate);
	if (last_hit_strength != dsp::Q<31>{}) {
		sidechain_.register_hit_retrospectively(last_hit_strength, frames_since_hit, sidechain, tick_inverse);
	}
	// The post-reverb volume's last value is from before skipping: don't ramp from it
	send_and_volume_.forget();
}

} // namespace deluge::effects
