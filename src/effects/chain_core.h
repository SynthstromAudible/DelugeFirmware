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

#include "base/sample_rate.h"
#include "dsp/core/fixed_point.h"
#include "dsp/core/stereo_sample.h"
#include "dsp/fixed/noise/cong.h"
#include "effects/bitcrush.h"
#include "effects/compressor.h"
#include "effects/delay.h"
#include "effects/delay_arena.h"
#include "effects/equalizer.h"
#include "effects/granular.h"
#include "effects/mod_fx.h"
#include "effects/send_and_volume.h"
#include "effects/sidechain.h"
#include "effects/state.h"
#include "effects/words.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace deluge::effects {

/// @brief The reverb send a chain adds into: one sample per frame of the block; the engine's reverb reads it.
using ReverbSend = std::span<dsp::Q<31>>;

/// @brief What every home's mod FX, EQ and delay read for one block, as the owner resolved them from its params.
struct FxInputs {
	/// The owner's render copy of its effect settings. Never null.
	const EffectStates* settings;
	/// The mod FX type in effect this block: a host chain's is NONE while its selected knob is at its minimum (its
	/// soft off); a sound's is its setting.
	ModFxType mod_fx_type;
	dsp::UQ<32> mod_fx_rate;    ///< The rate param's final value, per frame.
	dsp::Q<31> mod_fx_depth;    ///< The depth param's final value.
	dsp::Q<31> mod_fx_offset;   ///< The offset knob.
	dsp::Q<31> mod_fx_feedback; ///< The feedback knob.
	EqualizerParams eq;
	Delay::State delay;    ///< The block's working state, which the owner set up on the chain's delay.
	bool stereo;           ///< Whether the engine renders in stereo.
	dsp::Q<31> grain_send; ///< The granular's reverb send before the post-FX volume scales it, Q31.
	/// The synth's noise stream: the filters, mod FX and grain draw from it, written back after each block. Never null
	/// once built.
	dsp::fixed::Cong* noise = nullptr;
};

/// @brief The granular's reverb send: the post-FX volume times the send knob.
/// @param post_fx_volume The owner's post-FX volume, Q27: 2^27 unity.
/// @param send The send knob, Q31.
/// @return The Q26 product moved to the Q31 send, holding at full scale where volume × send reaches 1.0.
[[nodiscard]] inline dsp::Q<31> grain_send_amount(dsp::Q<27> post_fx_volume, dsp::Q<31> send) {
	return mul_as_sat<dsp::Q<31>>(post_fx_volume, send);
}

/// @brief What a change of effect types takes from the components that hold memory for their type: the mod FX's ring,
/// the granular's blocks and the delay's tapes. ChainCore::prepare makes it, commit swaps it in, finish frees what it
/// replaced.
struct CoreChange {
	RingChange ring;           ///< The mod FX's ring.
	GranularBlockChange grain; ///< The granular's State and ring.
	DelayChange delay;         ///< The delay's tapes.
};

/// @brief The effect components every home has, and the mod FX, EQ and delay stage they share.
///
/// A home's runtime (FxSection, TrackChain, MasterChain) owns one and adds the components only it has. The owner
/// reaches the components by name for its hand-overs (the mod FX and granular types, the delay's type and reserves).
class ChainCore {
public:
	/// @param mod_fx_allocator Where the mod FX's ring comes from.
	/// @param granular_allocator Where the granular's State and ring come from.
	/// @param enter What entering Grain does to the granular: Clear for a sound, Keep for a host chain.
	/// @param arena Where the delay's tapes come from.
	/// @param last_post_reverb_volume The send and volume's first ramp start; std::nullopt leaves it for the first
	/// block.
	ChainCore(RingAllocator mod_fx_allocator, RingAllocator granular_allocator, EnterGrain enter, DelayArena& arena,
	          std::optional<dsp::Q<27>> last_post_reverb_volume);
	ChainCore(const ChainCore&) = delete;
	ChainCore& operator=(const ChainCore&) = delete;

	[[nodiscard]] Equalizer& equalizer() { return equalizer_; }
	[[nodiscard]] const Equalizer& equalizer() const { return equalizer_; }
	[[nodiscard]] Delay& delay() { return delay_; }
	[[nodiscard]] const Delay& delay() const { return delay_; }
	[[nodiscard]] Bitcrush& bitcrush() { return bitcrush_; }
	[[nodiscard]] const Bitcrush& bitcrush() const { return bitcrush_; }
	[[nodiscard]] ModFx& mod_fx() { return mod_fx_; }
	[[nodiscard]] const ModFx& mod_fx() const { return mod_fx_; }
	[[nodiscard]] Granular& granular() { return granular_; }
	[[nodiscard]] const Granular& granular() const { return granular_; }
	[[nodiscard]] Compressor& compressor() { return compressor_; }
	[[nodiscard]] const Compressor& compressor() const { return compressor_; }
	[[nodiscard]] Sidechain& sidechain() { return sidechain_; }
	[[nodiscard]] const Sidechain& sidechain() const { return sidechain_; }
	[[nodiscard]] SendAndVolume& send_and_volume() { return send_and_volume_; }
	[[nodiscard]] const SendAndVolume& send_and_volume() const { return send_and_volume_; }

	/// @brief The first step of a type change: what the mod FX, granular and delay need for @p next's types, allocated
	/// while the render still runs on the old ones.
	/// @param next The settings taking effect.
	/// @return The change, for commit and then finish.
	[[nodiscard]] CoreChange prepare(const EffectStates& next);
	/// @brief The second step: swap @p change in for @p next's types. The caller holds the render out for it.
	/// @param next The settings taking effect, as prepare was given them.
	/// @param change The change prepare made; it then holds what was replaced.
	/// @param delay_reserve The frames the delay's tapes reserve beyond its own need.
	void commit(const EffectStates& next, CoreChange& change, std::size_t delay_reserve = 0);
	/// @brief The last step, with the render running again: free what @p change replaced.
	/// @param change The change commit swapped in.
	void finish(CoreChange& change);

	/// @brief The mod FX (or the granular, when the type in effect is GRAIN), the EQ, then the delay, over @p block in
	/// place.
	/// @param post_fx_volume The post-FX volume, Q27 (2^27 unity): the mod FX and the granular scale it.
	/// @param sound Whether any sound came in this block.
	/// @param block The audio to process in place.
	/// @param in The block's resolved effect inputs.
	/// @param send The granular's reverb feed is added into it.
	void render_fx(std::span<dsp::StereoSample> block, const FxInputs& in, dsp::Q<27>& post_fx_volume, bool sound,
	               ReverbSend send);

	/// @brief A host chain's soft off of a GRAIN it holds (its selected knob at its minimum): the grain's ring is taken
	/// up afresh while the type stays GRAIN.
	/// @param in The block's resolved effect inputs.
	void soft_off_grain(const FxInputs& in);

	/// @brief Milliseconds to frames at the engine's rate, for the compressor's release.
	static constexpr int32_t kFramesPerMs = 44;
	static_assert(kFramesPerMs == base::kSampleRate / 1000);

	/// @return Whether the chain rings on after its input stops: a mod FX @p type in effect, or a compressor threshold.
	[[nodiscard]] bool has_tail(ModFxType type) const;

	/// @return How many frames the chain rings on with mod FX @p type in effect: the granular's shutdown for GRAIN,
	/// another type's own tail, at least the compressor's release.
	[[nodiscard]] int32_t tail_frames(ModFxType type) const;

	/// @brief The chain's owner stops rendering it: the granular stops taking its input.
	void start_skipping();

	/// @brief The chain's owner renders it again after @p frames_off frames: the mod FX's LFO moves on as if it had
	/// run, a sidechain hit meanwhile is registered as if heard, and the send and volume forgets its last value.
	/// @param frames_off The frames the owner skipped.
	/// @param mod_fx_rate The mod FX's rate param, as its tick takes it.
	/// @param sidechain The owner's sidechain settings.
	/// @param tick_inverse The transport's internal tick inverse.
	/// @param last_hit_strength The engine's last sidechain hit; 0 is none.
	/// @param frames_since_hit The frames since that hit.
	void catch_up(int32_t frames_off, dsp::UQ<32> mod_fx_rate, const SidechainState& sidechain, uint32_t tick_inverse,
	              dsp::Q<31> last_hit_strength, uint32_t frames_since_hit);

private:
	Equalizer equalizer_;
	Delay delay_;
	Bitcrush bitcrush_;
	ModFx mod_fx_;
	Granular granular_;
	Compressor compressor_;
	Sidechain sidechain_;
	SendAndVolume send_and_volume_;
};

} // namespace deluge::effects
