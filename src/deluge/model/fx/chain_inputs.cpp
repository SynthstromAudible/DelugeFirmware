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

#include "model/fx/chain_inputs.h"
#include "definitions_cxx.hpp"
#include "dsp/core/fixed_point.h"
#include "dsp/fixed/curves/param_curve.h"
#include "dsp/fixed/vca/pan.h"
#include "effects/chain_core.h"
#include "effects/delay.h"
#include "effects/filter.h"
#include "effects/master_chain.h"
#include "effects/mod_fx.h"
#include "effects/param_fragment.h"
#include "effects/state.h"
#include "effects/track_chain.h"
#include "host/chains/params.h"
#include "model/fx/chain_conversions.h"
#include "model/fx/effect_reads.h"
#include "model/fx/effects_binding.h"
#include "processing/players/param_reads.h"
#include "synth/matrix/param_format.h" // param_neutral
#include "util/synth_noise.h"

#include "effects/reverb.h"
#include "model/fx/master_channel.h"
#include "model/fx/song_stutter.h"
#include "model/fx/track_channel.h"
#include "model/song/song.h"
#include "modulation/params/param.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/render_scratch.h"
#include "util/functions.h"

#include <cstdint>
#include <limits>

namespace params = deluge::modulation::params;

namespace deluge::model {

effects::FilterParams chainFilterParams(const players::ParamReads& reads, ChainConversions& conversions) {
	return conversions.filter(
	    {
	        .words = filterWords(reads, host::chains::kFilterIds),
	        .allow_oversampling = AudioEngine::cpuDireness < 14,
	    },
	    [](const FilterWordsAndOversampling& in) {
		    return effects::Filter::params_from(in.words, in.allow_oversampling);
	    });
}

ModFxType activeModFXType(const EffectsBinding& binding, const players::ParamReads& reads) {
	ModFxType modFXTypeNow = binding.renderEffects().mod_fx.type;

	if ((binding.renderModFXParam() == ModFXParam::Depth
	     && reads.unpatched(unpatchedIndex(host::chains::param::kModFXDepth)) == -2147483648)
	    || (binding.renderModFXParam() == ModFXParam::Feedback
	        && reads.unpatched(unpatchedIndex(host::chains::param::kModFXFeedback)) == -2147483648)
	    || (binding.renderModFXParam() == ModFXParam::Offset
	        && reads.unpatched(unpatchedIndex(host::chains::param::kModFXOffset)) == -2147483648)) {
		modFXTypeNow = ModFxType::None;
	}
	return modFXTypeNow;
}

effects::Delay::State delayWorkingState(const players::ParamReads& reads, effects::Delay& delay,
                                        const effects::DelayState& settings, bool shouldLimitDelayFeedback,
                                        bool soundComingIn, ChainConversions& conversions) {
	// The params' final values are the delay's words: its feedback Q31, its rate Q24.
	dsp::Q<31> feedback = dsp::Q<31>::from_raw(
	    conversions.delay_feedback(reads.unpatched(unpatchedIndex(host::chains::param::kDelayFeedback)),
	                               [](int32_t word) { return effects::final_value(effects::Delay::kFeedback, word); }));
	if (shouldLimitDelayFeedback) {
		feedback = effects::Delay::limited_feedback(feedback);
	}
	const dsp::Q<24> rate = dsp::Q<24>::from_raw(
	    conversions.delay_rate(reads.unpatched(unpatchedIndex(host::chains::param::kDelayRate)),
	                           [](int32_t word) { return effects::final_value(effects::Delay::kRate, word); }));
	const uint32_t timePerTickInverse = playbackHandler.getTimePerInternalTickInverse(true);
	return delay.begin_block(rate, feedback, settings, timePerTickInverse, soundComingIn);
}

dsp::Q<29> sidechainDepth(const players::ParamReads& reads) {
	const dsp::Q<31> knob = reads.knob(unpatchedIndex(host::chains::param::kSidechainCompressorVolume));
	return add_wrap(as_floor<dsp::Q<29>>(knob), dsp::Q<29>::one());
}

effects::FxInputs hostFxInputs(const EffectsBinding& binding, ModFxType activeType, const players::ParamReads& reads,
                               const effects::Delay::State& delay, dsp::Q<31> grainSend,
                               ChainConversions& conversions) {
	const effects::ModFx::Params modFx =
	    conversions.mod_fx(modFxWords(reads, host::chains::kModFxIds),
	                       [](const effects::ModFx::Words& words) { return effects::ModFx::params_from(words); });
	return {
	    .settings = &binding.renderEffects(),
	    .mod_fx_type = activeType,
	    .mod_fx_rate = modFx.rate,
	    .mod_fx_depth = modFx.depth,
	    .mod_fx_offset = modFx.offset,
	    .mod_fx_feedback = modFx.feedback,
	    .eq = eqKnobs(reads, host::chains::kEqIds),
	    .delay = delay,
	    .stereo = AudioEngine::renderInStereo,
	    .grain_send = grainSend,
	    .noise = &synth_noise,
	};
}

effects::TrackChainInputs trackChainInputs(const TrackChannel& channel, const players::ParamReads& reads,
                                           ParamManager& paramManager, dsp::Q<27> volumeAdjustment,
                                           int32_t reverbAmountAdjust, int32_t sideChainHitPending,
                                           const effects::Delay::State& delay, OutputType outputType,
                                           ChainConversions& conversions) {

	// Make it a bit bigger so that default filter resonance doesn't reduce volume overall. Kits add a quarter of the
	// volume; audio tracks add the exact factor 471633397 / 2^32: the rounded high word of the volume times the
	// Q31 constant is that product in the volume's units.
	const dsp::Q<27> headroom =
	    (outputType == OutputType::AUDIO)
	        ? dsp::reinterpret_bits<dsp::Q<27>>(mul_r(volumeAdjustment, dsp::q<31>(471633397 / 0x1p31)))
	        : scale_shr_floor<2>(volumeAdjustment);
	const dsp::Q<27> volumePostFX = add_wrap(volumeAdjustment, headroom);

	// The send's final value is Q31
	const auto reverbSendAmount = dsp::Q<31>::from_raw(
	    effects::final_value(effects::Reverb::kSend,
	                         reads.unpatched(unpatchedIndex(host::chains::param::kReverbAmount)), reverbAmountAdjust));
	const StutterInput stutter = stutterInput(channel.core(), reads, &paramManager);
	const EffectsBinding& binding = channel.binding();

	return {
	    .fx = hostFxInputs(binding, activeModFXType(binding, reads), reads, delay, reverbSendAmount, conversions),
	    .bitcrush = bitcrushKnobs(reads, host::chains::kBitcrushIds),
	    .filter = chainFilterParams(reads, conversions),
	    .filter_scratch = render::filter_scratch(),
	    .volume_post_fx = volumePostFX,
	    .reverb_send = reverbSendAmount,
	    .pan = halve_floor(reads.knob(unpatchedIndex(host::chains::param::kPan))),
	    .sidechain_on = reads.unpatched(unpatchedIndex(host::chains::param::kSidechainCompressorVolume))
	                    != std::numeric_limits<int32_t>::min(),
	    .sidechain_hit = dsp::Q<31>::from_raw(sideChainHitPending), // the engine's pending hit word
	    .sidechain_shape = reads.knob(unpatchedIndex(host::chains::param::kCompressorShape)),
	    .sidechain_depth = sidechainDepth(reads),
	    .tick_inverse = playbackHandler.getTimePerInternalTickInverse(),
	    .post_reverb_volume_neutral = synth::matrix::param_neutral<params::GLOBAL_VOLUME_POST_REVERB_SEND>(),
	    .compressor_threshold = reads.knob(unpatchedIndex(host::chains::param::kCompressorThreshold)),
	    .stutter = stutter.stutter,
	    .stutter_rate = stutter.rate,
	};
}

effects::MasterChainInputs masterChainInputs(Song& song, dsp::Q<27> volumePostFX) {
	MasterChannel& master = song.live.master_channel;
	const players::ManagerReads manager{song.paramManager};
	const players::ParamReads& reads = song.reads(manager); // the song's track player on the render
	const EffectsBinding& binding = master.binding();
	const effects::Delay::State delay = delayWorkingState(reads, master.core().delay(), binding.renderEffects().delay,
	                                                      false, true, master.conversions());
	// The send's final value is Q31
	const auto reverbSendAmount = dsp::Q<31>::from_raw(effects::final_value(
	    effects::Reverb::kSend, reads.unpatched(unpatchedIndex(host::chains::param::kReverbAmount))));
	return {
	    .fx = hostFxInputs(binding, activeModFXType(binding, reads), reads, delay, scale_shr_floor<3>(reverbSendAmount),
	                       master.conversions()),
	    .volume_post_fx = volumePostFX,
	    .post_reverb_volume = synth::matrix::param_neutral<params::GLOBAL_VOLUME_POST_REVERB_SEND>(),
	    .reverb_send = halve_floor(reverbSendAmount),
	};
}

effects::MasterPostInputs masterPostInputs(Song& song) {
	const players::ManagerReads manager{song.paramManager};
	const players::ParamReads& reads = song.reads(manager); // the song's track player on the render
	MasterChannel& master = song.live.master_channel;
	const StutterInput stutter = stutterInput(master.core(), reads, &song.paramManager);

	// The pan applies after the reverb, in stereo only.
	const dsp::Q<31> pan = halve_floor(reads.knob(unpatchedIndex(host::chains::param::kPan)));
	dsp::fixed::PanAmplitudes amplitudes{};
	const bool doPanning = pan != dsp::Q<31>{} && AudioEngine::renderInStereo;
	if (doPanning) {
		amplitudes = dsp::fixed::pan_amplitudes(pan);
	}

	return {
	    .filter = chainFilterParams(reads, master.conversions()),
	    .filter_scratch = render::filter_scratch(),
	    .noise = &synth_noise,
	    .bitcrush = bitcrushKnobs(reads, host::chains::kBitcrushIds),
	    .master_volume = effects::kMasterVolume,
	    .do_pan = doPanning,
	    .pan_l = amplitudes.left,
	    .pan_r = amplitudes.right,
	    .song_volume =
	        master.conversions().volume(reads.knob(unpatchedIndex(host::chains::param::kVolume)), volume_from_knob),
	    .stutter = stutter.stutter,
	    .stutter_rate = stutter.rate,
	};
}

} // namespace deluge::model
