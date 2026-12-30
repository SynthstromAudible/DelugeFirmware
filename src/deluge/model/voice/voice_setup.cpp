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

#include "model/voice/voice_setup.h"
#include "definitions_cxx.hpp"
import deluge.instruments.classic.audio.voicing;
#include "instruments/classic/audio/voice/voice_inputs.h"
#include "model/model_stack.h"
#include "model/project_bridge/param_reads.h"
#include "model/sample/sample_holder_for_voice.h"
#include "model/voice/voice_part.h"
#include "model/voice/voice_sample_playback_guide.h"
#include "modulation/params/param_set.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/param_reads.h"
#include "processing/sound/sound.h"
#include "storage/multi_range/multi_range.h"
import std.compat;
import deluge.dsp.fixed.sample_format;
import deluge.instruments.classic.params;

using deluge::dsp::fixed::kMaxSampleValue;

namespace params = deluge::modulation::params;
using deluge::synth::NoteSetup;
using deluge::synth::ReleaseInfo;
using deluge::synth::SourceSetup;

NoteSetup note_setup_for(SoundVoice& voice, Sound& sound, ParamManagerForTimeline* paramManager,
                         ModelStackWithSoundFlags& flags, int32_t noteAfterArpeggiation, uint32_t sampleSyncLength,
                         int32_t ticksLate, bool forNoteChange) {
	NoteSetup setup;
	// What the sound plays from, read as it renders
	std::optional<deluge::players::ManagerReads> managerReads;
	if (paramManager != nullptr) {
		managerReads.emplace(*paramManager);
	}
	const deluge::players::ParamReads* reads = managerReads ? &sound.reads(*managerReads) : nullptr;
	const SynthMode synthMode = sound.getSynthMode();

	if (!forNoteChange) {
		// Each SAMPLE or WAVETABLE source plays the file of its range for the note. Only a range with a file loaded
		// becomes the guide's, so a voice source with a range always has a file.
		bool ringModFails = false;
		for (int32_t s = 0; s < kNumSources; s++) {
			VoiceSamplePlaybackGuide& guide = voice.part.guides[s];
			const SourceResources& source = sound.sourceResources[s];
			guide.audioFileHolder = nullptr;
			bool playable = flags.checkSourceEverActive(s);
			if (playable) [[likely]] {
				guide.noteOffReceived = false;
				guide.sequenceSyncLengthTicks = 0;
				if (sound.playsSlots()
				    && (sound.oscType(s) == OscType::Sample || sound.oscType(s) == OscType::Wavetable)) {
					MultiRange* range = sound.sourceResources[s].getRange(noteAfterArpeggiation + sound.getTranspose());
					AudioFileHolder* holder = range != nullptr ? range->getAudioFileHolder() : nullptr;
					if (holder == nullptr || holder->audioFile == nullptr) {
						playable = false;
					}
					else {
						guide.audioFileHolder = holder;
						if (sound.oscType(s) == OscType::Sample
						    && sound.config().sources[s].repeat_mode == SampleRepeatMode::Stretch) {
							guide.sequenceSyncLengthTicks = sampleSyncLength;
							// lastSwungTickActioned, not getActualSwungTickCount(): ticksLate counts from it
							guide.sequenceSyncStartedAtTick = playbackHandler.lastSwungTickActioned - ticksLate;
						}
					}
				}
			}
			setup.sources[s].playable = playable;
			ringModFails = ringModFails || (!playable && synthMode == SynthMode::Ringmod);
			if (ringModFails) {
				break; // the note fails here, before any later source is set up
			}
		}

		// A sample plays the way the sound reverses it for this note, between the bounds that sets.
		for (int32_t s = 0; s < kNumSources && !ringModFails; s++) {
			SourceResources& source = sound.sourceResources[s];
			if (sound.playsSlots() && sound.oscType(s) == OscType::Sample && voice.part.guides[s].audioFileHolder
			    && flags.checkSourceEverActive(s)) {
				source.invertReversed = sound.invertReversed;
				voice.part.guides[s].setupPlaybackBounds(sound.playsReversed(s));
			}
		}

		setup.porta =
		    sound.config().voicing.polyphony != PolyphonyMode::Legato
		    && reads->unpatched(deluge::bridge::unpatchedIndex(deluge::instruments::classic::params::kPortamento))
		           != -2147483648
		    && sound.lastNoteCode != deluge::synth::kNoLastNote;
		for (int32_t e = 0; e < kNumEnvelopes; e++) {
			setup.attack_is_zero[e] =
			    static_cast<uint32_t>(
			        reads->patched(deluge::bridge::patchedIndex(deluge::instruments::classic::params::kEnv1Attack) + e))
			    == -2147483648u;
		}
		std::copy_n(sound.params.source_values.begin(), setup.global_source_values.size(),
		            setup.global_source_values.begin());
		setup.initial_patching = sound.matrixBlock(*reads, Sound::PresetGather::ALL);
	}
	else if (reads != nullptr) {
		setup.porta =
		    reads->unpatched(deluge::bridge::unpatchedIndex(deluge::instruments::classic::params::kPortamento))
		    != -2147483648;
	}

	for (int32_t s = 0; s < kNumSources; s++) {
		SourceSetup& out = setup.sources[s];
		out.osc_type = sound.oscType(s);
		out.ever_active = flags.checkSourceEverActive(s);
		// Not a wavetable's file: a wavetable plays at the source's own pitch
		const auto* sampleHolder = sound.oscType(s) == OscType::Sample
		                               ? static_cast<const SampleHolderForVoice*>(voice.part.guides[s].audioFileHolder)
		                               : nullptr;
		const deluge::instruments::classic::audio::voicing::SourceConfig& settings = sound.config().sources[s];
		out.transpose = sampleHolder != nullptr ? sampleHolder->transpose : settings.transpose;
		out.fine_tuner =
		    sampleHolder != nullptr ? deluge::dsp::fixed::FineTune::of_cents(sampleHolder->cents) : settings.tune;
		out.neutral_phase_increment = sampleHolder != nullptr ? sampleHolder->neutralPhaseIncrement : kMaxSampleValue;
	}

	if (synthMode == SynthMode::Dx7) {
		// The DX7 is source 0 in DX7 mode, active by its own level
		const deluge::instruments::classic::audio::voicing::Dx7Config& dx7 = sound.config().dx7;
		setup.dx7 = {.patch = nullptr,
		             .transpose = dx7.transpose,
		             .fine_tuner = dx7.tune,
		             .ever_active = flags.checkSourceEverActive(0)};
		if (!forNoteChange && setup.dx7.ever_active) {
			setup.dx7.patch = sound.dx7Patch.ensure();
		}
	}

	if (synthMode == SynthMode::Fm) {
		for (int32_t m = 0; m < kNumModulators; m++) {
			setup.modulator_audible[m] =
			    sound.getSmoothedPatchedParamValue(
			        deluge::bridge::patchedIndex(deluge::instruments::classic::params::kModulator1Volume) + m, *reads)
			    != -2147483648;
		}
	}
	setup.last_note_code = sound.lastNoteCode;
	setup.monophonic_expression = sound.monophonicExpressionValues;
	return setup;
}

ReleaseInfo release_info_for(Sound& sound, ParamManagerForTimeline* paramManager, bool noteTailsAllowed) {
	ReleaseInfo release{
	    .note_tails_allowed = noteTailsAllowed,
	    .synth_mode = sound.getSynthMode(),
	    .num_unison = sound.config().voicing.unison.count,
	    .voice_priority = sound.config().voicing.priority,
	    .num_active_voices = sound.numActiveVoices(),
	};
	if (noteTailsAllowed) {
		for (int32_t e = 0; e < kNumEnvelopes; e++) {
			const deluge::players::ManagerReads managerReads{*paramManager};
			release.envelope_has_sustain[e] = sound.envelopeHasSustainCurrently(e, sound.reads(managerReads));
		}
	}
	for (int32_t s = 0; s < kNumSources; s++) {
		release.osc_types[s] = sound.oscType(s);
	}
	return release;
}
