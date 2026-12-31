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

#include "processing/sound/fx_section_inputs.h"
#include "effects/delay.h"
#include "effects/fx_section.h"
#include "processing/players/param_reads.h"
#include "util/synth_noise.h"

#include "instruments/classic/audio/matrix/param_format.h"
#include "model/fx/effect_reads.h"
#include "model/fx/song_stutter.h"
#include "modulation/params/param.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound.h"
import std.compat;
import deluge.dsp.core;
import deluge.instruments.classic.params;

namespace params = deluge::modulation::params;

deluge::effects::FxSectionInputs fxSectionInputs(Sound& sound, const deluge::players::ParamReads& reads,
                                                 ParamManager& paramManager, const deluge::effects::Delay::State& delay,
                                                 bool anyVoices, deluge::dsp::Q<31> reverbSendAmount) {
	using deluge::synth::matrix::global_param_value;
	const auto& finals = sound.params.param_final_values;
	const deluge::model::StutterInput stutter = deluge::model::stutterInput(sound.core(), reads, &paramManager);
	return {
	    .fx =
	        {
	            .settings = &sound.renderEffects(),
	            .mod_fx_type = sound.renderEffects().mod_fx.type,
	            // The final values are words: the rate's the UQ0.32 phase increment, the depth's Q31.
	            .mod_fx_rate = deluge::dsp::UQ<32>::from_raw(
	                static_cast<uint32_t>(finals[params::GLOBAL_MOD_FX_RATE - params::FIRST_GLOBAL])),
	            .mod_fx_depth =
	                deluge::dsp::Q<31>::from_raw(finals[params::GLOBAL_MOD_FX_DEPTH - params::FIRST_GLOBAL]),
	            .mod_fx_offset =
	                reads.knob(deluge::model::unpatchedIndex(deluge::instruments::classic::params::kModFXOffset)),
	            .mod_fx_feedback =
	                reads.knob(deluge::model::unpatchedIndex(deluge::instruments::classic::params::kModFXFeedback)),
	            .eq = deluge::model::eqKnobs(reads, deluge::instruments::classic::params::kEqIds),
	            .delay = delay,
	            .stereo = AudioEngine::renderInStereo,
	            .grain_send = halve_floor(reverbSendAmount),
	            .noise = &deluge::synth_noise,
	        },
	    .bitcrush = deluge::model::bitcrushKnobs(reads, deluge::instruments::classic::params::kBitcrushIds),
	    .post_fx_volume = global_param_value<params::GLOBAL_VOLUME_POST_FX>(finals),
	    .post_reverb_volume = global_param_value<params::GLOBAL_VOLUME_POST_REVERB_SEND>(finals),
	    .reverb_send = reverbSendAmount,
	    .sound = anyVoices,
	    .compressor_threshold =
	        reads.knob(deluge::model::unpatchedIndex(deluge::instruments::classic::params::kCompressorThreshold)),
	    .stutter = stutter.stutter,
	    .stutter_rate = stutter.rate,
	};
}
