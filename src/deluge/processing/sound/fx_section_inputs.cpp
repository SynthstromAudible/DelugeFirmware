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

#include "model/fx/effect_reads.h"
#include "model/fx/song_stutter.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound.h"
import std.compat;
import deluge.dsp.core;
import deluge.instruments.classic.params;
import deluge.instruments.classic.audio.matrix;

namespace params = deluge::modulation::params;

deluge::effects::FxSectionInputs fxSectionInputs(Sound& sound, const deluge::players::ParamReads& reads,
                                                 ParamManager& paramManager, const deluge::effects::Delay::State& delay,
                                                 bool anyVoices, deluge::dsp::Q<31> reverbSendAmount) {
	const deluge::model::StutterInput stutter = deluge::model::stutterInput(sound.core(), reads, &paramManager);
	return {
	    .fx =
	        {
	            .settings = &sound.renderEffects(),
	            .mod_fx_type = sound.renderEffects().mod_fx.type,
	            .mod_fx_rate = sound.params.value<deluge::instruments::classic::params::kModFXRate>(),
	            .mod_fx_depth = sound.params.value<deluge::instruments::classic::params::kModFXDepth>(),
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
	    .post_fx_volume = sound.params.value<deluge::instruments::classic::params::kVolumePostFX>(),
	    .post_reverb_volume = sound.params.value<deluge::instruments::classic::params::kVolumePostReverbSend>(),
	    .reverb_send = reverbSendAmount,
	    .sound = anyVoices,
	    .compressor_threshold =
	        reads.knob(deluge::model::unpatchedIndex(deluge::instruments::classic::params::kCompressorThreshold)),
	    .stutter = stutter.stutter,
	    .stutter_rate = stutter.rate,
	};
}
