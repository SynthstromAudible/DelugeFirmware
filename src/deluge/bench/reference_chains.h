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

// Each home's effect sequence over the chain components, written out step by step as the owners render it: a sound's
// from the send and volume's prime to the compressor; a kit's or an audio track's from the filter's settings and the
// sidechain's duck to the compressor, its content render left out (the block arrives rendered); the song master's half
// before the reverb, the caller's between, then its half after. Owner reads are the inputs fields that carry them. The
// runtimes are checked against this, so it is written independently of them and changes only with the sound itself;
// its arithmetic stays raw on purpose.

#pragma once

#include "base/int_limits.h"
#include "dsp/core/detail/raw_ops.h"
#include "effects/chain_core.h"
#include "effects/filter.h"
#include "effects/fx_section.h"
#include "effects/master_chain.h"
#include "effects/saturation.h"
#include "effects/track_chain.h"

import std.compat;

namespace chain_reference {

using deluge::dsp::detail::multiply_32x32_rshift32;

using deluge::dsp::StereoSample;
namespace fx = deluge::effects;

/// @brief The mod FX (or the grain), the EQ and the delay.
///
/// A sound passes its mod FX type, a host chain the type in effect.
/// @param c                The chain components.
/// @param buffer           The block, processed in place.
/// @param modFXType        The mod FX type to run.
/// @param in               The effect inputs.
/// @param postFXVolume     The post-FX volume, which the mod FX may adjust.
/// @param anySoundComingIn Whether the block carries sound, for the mod FX.
/// @param verbAmount       The grain's reverb feed amount.
/// @param reverbBuffer     The reverb send the grain feeds.
inline void process_fx(fx::ChainCore& c, std::span<StereoSample> buffer, fx::ModFxType modFXType,
                       const fx::FxInputs& in, int32_t* postFXVolume, bool anySoundComingIn, int32_t verbAmount,
                       fx::ReverbSend reverbBuffer) {
	if (modFXType == fx::ModFxType::Grain) {
		const fx::GranularInputs grain{
		    // The grain reads the rate param's word as a signed knob.
		    .rate = deluge::dsp::reinterpret_bits<deluge::dsp::Q<31>>(in.mod_fx_rate),
		    .mix = in.mod_fx_depth,
		    .density = in.mod_fx_offset,
		    .randomness = in.mod_fx_feedback,
		    // The volume times the send, shifted up by 5 in 64 bits and held at full scale.
		    .send_amount = deluge::dsp::Q<31>::from_raw(
		        static_cast<int32_t>(std::min<int64_t>(int64_t{multiply_32x32_rshift32(*postFXVolume, verbAmount)} << 5,
		                                               int64_t{deluge::base::kMaxOf<int32_t>}))),
		    .sound = anySoundComingIn,
		};
		auto volume = deluge::dsp::Q<27>::from_raw(*postFXVolume);
		c.granular().render(buffer, grain, volume, {reverbBuffer.data(), buffer.size()}, *in.noise);
		*postFXVolume = volume.raw();
	}
	else {
		const fx::ModFxInputs mod{
		    .active = modFXType,
		    .rate = in.mod_fx_rate,
		    .depth = in.mod_fx_depth,
		    .offset = in.mod_fx_offset,
		    .feedback = in.mod_fx_feedback,
		    .stereo = in.stereo,
		    .sound = anySoundComingIn,
		};
		auto volume = deluge::dsp::Q<27>::from_raw(*postFXVolume);
		c.mod_fx().render(buffer, mod, volume, *in.noise);
		*postFXVolume = volume.raw();
	}
	c.equalizer().process(buffer, in.eq);
	c.delay().process(buffer, in.delay, in.stereo);
}

/// @brief The reverb send, then the volumes and pan.
/// @param c                    The chain components.
/// @param buffer               The block, processed in place.
/// @param reverbBuffer         The reverb send.
/// @param postFXVolume         The volume before the reverb.
/// @param postReverbVolume     The volume after the reverb.
/// @param reverbSendAmount     The reverb send amount.
/// @param pan                  The pan.
/// @param doAmplitudeIncrement Whether the volume ramps across the block.
/// @param stereo               Whether the block is stereo.
/// @return Whether anything was sent (the engine notes the reverb's time).
inline bool process_reverb_send_and_volume(fx::ChainCore& c, std::span<StereoSample> buffer,
                                           fx::ReverbSend reverbBuffer, int32_t postFXVolume, int32_t postReverbVolume,
                                           int32_t reverbSendAmount, int32_t pan, bool doAmplitudeIncrement,
                                           bool stereo) {
	return c.send_and_volume().process(buffer, {reverbBuffer.data(), buffer.size()},
	                                   {.post_fx_volume = deluge::dsp::Q<27>::from_raw(postFXVolume),
	                                    .post_reverb_volume = deluge::dsp::Q<27>::from_raw(postReverbVolume),
	                                    .reverb_send = deluge::dsp::Q<31>::from_raw(reverbSendAmount),
	                                    .pan = deluge::dsp::Q<31>::from_raw(pan),
	                                    .ramp = doAmplitudeIncrement,
	                                    .stereo = stereo});
}

/// @brief A sound's FxSection, from the prime to the compressor.
/// @param c            The chain components.
/// @param in           The FxSection inputs.
/// @param sound_stereo The sound's block, processed in place.
/// @param reverbBuffer The reverb send.
/// @return Whether anything was sent to the reverb.
inline bool sound(fx::ChainCore& c, const fx::FxSectionInputs& in, std::span<StereoSample> sound_stereo,
                  fx::ReverbSend reverbBuffer) {
	const fx::EffectStates& settings = *in.fx.settings;
	int32_t postFXVolume = in.post_fx_volume.raw();
	int32_t postReverbVolume = in.post_reverb_volume.raw();

	c.send_and_volume().prime(deluge::dsp::Q<27>::from_raw(postReverbVolume));

	postFXVolume >>= c.bitcrush().process(sound_stereo, in.bitcrush).volume_shift;
	process_fx(c, sound_stereo, settings.mod_fx.type, in.fx, &postFXVolume, in.sound, in.fx.grain_send.raw(),
	           reverbBuffer);
	if (in.stutter != nullptr) {
		in.stutter->render(sound_stereo, in.stutter_rate);
	}

	const bool sent = process_reverb_send_and_volume(c, sound_stereo, reverbBuffer, postFXVolume, postReverbVolume,
	                                                 in.reverb_send.raw(), 0, true, in.fx.stereo);

	int32_t compThreshold = in.compressor_threshold.raw();
	c.compressor().configure(settings.compressor);
	c.compressor().dsp().set_threshold(deluge::dsp::Q<31>::from_raw(compThreshold));
	if (compThreshold > 0) {
		c.compressor().dsp().render_volume_neutral(sound_stereo, deluge::dsp::Q<29>::from_raw(postFXVolume));
	}
	else {
		c.compressor().dsp().reset();
	}
	return sent;
}

/// @brief A kit's or an audio track's chain, from the filter's settings to the compressor, the content render left out.
///
/// The block arrives already rendered.
/// @param c                         The chain components.
/// @param filter_                   The clip's filter.
/// @param saturation_               The clip's saturation.
/// @param in                        The track chain inputs.
/// @param global_effectable_audio   The block, processed in place.
/// @param renderedLastTime          Whether the content rendered this time.
/// @param reverbBuffer              The reverb send.
/// @param tap                       The recorder, called with the block before the reverb send.
/// @return Whether anything was sent to the reverb.
template <typename Tap>
bool clip(fx::ChainCore& c, fx::Filter& filter_, fx::Saturation& saturation_, const fx::TrackChainInputs& in,
          std::span<StereoSample> global_effectable_audio, bool renderedLastTime, fx::ReverbSend reverbBuffer,
          Tap&& tap) {
	const fx::EffectStates& settings = *in.fx.settings;
	int32_t volumePostFX = in.volume_post_fx.raw();

	// The filters' settings, which compensate the post-FX volume.
	volumePostFX = filter_.configure(settings.filter, in.filter, deluge::dsp::Q<27>::from_raw(volumePostFX)).raw();

	int32_t reverbSendAmount = in.reverb_send.raw();
	int32_t pan = in.pan.raw();

	int32_t postReverbVolume = in.post_reverb_volume_neutral.raw();
	if (in.sidechain_on) {
		if (in.sidechain_hit.raw() != 0) {
			c.sidechain().register_hit(in.sidechain_hit);
		}
		int32_t sidechainOutput =
		    c.sidechain()
		        .render(global_effectable_audio.size(), in.sidechain_shape, settings.sidechain, in.tick_inverse)
		        .raw();

		int32_t positivePatchedValue = multiply_32x32_rshift32(sidechainOutput, in.sidechain_depth.raw()) + 536870912;

		postReverbVolume = (positivePatchedValue >> 15) * (positivePatchedValue >> 16);
	}

	c.compressor().configure(settings.compressor);
	const int32_t compThreshold = in.compressor_threshold.raw();
	c.compressor().dsp().set_threshold(deluge::dsp::Q<31>::from_raw(compThreshold));

	saturation_.process(global_effectable_audio, {.clipping_amount = settings.saturation.clipping_amount,
	                                              .variant = fx::SaturationVariant::Chain});

	if (renderedLastTime) {
		filter_.process(global_effectable_audio, in.filter_scratch, *in.fx.noise);
		volumePostFX >>= c.bitcrush().process(global_effectable_audio, in.bitcrush).volume_shift;
	}

	// The soft off of a GRAIN the setting holds, then the mod FX, EQ and delay.
	if (in.fx.mod_fx_type != fx::ModFxType::Grain && settings.mod_fx.type == fx::ModFxType::Grain) {
		c.granular().start_skipping_rendering();
	}
	process_fx(c, global_effectable_audio, in.fx.mod_fx_type, in.fx, &volumePostFX, renderedLastTime,
	           in.fx.grain_send.raw(), reverbBuffer);
	if (in.stutter != nullptr) {
		in.stutter->render(global_effectable_audio, in.stutter_rate);
	}
	tap(std::span<const StereoSample>{global_effectable_audio});

	const bool sent = process_reverb_send_and_volume(c, global_effectable_audio, reverbBuffer, volumePostFX,
	                                                 postReverbVolume, reverbSendAmount, pan, true, in.fx.stereo);

	if (compThreshold > 0) {
		c.compressor().dsp().render_volume_neutral(global_effectable_audio, deluge::dsp::Q<29>::from_raw(volumePostFX));
	}
	else {
		c.compressor().dsp().reset();
	}
	return sent;
}

/// @brief The song master: its mod FX, EQ, delay and send and volume, then @p between, then its filter, bitcrush,
/// stutter, pan and compressor.
///
/// @p between is called with whether the send sent; it runs the reverb and the sample preview and returns the
/// post-reverb inputs, or nothing to end the chain there.
/// @param c               The chain components.
/// @param filter_         The master's filter.
/// @param in              The master chain inputs.
/// @param renderingBuffer The block, processed in place.
/// @param reverbBuffer    The reverb send.
/// @param between         The caller's step between the two halves.
/// @return Whether anything was sent to the reverb.
template <typename Between>
bool master(fx::ChainCore& c, fx::Filter& filter_, const fx::MasterChainInputs& in,
            std::span<StereoSample> renderingBuffer, fx::ReverbSend reverbBuffer, Between&& between) {
	const fx::EffectStates& settings = *in.fx.settings;
	int32_t volumePostFX = in.volume_post_fx.raw();

	if (in.fx.mod_fx_type != fx::ModFxType::Grain && settings.mod_fx.type == fx::ModFxType::Grain) {
		c.granular().start_skipping_rendering();
	}
	process_fx(c, renderingBuffer, in.fx.mod_fx_type, in.fx, &volumePostFX, true, in.fx.grain_send.raw(), reverbBuffer);

	const bool sent =
	    process_reverb_send_and_volume(c, renderingBuffer, reverbBuffer, volumePostFX, in.post_reverb_volume.raw(),
	                                   in.reverb_send.raw(), 0, false, in.fx.stereo);

	const std::optional<fx::MasterPostInputs> post = between(sent);
	if (!post.has_value()) {
		return sent;
	}

	int32_t masterVolumeAdjustmentL = post->master_volume.raw();
	int32_t masterVolumeAdjustmentR = post->master_volume.raw();
	masterVolumeAdjustmentL =
	    filter_.configure(settings.filter, post->filter, deluge::dsp::Q<27>::from_raw(masterVolumeAdjustmentL)).raw();
	filter_.process(renderingBuffer, post->filter_scratch, *post->noise);
	masterVolumeAdjustmentL >>= c.bitcrush().process(renderingBuffer, post->bitcrush).volume_shift;

	masterVolumeAdjustmentR = masterVolumeAdjustmentL;

	if (post->stutter != nullptr) {
		post->stutter->render(renderingBuffer, post->stutter_rate);
	}

	if (post->do_pan) {
		masterVolumeAdjustmentL = multiply_32x32_rshift32(masterVolumeAdjustmentL, post->pan_l.raw()) << 2;
		masterVolumeAdjustmentR = multiply_32x32_rshift32(masterVolumeAdjustmentR, post->pan_r.raw()) << 2;
	}

	c.compressor().configure(settings.compressor);
	c.compressor().dsp().render(renderingBuffer, deluge::dsp::Q<27>::from_raw(masterVolumeAdjustmentL >> 1),
	                            deluge::dsp::Q<27>::from_raw(masterVolumeAdjustmentR >> 1),
	                            deluge::dsp::Q<29>::from_raw(post->song_volume.raw() >> 3));
	return sent;
}

} // namespace chain_reference
