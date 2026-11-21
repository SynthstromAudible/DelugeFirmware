/*
 * Copyright © 2016-2023 Synthstrom Audible Limited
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

#include "model/mod_controllable/mod_controllable_audio.h"
#include "ModFXProcessor.h"
#include "definitions_cxx.hpp"
#include "deluge/dsp/granular/GranularProcessor.h"
#include "deluge/model/settings/runtime_feature_settings.h"
#include "dsp/stereo_sample.h"
#include "gui/l10n/l10n.h"
#include "gui/ui/ui.h"
#include "gui/views/automation_view.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/performance_view.h"
#include "gui/views/session_view.h"
#include "gui/views/view.h"
#include "io/debug/log.h"
#include "io/midi/midi_device.h"
#include "io/midi/midi_engine.h"
#include "io/midi/midi_takeover.h"
#include "mem_functions.h"
#include "model/clip/audio_clip.h"
#include "model/clip/instrument_clip.h"
#include "model/note/note_row.h"
#include "model/song/clip_iterators.h"
#include "model/song/song.h"
#include "modulation/automation/auto_param_snapshot.h"
#include "modulation/knob.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable_set.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound.h"
#include "storage/parameter_value_io.h"
#include "storage/storage_manager.h"
#include "util/fast_divide.h"
#include <algorithm>
#include <arm_neon.h>
#include <array>
#include <charconv>
#include <optional>
#include <span>
#include <utility>

namespace params = deluge::modulation::params;

// PatchCablePresetValues keeps a polarity in one bit.
static_assert(static_cast<uint8_t>(Polarity::UNIPOLAR) == 0 && static_cast<uint8_t>(Polarity::BIPOLAR) == 1);

extern int32_t spareRenderingBuffer[][SSI_TX_BUFFER_NUM_SAMPLES];

ModControllableAudio::ModControllableAudio() {

	// Grain

	// EQ
	withoutTrebleL = 0;
	bassOnlyL = 0;
	withoutTrebleR = 0;
	bassOnlyR = 0;

	// Filters
	lpfMode = FilterMode::TRANSISTOR_24DB;
	hpfMode = FilterMode::HPLADDER;
	filterRoute = FilterRoute::HIGH_TO_LOW;

	// Sample rate reduction
	sampleRateReductionOnLastTime = false;

	// Saturation
	clippingAmount = 0;

	SyncLevel syncLevel;
	Song* song = preLoadedSong;
	if (!song) {
		song = currentSong;
	}
	if (song) {
		syncLevel = (SyncLevel)(8 - (song->insideWorldTickMagnitude + song->insideWorldTickMagnitudeOffsetFromBPM));
	}
	else {
		syncLevel = (SyncLevel)(8 - FlashStorage::defaultMagnitude);
	}
	delay.syncLevel = syncLevel;
}

ModControllableAudio::~ModControllableAudio() {
	// delay.discardBuffers(); // No! The DelayBuffers will themselves destruct and do this
	delete grainFX;
	if (presets_ != nullptr) {
		presets_->~PresetValues();
		delugeDealloc(presets_);
	}
}

ModControllableAudio::PresetValues* ModControllableAudio::ensurePresets() {
	if (presets_ == nullptr) {
		void* memory = GeneralMemoryAllocator::get().allocLowSpeed(sizeof(PresetValues));
		if (memory != nullptr) {
			// NOLINTNEXTLINE(cppcoreguidelines-owning-memory)
			presets_ = new (memory) PresetValues();
		}
	}
	return presets_;
}

const PatchCablePresetValues& ModControllableAudio::getPresetPatchCableValues() const {
	static const PatchCablePresetValues none{};
	return presets_ != nullptr ? presets_->patchCables : none;
}

namespace {
// Binds a manager's collections to no baseline, keeping each clip value.
PLACE_SDRAM_TEXT void detachPresetValues(ParamManager* manager) {
	for (auto* summary = manager->summaries; summary->paramCollection != nullptr; ++summary) {
		auto kind = summary->paramCollection->getParamKind();
		if (kind == params::Kind::PATCHED || kind == params::Kind::UNPATCHED_SOUND
		    || kind == params::Kind::UNPATCHED_GLOBAL) {
			static_cast<ParamSet*>(summary->paramCollection)->bindPresetValues(nullptr);
		}
		else if (kind == params::Kind::PATCH_CABLE) {
			static_cast<PatchCableSet*>(summary->paramCollection)->bindPresetValues(nullptr);
		}
	}
}

// A song writes an output's baselines keyed by name, in decimal. Each fixed parameter has one.
template <size_t N>
void writePresetParams(Serializer& writer, const char* tag, params::Kind kind, const std::array<int32_t, N>& values,
                       const std::bitset<N>& known) {
	if (known.none()) {
		return;
	}
	params::ParamType first = kind == params::Kind::PATCHED ? 0 : params::UNPATCHED_START;
	writer.writeOpeningTagBeginning(tag);
	for (size_t p = 0; p < N; ++p) {
		char const* name = params::paramKeyForFile(kind, first + p);
		if (known[p] && strcmp(name, "none") != 0) {
			writer.writeAttribute(name, values[p]);
		}
	}
	writer.closeTag();
}

template <size_t N>
void readPresetParams(Deserializer& reader, const char* tag, params::Kind kind, std::array<int32_t, N>* values,
                      std::bitset<N>* known) {
	params::ParamType first = kind == params::Kind::PATCHED ? 0 : params::UNPATCHED_START;
	if (known != nullptr) {
		known->reset();
	}
	readNamedParameterObject(reader, tag, [&](char const* name, Deserializer& value) {
		params::ParamType id = params::fileKeyToParam(kind, name);
		auto p = static_cast<size_t>(id - first);
		if (known != nullptr && id != util::to_underlying(params::GLOBAL_NONE) && id >= first && p < N) {
			(*values)[p] = value.readTagOrAttributeValueInt();
			known->set(p);
		}
	});
}

// A patch route's baseline name: its destination, then its sources from the nearest to the destination. A route has a
// baseline only if the preset has it.
PLACE_SDRAM_TEXT std::array<char, 80> patchRouteKey(uint32_t id) {
	std::array<char, 80> key{};
	ParamDescriptor route(static_cast<int32_t>(id));
	std::array<char const*, 3> parts{
	    params::paramNameForFile(params::Kind::UNPATCHED_SOUND, route.getJustTheParam()),
	    sourceToString(route.getTopLevelSource()),
	    route.hasSecondSource() ? sourceToString(route.getSecondSourceFromTop()) : nullptr,
	};
	size_t length = 0;
	for (char const* part : parts) {
		size_t part_length = (part != nullptr) ? strlen(part) : 0;
		if (part_length == 0 || length + part_length + 2 > key.size()) {
			break;
		}
		if (length != 0) {
			key[length++] = '.';
		}
		memcpy(&key[length], part, part_length);
		length += part_length;
	}
	return key;
}

// The route a name from patchRouteKey() names, or 0, which names none.
PLACE_SDRAM_TEXT uint32_t patchRouteFromKey(char const* name) {
	std::array<char, 80> key{};
	size_t length = strlen(name);
	if (length >= key.size()) {
		return 0;
	}
	memcpy(key.data(), name, length);
	std::array<char*, 3> parts{key.data(), nullptr, nullptr};
	size_t num_parts = 1;
	for (size_t i = 0; i < length; ++i) {
		if (key[i] == '.') {
			if (num_parts == parts.size()) {
				return 0;
			}
			key[i] = 0;
			parts[num_parts++] = &key[i + 1];
		}
	}
	if (num_parts < 2) {
		return 0;
	}
	params::ParamType param = params::fileStringToParam(params::Kind::UNPATCHED_SOUND, parts[0], true);
	ParamDescriptor route{};
	if (num_parts == 2) {
		route.setToHaveParamAndSource(param, stringToSource(parts[1]));
	}
	else {
		route.setToHaveParamAndTwoSources(param, stringToSource(parts[1]), stringToSource(parts[2]));
	}
	return PatchCableSet::isValidParamId(route.data) ? route.data : 0;
}
} // namespace

// Clip launches call this, so it stays in internal RAM. A bind covers a whole manager, so one fixed
// parameter shows whether the manager is bound to these baselines.
bool ModControllableAudio::isBoundToPresetValues(ParamManager* manager) {
	// Without baselines there's nothing to bind to; binding now would only allocate them.
	if (presets_ == nullptr) {
		return true;
	}
	for (auto* summary = manager->summaries; summary->paramCollection != nullptr; ++summary) {
		auto kind = summary->paramCollection->getParamKind();
		bool patched = kind == params::Kind::PATCHED;
		if (patched || kind == params::Kind::UNPATCHED_SOUND || kind == params::Kind::UNPATCHED_GLOBAL) {
			const int32_t* baseline = patched ? presets_->patched.data() : presets_->unpatched.data();
			size_t count = summary->paramCollection != nullptr
			                   ? static_cast<size_t>(static_cast<ParamSet*>(summary->paramCollection)->getNumParams())
			                   : 0;
			bool initialized = (patched ? presets_->patchedKnown.count() : presets_->unpatchedKnown.count()) >= count;
			auto* scalar = summary->paramCollection->getClipValueStorage(0);
			return initialized && scalar != nullptr && scalar->isBoundTo(baseline);
		}
	}
	return false;
}

PLACE_SDRAM_TEXT bool ModControllableAudio::bindPresetValues(ParamManager* manager) {
	PresetValues* presets = ensurePresets();
	if (presets == nullptr) {
		// Without storage every baseline reads as zero. The manager may still be bound to another owner's
		// baselines, which could be freed, so detach it. Baselines taken later may hold edits made meanwhile.
		detachPresetValues(manager);
		presets_late_ = true;
		return false;
	}
	for (auto* summary = manager->summaries; summary->paramCollection != nullptr; ++summary) {
		auto kind = summary->paramCollection->getParamKind();
		if (kind == params::Kind::PATCH_CABLE) {
			auto* cables = static_cast<PatchCableSet*>(summary->paramCollection);
			// A baseline whose polarity isn't known, as one read from a song, which doesn't save it, takes that of
			// the first manager bound with the route.
			if (!presets->hasPatchCables) {
				presets->patchCables.count = cables->numPatchCables;
				for (int32_t c = 0; c < cables->numPatchCables; ++c) {
					auto& cable = cables->patchCables[c];
					presets->patchCables.entries[c] = {.id = static_cast<uint32_t>(PatchCableSet::getParamId(
					                                       cable.destinationParamDescriptor, cable.from)),
					                                   .value = cable.clipValue.getValue()};
					presets->patchCables.setPolarityAt(c, cable.polarity);
				}
				presets->hasPatchCables = true;
				// As for fixed parameters below, clips may already be bound to these baselines.
				parameterBaselinesChanged();
			}
			else {
				for (int32_t c = 0; std::cmp_less(c, cables->numPatchCables); ++c) {
					auto& cable = cables->patchCables[c];
					presets->patchCables.notePolarity(
					    PatchCableSet::getParamId(cable.destinationParamDescriptor, cable.from), cable.polarity, false);
				}
			}
			cables->bindPresetValues(&presets->patchCables);
			continue;
		}

		bool patched = kind == params::Kind::PATCHED;
		if (!patched && kind != params::Kind::UNPATCHED_SOUND && kind != params::Kind::UNPATCHED_GLOBAL) {
			continue;
		}
		auto* set = static_cast<ParamSet*>(summary->paramCollection);
		int32_t* baseline = patched ? presets->patched.data() : presets->unpatched.data();
		// A parameter without a saved baseline, as in a song saved before baselines were, takes its value here.
		bool captured = false;
		for (int32_t p = 0; p < set->getNumParams(); ++p) {
			bool known = patched ? presets->patchedKnown.test(p) : presets->unpatchedKnown.test(p);
			if (!known) {
				baseline[p] = set->getClipValue(p);
				if (patched) {
					presets->patchedKnown.set(p);
				}
				else {
					presets->unpatchedKnown.set(p);
				}
				captured = true;
			}
		}
		if (captured) {
			// Clips may already be bound to the baselines just filled. Otherwise rebinding changes a value
			// only where its binding changes, which records the change itself, so a clip launch does not
			// invalidate every resolved value.
			parameterBaselinesChanged();
		}
		set->bindPresetValues(baseline);
	}
	return true;
}

int32_t ModControllableAudio::getPresetValue(params::Kind kind, int32_t id) const {
	if (presets_ == nullptr) {
		return 0;
	}
	if (kind == params::Kind::PATCHED && id >= 0 && id < static_cast<int32_t>(presets_->patched.size())) {
		return presets_->patched[id];
	}
	if ((kind == params::Kind::UNPATCHED_SOUND || kind == params::Kind::UNPATCHED_GLOBAL) && id >= 0
	    && id < static_cast<int32_t>(presets_->unpatched.size())) {
		return presets_->unpatched[id];
	}
	return 0;
}

void ModControllableAudio::cloneFrom(ModControllableAudio* other) {
	// Baselines the other took late are late here too.
	presets_late_ = other->presets_late_;
	if (other->presets_ != nullptr) {
		if (PresetValues* presets = ensurePresets(); presets != nullptr) {
			*presets = *other->presets_;
		}
		else {
			// Baselines taken later may hold edits made meanwhile.
			presets_late_ = true;
		}
	}
	else if (presets_ != nullptr) {
		*presets_ = PresetValues{};
	}
	lpfMode = other->lpfMode;
	hpfMode = other->hpfMode;
	clippingAmount = other->clippingAmount;
	modFXType_ = other->modFXType_;
	bassFreq = other->bassFreq; // Eventually, these shouldn't be variables like this
	trebleFreq = other->trebleFreq;
	filterRoute = other->filterRoute;
	sidechain.cloneFrom(&other->sidechain);
	midi_knobs = other->midi_knobs; // Could fail if no RAM... not too big a concern
	delay = other->delay;
	stutterConfig = other->stutterConfig;
}

void ModControllableAudio::initParams(ParamManager* paramManager) {

	UnpatchedParamSet* unpatchedParams = paramManager->getUnpatchedParamSet();

	unpatchedParams->params[params::UNPATCHED_BASS].setCurrentValueBasicForSetup(0);
	unpatchedParams->params[params::UNPATCHED_TREBLE].setCurrentValueBasicForSetup(0);
	unpatchedParams->params[params::UNPATCHED_BASS_FREQ].setCurrentValueBasicForSetup(0);
	unpatchedParams->params[params::UNPATCHED_TREBLE_FREQ].setCurrentValueBasicForSetup(0);

	unpatchedParams->params[params::UNPATCHED_ARP_GATE].setCurrentValueBasicForSetup(0);
	unpatchedParams->params[params::UNPATCHED_NOTE_PROBABILITY].setCurrentValueBasicForSetup(2147483647);
	unpatchedParams->params[params::UNPATCHED_ARP_BASS_PROBABILITY].setCurrentValueBasicForSetup(-2147483648);
	unpatchedParams->params[params::UNPATCHED_ARP_SWAP_PROBABILITY].setCurrentValueBasicForSetup(-2147483648);
	unpatchedParams->params[params::UNPATCHED_ARP_GLIDE_PROBABILITY].setCurrentValueBasicForSetup(-2147483648);
	unpatchedParams->params[params::UNPATCHED_REVERSE_PROBABILITY].setCurrentValueBasicForSetup(-2147483648);
	unpatchedParams->params[params::UNPATCHED_ARP_CHORD_PROBABILITY].setCurrentValueBasicForSetup(-2147483648);
	unpatchedParams->params[params::UNPATCHED_ARP_RATCHET_PROBABILITY].setCurrentValueBasicForSetup(-2147483648);
	unpatchedParams->params[params::UNPATCHED_ARP_RATCHET_AMOUNT].setCurrentValueBasicForSetup(-2147483648);
	unpatchedParams->params[params::UNPATCHED_ARP_SEQUENCE_LENGTH].setCurrentValueBasicForSetup(-2147483648);
	unpatchedParams->params[params::UNPATCHED_ARP_CHORD_POLYPHONY].setCurrentValueBasicForSetup(-2147483648);
	unpatchedParams->params[params::UNPATCHED_ARP_RHYTHM].setCurrentValueBasicForSetup(-2147483648);
	unpatchedParams->params[params::UNPATCHED_SPREAD_VELOCITY].setCurrentValueBasicForSetup(-2147483648);
	unpatchedParams->params[params::UNPATCHED_ARP_SPREAD_GATE].setCurrentValueBasicForSetup(-2147483648);
	unpatchedParams->params[params::UNPATCHED_ARP_SPREAD_OCTAVE].setCurrentValueBasicForSetup(-2147483648);

	Stutterer::initParams(paramManager);

	unpatchedParams->params[params::UNPATCHED_MOD_FX_OFFSET].setCurrentValueBasicForSetup(0);
	unpatchedParams->params[params::UNPATCHED_MOD_FX_FEEDBACK].setCurrentValueBasicForSetup(0);

	unpatchedParams->params[params::UNPATCHED_SAMPLE_RATE_REDUCTION].setCurrentValueBasicForSetup(-2147483648);

	unpatchedParams->params[params::UNPATCHED_BITCRUSHING].setCurrentValueBasicForSetup(-2147483648);

	unpatchedParams->params[params::UNPATCHED_SIDECHAIN_SHAPE].setCurrentValueBasicForSetup(-601295438);
	unpatchedParams->params[params::UNPATCHED_COMPRESSOR_THRESHOLD].setCurrentValueBasicForSetup(0);
}

void ModControllableAudio::processFX(std::span<StereoSample> buffer, ModFXType modFXType, int32_t modFXRate,
                                     int32_t modFXDepth, const Delay::State& delayWorkingState, int32_t* postFXVolume,
                                     ParamManager* paramManager, bool anySoundComingIn, q31_t reverbSendAmount) {
	const auto values = paramManager->unpatchedRenderValues();

	// Mod FX -----------------------------------------------------------------------------------
	if (modFXType == ModFXType::GRAIN) {
		processGrainFX(buffer, modFXRate, modFXDepth, postFXVolume, paramManager, anySoundComingIn, reverbSendAmount);
	}
	else {
		modfx.processModFX(buffer, modFXType, modFXRate, modFXDepth, postFXVolume, paramManager, anySoundComingIn);
	}

	// EQ -------------------------------------------------------------------------------------
	const int32_t bass = values.get(params::UNPATCHED_BASS);
	const int32_t treble = values.get(params::UNPATCHED_TREBLE);
	bool this_do_bass = bass != 0;
	bool this_do_treble = treble != 0;

	// Bass. No-change represented by 0. Off completely represented by -536870912
	int32_t positive = (bass >> 1) + 1073741824;
	int32_t bassAmount = (multiply_32x32_rshift32_rounded(positive, positive) << 1) - 536870912;

	// Treble. No-change represented by 536870912
	positive = (treble >> 1) + 1073741824;
	int32_t trebleAmount = multiply_32x32_rshift32_rounded(positive, positive) << 1;

	if (this_do_bass || this_do_treble) {

		if (this_do_bass) {
			bassFreq = getExp(120000000, (values.get(params::UNPATCHED_BASS_FREQ) >> 5) * 6);
		}

		if (this_do_treble) {
			trebleFreq = getExp(700000000, (values.get(params::UNPATCHED_TREBLE_FREQ) >> 5) * 6);
		}

		for (StereoSample& sample : buffer) {
			doEQ(this_do_bass, this_do_treble, &sample.l, &sample.r, bassAmount, trebleAmount);
		}
	}

	// Delay ----------------------------------------------------------------------------------
	delay.process(buffer, delayWorkingState);
}
void ModControllableAudio::processGrainFX(std::span<StereoSample> buffer, int32_t modFXRate, int32_t modFXDepth,
                                          int32_t* postFXVolume, ParamManager* param_manager, bool anySoundComingIn,
                                          q31_t verbAmount) {
	// this shouldn't be possible but just in case
	if (anySoundComingIn && !grainFX) [[unlikely]] {
		enableGrain();
	}

	if (grainFX) {
		int32_t reverbSendAmountAndPostFXVolume = multiply_32x32_rshift32(*postFXVolume, verbAmount) << 5;
		grainFX->processGrainFX(
		    buffer, modFXRate, modFXDepth, param_manager->getUnpatchedValueForRender(params::UNPATCHED_MOD_FX_OFFSET),
		    param_manager->getUnpatchedValueForRender(params::UNPATCHED_MOD_FX_FEEDBACK), postFXVolume,
		    anySoundComingIn, currentSong->calculateBPM(), reverbSendAmountAndPostFXVolume);
	}
}

// Sends each sample to the reverb (if sendToReverb), then applies the volume, which first steps by the increment.
// Two samples at a time with NEON, doing exactly the scalar arithmetic in each lane: multiply_32x32_rshift32() is the
// top half of the 64-bit product, which is what vmull then vshrn #32 give.
template <bool sendToReverb>
[[gnu::always_inline]] static inline void
applyReverbSendAndVolume(std::span<StereoSample> buffer, int32_t* __restrict__ reverbBuffer,
                         int32_t reverbSendAmountAndPostFXVolume, int32_t volumeL, int32_t volumeR, int32_t incrementL,
                         int32_t incrementR) {
	StereoSample* __restrict__ sample = buffer.data();
	size_t numPairs = buffer.size() / 2;

	if (numPairs != 0) {
		// The volumes for the two samples in each pair, and how much they step by from one pair to the next. Unsigned
		// so that wrapping round is defined, as it is for the scalar adds
		uint32x4_t volume = {(uint32_t)volumeL + (uint32_t)incrementL, (uint32_t)volumeR + (uint32_t)incrementR,
		                     (uint32_t)volumeL + 2 * (uint32_t)incrementL,
		                     (uint32_t)volumeR + 2 * (uint32_t)incrementR};
		uint32x4_t step = {2 * (uint32_t)incrementL, 2 * (uint32_t)incrementR, 2 * (uint32_t)incrementL,
		                   2 * (uint32_t)incrementR};
		int32x2_t send = vdup_n_s32(reverbSendAmountAndPostFXVolume);

		for (size_t i = 0; i < numPairs; i++) {
			int32x4_t lr = vld1q_s32(&sample->l); // l0, r0, l1, r1

			if constexpr (sendToReverb) {
				int32x2_t sums = vpadd_s32(vget_low_s32(lr), vget_high_s32(lr)); // l0 + r0, l1 + r1
				int32x2_t toReverb = vshl_n_s32(vshrn_n_s64(vmull_s32(sums, send), 32), 1);
				vst1_s32(reverbBuffer, vadd_s32(vld1_s32(reverbBuffer), toReverb));
				reverbBuffer += 2;
			}

			int32x4_t volumeNow = vreinterpretq_s32_u32(volume);
			int32x2_t low = vshrn_n_s64(vmull_s32(vget_low_s32(lr), vget_low_s32(volumeNow)), 32);
			int32x2_t high = vshrn_n_s64(vmull_s32(vget_high_s32(lr), vget_high_s32(volumeNow)), 32);
			vst1q_s32(&sample->l, vshlq_n_s32(vcombine_s32(low, high), 5));

			volume = vaddq_u32(volume, step);
			sample += 2;
		}
		volumeL = (uint32_t)volumeL + 2 * numPairs * (uint32_t)incrementL;
		volumeR = (uint32_t)volumeR + 2 * numPairs * (uint32_t)incrementR;
	}

	// An odd one left over
	if (buffer.size() & 1) {
		if constexpr (sendToReverb) {
			*reverbBuffer += multiply_32x32_rshift32(sample->l + sample->r, reverbSendAmountAndPostFXVolume) << 1;
		}
		volumeL += incrementL;
		volumeR += incrementR;
		sample->l = multiply_32x32_rshift32(sample->l, volumeL) << 5;
		sample->r = multiply_32x32_rshift32(sample->r, volumeR) << 5;
	}
}

void ModControllableAudio::processReverbSendAndVolume(std::span<StereoSample> buffer, int32_t* reverbBuffer,
                                                      int32_t postFXVolume, int32_t postReverbVolume,
                                                      int32_t reverbSendAmount, int32_t pan,
                                                      bool doAmplitudeIncrement) {

	int32_t reverbSendAmountAndPostFXVolume = multiply_32x32_rshift32(postFXVolume, reverbSendAmount) << 5;

	int32_t postFXAndReverbVolumeL, postFXAndReverbVolumeR;
	postFXAndReverbVolumeL = postFXAndReverbVolumeR = (multiply_32x32_rshift32(postReverbVolume, postFXVolume) << 5);
	int32_t amplitudeIncrementL = 0;
	int32_t amplitudeIncrementR = 0;

	// The amplitude increment applies to the post-FX volume. We want to have it just so that we can respond better to
	// sidechain volume ducking, which is done through post-FX volume.
	if (doAmplitudeIncrement) {
		int32_t postReverbSendVolumeIncrement =
		    deluge::divideBySmall(postReverbVolume - postReverbVolumeLastTime, (int32_t)buffer.size());
		amplitudeIncrementL = amplitudeIncrementR =
		    (multiply_32x32_rshift32(postFXVolume, postReverbSendVolumeIncrement) << 5);
	}

	if (pan != 0 && AudioEngine::renderInStereo) {
		// Set up panning
		int32_t amplitudeL;
		int32_t amplitudeR;
		shouldDoPanning(pan, &amplitudeL, &amplitudeR);

		postFXAndReverbVolumeL = multiply_32x32_rshift32(postFXAndReverbVolumeL, amplitudeL) << 2;
		postFXAndReverbVolumeR = multiply_32x32_rshift32(postFXAndReverbVolumeR, amplitudeR) << 2;

		amplitudeIncrementL = multiply_32x32_rshift32(amplitudeIncrementL, amplitudeL) << 2;
		amplitudeIncrementR = multiply_32x32_rshift32(amplitudeIncrementR, amplitudeR) << 2;
	}

	// Send to reverb, and apply post-fx and post-reverb-send volume
	if (reverbSendAmount != 0) {
		applyReverbSendAndVolume<true>(buffer, reverbBuffer, reverbSendAmountAndPostFXVolume, postFXAndReverbVolumeL,
		                               postFXAndReverbVolumeR, amplitudeIncrementL, amplitudeIncrementR);
	}
	else {
		applyReverbSendAndVolume<false>(buffer, reverbBuffer, reverbSendAmountAndPostFXVolume, postFXAndReverbVolumeL,
		                                postFXAndReverbVolumeR, amplitudeIncrementL, amplitudeIncrementR);
	}

	// We've generated some sound. If reverb is happening, make note
	if (reverbSendAmount != 0) {
		AudioEngine::timeThereWasLastSomeReverb = AudioEngine::audioSampleTimer;
	}
	postReverbVolumeLastTime = postReverbVolume;
}

void ModControllableAudio::processSRRAndBitcrushing(std::span<StereoSample> buffer, int32_t* postFXVolume,
                                                    ParamManager* paramManager) {
	const auto values = paramManager->unpatchedRenderValues();

	uint32_t bitCrushMaskForSRR = 0xFFFFFFFF;

	const int32_t srr_value = values.get(params::UNPATCHED_SAMPLE_RATE_REDUCTION);
	const int32_t bitcrushing_value = values.get(params::UNPATCHED_BITCRUSHING);
	bool srr_enabled = isSRREnabled(srr_value);

	// Bitcrushing ------------------------------------------------------------------------------
	if (isBitcrushingEnabled(bitcrushing_value)) {
		uint32_t positive_preset = (bitcrushing_value + 2147483648) >> 29;
		if (positive_preset > 4) {
			*postFXVolume >>= static_cast<int32_t>(positive_preset - 4);
		}

		// If not also doing SRR
		if (!srr_enabled) {
			uint32_t mask = 0xFFFFFFFF << (19 + (positive_preset));
			for (StereoSample& sample : buffer) {
				sample.l &= mask;
				sample.r &= mask;
			}
		}

		else {
			bitCrushMaskForSRR = 0xFFFFFFFF << (18 + (positive_preset));
		}
	}

	// Sample rate reduction -------------------------------------------------------------------------------------
	if (srr_enabled) {

		// Set up for first time
		if (!sampleRateReductionOnLastTime) {
			sampleRateReductionOnLastTime = true;
			lastSample.l = lastSample.r = 0;
			grabbedSample.l = grabbedSample.r = 0;
			lowSampleRatePos = 0;
		}

		// This function, slightly unusually, uses 22 bits to represent "1". That's 4194304. I tried using 24, but stuff
		// started clipping off where I needed it if sample rate too low

		uint32_t positive_preset = srr_value + 2147483648;
		int32_t low_sample_rate_increment = getExp(4194304, static_cast<int32_t>(positive_preset >> 3));
		auto high_sample_rate_increment =
		    static_cast<int32_t>((uint32_t{0xFFFFFFFF} / (low_sample_rate_increment >> 6)) << 6);
		// auto high_sample_rate_increment = getExp(4194304, -(int32_t)(positive_preset >> 3)); // This would work
		// too

		// Work in locals, which the compiler would otherwise have to reload after every store to the buffer
		uint32_t lowPos = lowSampleRatePos;
		uint32_t highPos = highSampleRatePos;
		StereoSample last = lastSample;
		StereoSample grabbed = grabbedSample;
		StereoSample lastGrabbed = lastGrabbedSample;

		for (StereoSample& sample : buffer) {
			// Convert down.
			// If time to "grab" another sample for down-conversion...
			if (lowPos < 4194304) {
				int32_t strength2 = lowPos;
				int32_t strength1 = 4194303 - strength2;

				lastGrabbed = grabbed; // What was current is now last
				grabbed.l = multiply_32x32_rshift32_rounded(last.l, strength1 << 9)
				            + multiply_32x32_rshift32_rounded(sample.l, strength2 << 9);
				grabbed.r = multiply_32x32_rshift32_rounded(last.r, strength1 << 9)
				            + multiply_32x32_rshift32_rounded(sample.r, strength2 << 9);
				grabbed.l &= bitCrushMaskForSRR;
				grabbed.r &= bitCrushMaskForSRR;

				// Set the "time" at which we want to "grab" our next sample for down-conversion.
				lowPos += low_sample_rate_increment;

				// "Re-sync" the up-conversion spinner.
				// I previously had it using strength2 instead of "lowSampleRatePos & 16777215", but that just works
				// better. Ah, writing the massive explanation would take ages.
				highPos = multiply_32x32_rshift32_rounded(static_cast<int32_t>(lowPos & 4194303),
				                                          high_sample_rate_increment << 8)
				          << 2;
			}
			lowPos -= 4194304; // We're one step closer to grabbing our next sample for down-conversion
			last = sample;

			// Convert up
			// Would only overshoot if we raised the sample rate during playback
			int32_t strength2 = std::min(highPos, (uint32_t)4194303);
			int32_t strength1 = 4194303 - strength2;
			sample.l = (multiply_32x32_rshift32_rounded(lastGrabbed.l, strength1 << 9)
			            + multiply_32x32_rshift32_rounded(grabbed.l, strength2 << 9))
			           << 2;
			sample.r = (multiply_32x32_rshift32_rounded(lastGrabbed.r, strength1 << 9)
			            + multiply_32x32_rshift32_rounded(grabbed.r, strength2 << 9))
			           << 2;

			highPos += high_sample_rate_increment;
		}

		lowSampleRatePos = lowPos;
		highSampleRatePos = highPos;
		lastSample = last;
		grabbedSample = grabbed;
		lastGrabbedSample = lastGrabbed;
	}
	else {
		sampleRateReductionOnLastTime = false;
	}
}

inline void ModControllableAudio::doEQ(bool doBass, bool doTreble, int32_t* inputL, int32_t* inputR, int32_t bassAmount,
                                       int32_t trebleAmount) {
	int32_t trebleOnlyL;
	int32_t trebleOnlyR;

	if (doTreble) {
		int32_t distanceToGoL = *inputL - withoutTrebleL;
		int32_t distanceToGoR = *inputR - withoutTrebleR;
		withoutTrebleL += multiply_32x32_rshift32(distanceToGoL, trebleFreq) << 1;
		withoutTrebleR += multiply_32x32_rshift32(distanceToGoR, trebleFreq) << 1;
		trebleOnlyL = *inputL - withoutTrebleL;
		trebleOnlyR = *inputR - withoutTrebleR;
		*inputL = withoutTrebleL; // Input now has had the treble removed. Or is this bad?
		*inputR = withoutTrebleR; // Input now has had the treble removed. Or is this bad?
	}

	if (doBass) {
		int32_t distanceToGoL = *inputL - bassOnlyL;
		int32_t distanceToGoR = *inputR - bassOnlyR;
		bassOnlyL += multiply_32x32_rshift32(distanceToGoL, bassFreq); // 33554432
		bassOnlyR += multiply_32x32_rshift32(distanceToGoR, bassFreq); // 33554432
	}

	if (doTreble) {
		*inputL += (multiply_32x32_rshift32(trebleOnlyL, trebleAmount) << 3);
		*inputR += (multiply_32x32_rshift32(trebleOnlyR, trebleAmount) << 3);
	}
	if (doBass) {
		*inputL += (multiply_32x32_rshift32(bassOnlyL, bassAmount) << 3);
		*inputR += (multiply_32x32_rshift32(bassOnlyR, bassAmount) << 3);
	}
}

void ModControllableAudio::writeAttributesToFile(Serializer& writer) {
	writer.writeAttribute("modFXType", (char*)fxTypeToString(modFXType_));
	writer.writeAttribute("lpfMode", (char*)lpfTypeToString(lpfMode));
	// Community Firmware parameters (always write them after the official ones, just before closing the parent tag)
	writer.writeAttribute("hpfMode", (char*)lpfTypeToString(hpfMode));
	writer.writeAttribute("filterRoute", (char*)filterRouteToString(filterRoute));
	if (clippingAmount) {
		writer.writeAttribute("clippingAmount", clippingAmount);
	}
}

void ModControllableAudio::writeTagsToFile(Serializer& writer, bool savingSong) {
	if (savingSong && presets_ != nullptr) {
		if (presets_->hasPatchCables) {
			// Writing can service MIDI input, whose linked edits change the table, so both tags write one copy of
			// it, keeping each route's strength and polarity together.
			const PatchCablePresetValues table = presets_->patchCables;
			writer.writeOpeningTagBeginning("presetPatchCables");
			for (int32_t c = 0; c < table.count; ++c) {
				const auto& entry = table.entries[c];
				std::array<char, 80> key = patchRouteKey(entry.id);
				if (key[0] != 0) {
					writer.writeAttribute(key.data(), entry.value);
				}
			}
			writer.closeTag();
			// Each route's polarity, which a reset recreating it gives it, in a tag of its own, which firmware
			// reading only the strengths skips.
			if (table.polarity_known.any()) {
				writer.writeOpeningTagBeginning("presetPatchCablePolarities");
				for (int32_t c = 0; c < table.count; ++c) {
					std::array<char, 80> key = patchRouteKey(table.entries.at(c).id);
					std::optional<Polarity> polarity = table.polarityAt(c);
					if (key.front() != 0 && polarity.has_value()) {
						// Each polarity's name is a string literal, so null-terminated.
						// NOLINTNEXTLINE(bugprone-suspicious-stringview-data-usage)
						writer.writeAttribute(key.data(), polarityToString(*polarity).data());
					}
				}
				writer.closeTag();
			}
		}
		writePresetParams(writer, "presetPatchedParams", params::Kind::PATCHED, presets_->patched,
		                  presets_->patchedKnown);
		writePresetParams(writer, "presetUnpatchedParams", unpatchedParamKind_, presets_->unpatched,
		                  presets_->unpatchedKnown);
	}
	// Delay
	writer.writeOpeningTagBeginning("delay");
	writer.writeAttribute("pingPong", delay.pingPong);
	writer.writeAttribute("analog", delay.analog);
	writer.writeAbsoluteSyncLevelToFile(currentSong, "syncLevel", delay.syncLevel, true);
	// Community Firmware parameters (always write them after the official ones, just before closing the parent tag)
	writer.writeSyncTypeToFile(currentSong, "syncType", delay.syncType, true);
	writer.closeTag();

	// MIDI knobs
	if (midi_knobs.size() > 0) {
		writer.writeArrayStart("midiKnobs");
		for (MIDIKnob& knob : midi_knobs) {
			writer.writeOpeningTagBeginning("midiKnob", true);
			knob.midiInput.writeAttributesToFile(
			    writer,
			    MIDI_MESSAGE_CC); // Writes channel and CC, but not device - we do that below.
			writer.writeAttribute("relative", knob.relative);
			writer.writeAttribute(
			    "controlsParam", params::paramNameForFile(unpatchedParamKind_, knob.paramDescriptor.getJustTheParam()));
			if (!knob.paramDescriptor.isJustAParam()) { // TODO: this only applies to Sounds
				writer.writeAttribute("patchAmountFromSource",
				                      sourceToString(knob.paramDescriptor.getTopLevelSource()));

				if (knob.paramDescriptor.hasSecondSource()) {
					writer.writeAttribute("patchAmountFromSecondSource",
					                      sourceToString(knob.paramDescriptor.getSecondSourceFromTop()));
				}
			}

			// Because we manually called LearnedMIDI::writeAttributesToFile() above, we have to give the MIDIDevice its
			// own tag, cos that can't be written as just an attribute.
			if (knob.midiInput.cable != nullptr) {
				writer.writeOpeningTagEnd();
				knob.midiInput.cable->writeReferenceToFile(writer);
				writer.writeClosingTag("midiKnob", true, true);
			}
			else {
				writer.closeTag();
			}
		}
		writer.writeArrayEnding("midiKnobs");
	}

	// Sidechain (renamed from "compressor" from the official firmware)
	writer.writeOpeningTagBeginning("sidechain");
	writer.writeAttribute("attack", sidechain.attack);
	writer.writeAttribute("release", sidechain.release);
	writer.writeAbsoluteSyncLevelToFile(currentSong, "syncLevel", sidechain.syncLevel, true);
	// Community Firmware parameters (always write them after the official ones, just before closing the parent tag)
	writer.writeSyncTypeToFile(currentSong, "syncType", sidechain.syncType, true);
	writer.closeTag();

	// Audio compressor (this section is all new so we write it at the end)
	writer.writeOpeningTagBeginning("audioCompressor");
	writer.writeAttribute("attack", compressor.getAttack());
	writer.writeAttribute("release", compressor.getRelease());
	writer.writeAttribute("thresh", compressor.getThreshold());
	writer.writeAttribute("ratio", compressor.getRatio());
	writer.writeAttribute("compHPF", compressor.getSidechain());
	writer.writeAttribute("compBlend", compressor.getBlend());
	writer.closeTag();

	// Stutter
	writer.writeOpeningTagBeginning("stutter");
	writer.writeAttribute("quantized", stutterConfig.quantized);
	writer.writeAttribute("reverse", stutterConfig.reversed);
	writer.writeAttribute("pingPong", stutterConfig.pingPong);
	writer.closeTag();
}

void ModControllableAudio::writeParamAttributesToFile(Serializer& writer, ParamManager* paramManager,
                                                      bool writeAutomation, int32_t* valuesForOverride) {
	// A song holds the parameters in the tags writeParamTagsToFile() writes.
	if (writeAutomation) {
		return;
	}
	UnpatchedParamSet* unpatchedParams = paramManager->getUnpatchedParamSet();

	unpatchedParams->writeParamAsAttribute(writer, "stutterRate", params::UNPATCHED_STUTTER_RATE, writeAutomation,
	                                       false, valuesForOverride);
	unpatchedParams->writeParamAsAttribute(writer, "sampleRateReduction", params::UNPATCHED_SAMPLE_RATE_REDUCTION,
	                                       writeAutomation, false, valuesForOverride);
	unpatchedParams->writeParamAsAttribute(writer, "bitCrush", params::UNPATCHED_BITCRUSHING, writeAutomation, false,
	                                       valuesForOverride);
	unpatchedParams->writeParamAsAttribute(writer, "modFXOffset", params::UNPATCHED_MOD_FX_OFFSET, writeAutomation,
	                                       false, valuesForOverride);
	unpatchedParams->writeParamAsAttribute(writer, "modFXFeedback", params::UNPATCHED_MOD_FX_FEEDBACK, writeAutomation,
	                                       false, valuesForOverride);
	// Community Firmware parameters (always write them after the official ones, just before closing the parent tag)
	unpatchedParams->writeParamAsAttribute(writer, "compressorThreshold", params::UNPATCHED_COMPRESSOR_THRESHOLD,
	                                       writeAutomation, false, valuesForOverride);

	unpatchedParams->writeParamAsAttribute(writer, "arpeggiatorGate", params::UNPATCHED_ARP_GATE, writeAutomation);
	unpatchedParams->writeParamAsAttribute(writer, "noteProbability", params::UNPATCHED_NOTE_PROBABILITY,
	                                       writeAutomation);
	unpatchedParams->writeParamAsAttribute(writer, "bassProbability", params::UNPATCHED_ARP_BASS_PROBABILITY,
	                                       writeAutomation);
	unpatchedParams->writeParamAsAttribute(writer, "swapProbability", params::UNPATCHED_ARP_SWAP_PROBABILITY,
	                                       writeAutomation);
	unpatchedParams->writeParamAsAttribute(writer, "glideProbability", params::UNPATCHED_ARP_GLIDE_PROBABILITY,
	                                       writeAutomation);
	unpatchedParams->writeParamAsAttribute(writer, "reverseProbability", params::UNPATCHED_REVERSE_PROBABILITY,
	                                       writeAutomation);
	unpatchedParams->writeParamAsAttribute(writer, "chordProbability", params::UNPATCHED_ARP_CHORD_PROBABILITY,
	                                       writeAutomation);
	unpatchedParams->writeParamAsAttribute(writer, "ratchetProbability", params::UNPATCHED_ARP_RATCHET_PROBABILITY,
	                                       writeAutomation);
	unpatchedParams->writeParamAsAttribute(writer, "ratchetAmount", params::UNPATCHED_ARP_RATCHET_AMOUNT,
	                                       writeAutomation);
	unpatchedParams->writeParamAsAttribute(writer, "sequenceLength", params::UNPATCHED_ARP_SEQUENCE_LENGTH,
	                                       writeAutomation);
	unpatchedParams->writeParamAsAttribute(writer, "chordPolyphony", params::UNPATCHED_ARP_CHORD_POLYPHONY,
	                                       writeAutomation);
	unpatchedParams->writeParamAsAttribute(writer, "rhythm", params::UNPATCHED_ARP_RHYTHM, writeAutomation);
	unpatchedParams->writeParamAsAttribute(writer, "spreadVelocity", params::UNPATCHED_SPREAD_VELOCITY,
	                                       writeAutomation);
	unpatchedParams->writeParamAsAttribute(writer, "spreadGate", params::UNPATCHED_ARP_SPREAD_GATE, writeAutomation);
	unpatchedParams->writeParamAsAttribute(writer, "spreadOctave", params::UNPATCHED_ARP_SPREAD_OCTAVE,
	                                       writeAutomation);
}

// A song holds a fixed collection's parameters in one tag, keyed by name. Each one's string holds its whole state.
void ModControllableAudio::writeLayeredParamTags(Serializer& writer, ParamManager* paramManager) {
	for (auto* summary = paramManager->summaries; summary->paramCollection != nullptr; ++summary) {
		auto kind = summary->paramCollection->getParamKind();
		bool patched = kind == params::Kind::PATCHED;
		if (!patched && kind != params::Kind::UNPATCHED_SOUND && kind != params::Kind::UNPATCHED_GLOBAL) {
			continue;
		}
		auto* set = static_cast<ParamSet*>(summary->paramCollection);
		params::ParamType first = patched ? 0 : params::UNPATCHED_START;
		writer.writeOpeningTagBeginning(patched ? "layeredPatchedParams" : "layeredUnpatchedParams");
		for (int32_t p = 0; p < set->getNumParams(); ++p) {
			char const* name = params::paramKeyForFile(kind, first + p);
			if (strcmp(name, "none") == 0) {
				continue;
			}
			// Copy each parameter just before writing it: writing can run playback and MIDI input, which may change
			// it.
			AutoParamSnapshot copy;
			if (!copy.take(set->params[p], set->getClipValueStorage(p))) {
				// The copy then has no curve. Fail the save.
				writer.reportError(Error::INSUFFICIENT_RAM);
			}
			writer.insertCommaIfNeeded();
			writer.write("\n");
			writer.printIndents();
			writer.writeTagNameAndSeperator(name);
			writer.write("\"");
			copy.param().writeLayeredToFile(writer);
			writer.write("\"");
		}
		writer.closeTag();
	}
}

// Reads a tag written by writeLayeredParamTags(). Returns whether tagName was one.
bool ModControllableAudio::readLayeredParamTag(Deserializer& reader, char const* tagName,
                                               ParamManagerForTimeline* paramManager, int32_t readAutomationUpToPos) {
	bool patched = strcmp(tagName, "layeredPatchedParams") == 0;
	if (!patched && strcmp(tagName, "layeredUnpatchedParams") != 0) {
		return false;
	}
	ParamCollectionSummary* summary = paramManager->getUnpatchedParamSetSummary();
	if (patched) {
		summary =
		    paramManager->getExpressionParamSetOffset() >= 3 ? paramManager->getPatchedParamSetSummary() : nullptr;
	}
	auto* set = (summary != nullptr) ? static_cast<ParamSet*>(summary->paramCollection) : nullptr;
	readNamedParameterObject(reader, patched ? "layeredPatchedParams" : "layeredUnpatchedParams",
	                         [&](char const* name, Deserializer& value) {
		                         if (set == nullptr) {
			                         return;
		                         }
		                         auto kind = set->getParamKind();
		                         params::ParamType id = util::to_underlying(params::GLOBAL_NONE);
		                         if (kind == params::Kind::PATCHED || kind == params::Kind::UNPATCHED_SOUND
		                             || kind == params::Kind::UNPATCHED_GLOBAL) {
			                         id = params::fileKeyToParam(kind, name);
		                         }
		                         else {
			                         // A set whose owner hasn't named its kind yet. A name belongs to one kind only.
			                         id = params::fileKeyToParam(params::Kind::UNPATCHED_SOUND, name);
			                         if (id == util::to_underlying(params::GLOBAL_NONE)) {
				                         id = params::fileKeyToParam(params::Kind::UNPATCHED_GLOBAL, name);
			                         }
		                         }
		                         int32_t p = patched ? id : id - params::UNPATCHED_START;
		                         if (id != util::to_underlying(params::GLOBAL_NONE) && p >= 0
		                             && p < set->getNumParams()) {
			                         set->readLayeredParam(value, summary, p, readAutomationUpToPos);
		                         }
	                         });
	return true;
}

void ModControllableAudio::writeParamTagsToFile(Serializer& writer, ParamManager* paramManager, bool writeAutomation,
                                                int32_t* valuesForOverride) {
	if (writeAutomation) {
		writeLayeredParamTags(writer, paramManager);
		return;
	}
	UnpatchedParamSet* unpatchedParams = paramManager->getUnpatchedParamSet();

	writer.writeOpeningTagBeginning("equalizer");
	unpatchedParams->writeParamAsAttribute(writer, "bass", params::UNPATCHED_BASS, writeAutomation, false,
	                                       valuesForOverride);
	unpatchedParams->writeParamAsAttribute(writer, "treble", params::UNPATCHED_TREBLE, writeAutomation, false,
	                                       valuesForOverride);
	unpatchedParams->writeParamAsAttribute(writer, "bassFrequency", params::UNPATCHED_BASS_FREQ, writeAutomation, false,
	                                       valuesForOverride);
	unpatchedParams->writeParamAsAttribute(writer, "trebleFrequency", params::UNPATCHED_TREBLE_FREQ, writeAutomation,
	                                       false, valuesForOverride);
	writer.closeTag();
}

bool ModControllableAudio::readParamTagFromFile(Deserializer& reader, char const* tagName,
                                                ParamManagerForTimeline* paramManager, int32_t readAutomationUpToPos) {
	ParamCollectionSummary* unpatchedParamsSummary = paramManager->getUnpatchedParamSetSummary();
	UnpatchedParamSet* unpatchedParams = (UnpatchedParamSet*)unpatchedParamsSummary->paramCollection;

	if (readLayeredParamTag(reader, tagName, paramManager, readAutomationUpToPos)) {
		return true;
	}

	if (!strcmp(tagName, "equalizer")) {
		reader.match('{');
		while (*(tagName = reader.readNextTagOrAttributeName())) {
			if (!strcmp(tagName, "bass")) {
				unpatchedParams->readParam(reader, unpatchedParamsSummary, params::UNPATCHED_BASS,
				                           readAutomationUpToPos);
				reader.exitTag("bass");
			}
			else if (!strcmp(tagName, "treble")) {
				unpatchedParams->readParam(reader, unpatchedParamsSummary, params::UNPATCHED_TREBLE,
				                           readAutomationUpToPos);
				reader.exitTag("treble");
			}
			else if (!strcmp(tagName, "bassFrequency")) {
				unpatchedParams->readParam(reader, unpatchedParamsSummary, params::UNPATCHED_BASS_FREQ,
				                           readAutomationUpToPos);
				reader.exitTag("bassFrequency");
			}
			else if (!strcmp(tagName, "trebleFrequency")) {
				unpatchedParams->readParam(reader, unpatchedParamsSummary, params::UNPATCHED_TREBLE_FREQ,
				                           readAutomationUpToPos);
				reader.exitTag("trebleFrequency");
			}
		}
		reader.exitTag("equalizer", true);
	}

	else if (!strcmp(tagName, "stutterRate")) {
		unpatchedParams->readParam(reader, unpatchedParamsSummary, params::UNPATCHED_STUTTER_RATE,
		                           readAutomationUpToPos);
		reader.exitTag("stutterRate");
	}

	else if (!strcmp(tagName, "sampleRateReduction")) {
		unpatchedParams->readParam(reader, unpatchedParamsSummary, params::UNPATCHED_SAMPLE_RATE_REDUCTION,
		                           readAutomationUpToPos);
		reader.exitTag("sampleRateReduction");
	}

	else if (!strcmp(tagName, "bitCrush")) {
		unpatchedParams->readParam(reader, unpatchedParamsSummary, params::UNPATCHED_BITCRUSHING,
		                           readAutomationUpToPos);
		reader.exitTag("bitCrush");
	}

	else if (!strcmp(tagName, "modFXOffset")) {
		unpatchedParams->readParam(reader, unpatchedParamsSummary, params::UNPATCHED_MOD_FX_OFFSET,
		                           readAutomationUpToPos);
		reader.exitTag("modFXOffset");
	}

	else if (!strcmp(tagName, "modFXFeedback")) {
		unpatchedParams->readParam(reader, unpatchedParamsSummary, params::UNPATCHED_MOD_FX_FEEDBACK,
		                           readAutomationUpToPos);
		reader.exitTag("modFXFeedback");
	}
	else if (!strcmp(tagName, "compressorThreshold")) {
		unpatchedParams->readParam(reader, unpatchedParamsSummary, params::UNPATCHED_COMPRESSOR_THRESHOLD,
		                           readAutomationUpToPos);
		reader.exitTag("compressorThreshold");
	}

	// Arpeggiator stuff

	else if (!strcmp(tagName, "arpeggiatorGate")) {
		unpatchedParams->readParam(reader, unpatchedParamsSummary, params::UNPATCHED_ARP_GATE, readAutomationUpToPos);
		reader.exitTag("arpeggiatorGate");
	}

	else if (!strcmp(tagName, "ratchetAmount")) {
		unpatchedParams->readParam(reader, unpatchedParamsSummary, params::UNPATCHED_ARP_RATCHET_AMOUNT,
		                           readAutomationUpToPos);
		reader.exitTag("ratchetAmount");
	}

	else if (!strcmp(tagName, "ratchetProbability")) {
		unpatchedParams->readParam(reader, unpatchedParamsSummary, params::UNPATCHED_ARP_RATCHET_PROBABILITY,
		                           readAutomationUpToPos);
		reader.exitTag("ratchetProbability");
	}

	else if (!strcmp(tagName, "chordPolyphony")) {
		unpatchedParams->readParam(reader, unpatchedParamsSummary, params::UNPATCHED_ARP_CHORD_POLYPHONY,
		                           readAutomationUpToPos);
		reader.exitTag("chordPolyphony");
	}

	else if (!strcmp(tagName, "chordProbability")) {
		unpatchedParams->readParam(reader, unpatchedParamsSummary, params::UNPATCHED_ARP_CHORD_PROBABILITY,
		                           readAutomationUpToPos);
		reader.exitTag("chordProbability");
	}

	else if (!strcmp(tagName, "reverseProbability")) {
		unpatchedParams->readParam(reader, unpatchedParamsSummary, params::UNPATCHED_REVERSE_PROBABILITY,
		                           readAutomationUpToPos);
		reader.exitTag("reverseProbability");
	}

	else if (!strcmp(tagName, "bassProbability")) {
		unpatchedParams->readParam(reader, unpatchedParamsSummary, params::UNPATCHED_ARP_BASS_PROBABILITY,
		                           readAutomationUpToPos);
		reader.exitTag("bassProbability");
	}

	else if (!strcmp(tagName, "swapProbability")) {
		unpatchedParams->readParam(reader, unpatchedParamsSummary, params::UNPATCHED_ARP_SWAP_PROBABILITY,
		                           readAutomationUpToPos);
		reader.exitTag("swapProbability");
	}

	else if (!strcmp(tagName, "glideProbability")) {
		unpatchedParams->readParam(reader, unpatchedParamsSummary, params::UNPATCHED_ARP_GLIDE_PROBABILITY,
		                           readAutomationUpToPos);
		reader.exitTag("glideProbability");
	}

	else if (!strcmp(tagName, "noteProbability")) {
		unpatchedParams->readParam(reader, unpatchedParamsSummary, params::UNPATCHED_NOTE_PROBABILITY,
		                           readAutomationUpToPos);
		reader.exitTag("noteProbability");
	}

	else if (!strcmp(tagName, "sequenceLength")) {
		unpatchedParams->readParam(reader, unpatchedParamsSummary, params::UNPATCHED_ARP_SEQUENCE_LENGTH,
		                           readAutomationUpToPos);
		reader.exitTag("sequenceLength");
	}

	else if (!strcmp(tagName, "rhythm")) {
		unpatchedParams->readParam(reader, unpatchedParamsSummary, params::UNPATCHED_ARP_RHYTHM, readAutomationUpToPos);
		reader.exitTag("rhythm");
	}

	else if (!strcmp(tagName, "spreadVelocity")) {
		unpatchedParams->readParam(reader, unpatchedParamsSummary, params::UNPATCHED_SPREAD_VELOCITY,
		                           readAutomationUpToPos);
		reader.exitTag("spreadVelocity");
	}

	else if (!strcmp(tagName, "spreadGate")) {
		unpatchedParams->readParam(reader, unpatchedParamsSummary, params::UNPATCHED_ARP_SPREAD_GATE,
		                           readAutomationUpToPos);
		reader.exitTag("spreadGate");
	}

	else if (!strcmp(tagName, "spreadOctave")) {
		unpatchedParams->readParam(reader, unpatchedParamsSummary, params::UNPATCHED_ARP_SPREAD_OCTAVE,
		                           readAutomationUpToPos);
		reader.exitTag("spreadOctave");
	}

	else {
		return false;
	}

	return true;
}

// paramManager is optional
Error ModControllableAudio::readTagFromFile(Deserializer& reader, char const* tagName,
                                            ParamManagerForTimeline* paramManager, int32_t readAutomationUpToPos,
                                            ArpeggiatorSettings* arpSettings, Song* song) {

	int32_t p;

	if (strcmp(tagName, "presetPatchCables") == 0) {
		PresetValues* presets = ensurePresets();
		// Polarities known already, as read before the strengths in a file whose fields are reordered, are kept for
		// their routes.
		std::optional<PatchCablePresetValues> polarities_read;
		if (presets != nullptr) {
			if (presets->patchCables.polarity_known.any()) {
				polarities_read = presets->patchCables;
			}
			presets->patchCables.clear();
		}
		// A route the preset doesn't have has no baseline, which reads as zero.
		readNamedParameterObject(reader, "presetPatchCables", [&](char const* name, Deserializer& value) {
			uint32_t id = patchRouteFromKey(name);
			if (presets != nullptr && id != 0 && presets->patchCables.count < kMaxNumPatchCables) {
				presets->patchCables.entries.at(presets->patchCables.count++) = {
				    .id = id, .value = value.readTagOrAttributeValueInt()};
			}
		});
		if (presets != nullptr) {
			presets->hasPatchCables = true;
		}
		if (polarities_read.has_value()) {
			for (int32_t c = 0; c < polarities_read->count; ++c) {
				std::optional<Polarity> polarity = polarities_read->polarityAt(c);
				if (polarity.has_value()) {
					presets->patchCables.notePolarity(polarities_read->entries.at(c).id, *polarity, true);
				}
			}
		}
		parameterBaselinesChanged();
		return Error::NONE;
	}
	if (strcmp(tagName, "presetPatchCablePolarities") == 0) {
		// Written after the strengths. In a file whose fields are reordered, a route not read yet takes an entry,
		// which reading the strengths keeps the polarity of.
		PresetValues* presets = ensurePresets();
		readNamedParameterObject(reader, "presetPatchCablePolarities", [&](char const* name, Deserializer& value) {
			uint32_t id = patchRouteFromKey(name);
			char const* polarity = value.readTagOrAttributeValue();
			if (presets == nullptr || id == 0) {
				return;
			}
			auto& table = presets->patchCables;
			if (std::ranges::none_of(std::span(table.entries).first(table.count),
			                         [id](const auto& entry) { return entry.id == id; })
			    && table.count < kMaxNumPatchCables) {
				table.entries.at(table.count++) = {.id = id, .value = 0};
			}
			table.notePolarity(id, stringToPolarity(polarity), true);
		});
		return Error::NONE;
	}
	if (strcmp(tagName, "presetPatchedParams") == 0 || strcmp(tagName, "presetUnpatchedParams") == 0) {
		bool patched = strcmp(tagName, "presetPatchedParams") == 0;
		PresetValues* presets = ensurePresets();
		if (patched) {
			readPresetParams(reader, "presetPatchedParams", params::Kind::PATCHED,
			                 presets != nullptr ? &presets->patched : nullptr,
			                 presets != nullptr ? &presets->patchedKnown : nullptr);
		}
		else {
			readPresetParams(reader, "presetUnpatchedParams", unpatchedParamKind_,
			                 presets != nullptr ? &presets->unpatched : nullptr,
			                 presets != nullptr ? &presets->unpatchedKnown : nullptr);
		}
		parameterBaselinesChanged();
		return Error::NONE;
	}

	if (!strcmp(tagName, "lpfMode")) {
		lpfMode = stringToLPFType(reader.readTagOrAttributeValue());
		reader.exitTag("lpfMode");
	}
	else if (!strcmp(tagName, "hpfMode")) {
		hpfMode = stringToLPFType(reader.readTagOrAttributeValue());
		reader.exitTag("hpfMode");
	}
	else if (!strcmp(tagName, "filterRoute")) {
		filterRoute = stringToFilterRoute(reader.readTagOrAttributeValue());
		reader.exitTag("filterRoute");
	}

	else if (!strcmp(tagName, "clippingAmount")) {
		clippingAmount = reader.readTagOrAttributeValueInt();
		reader.exitTag("clippingAmount");
	}

	// Arpeggiator

	else if (!strcmp(tagName, "arpeggiator") && arpSettings != nullptr) {
		// Set default values in case they are not configured
		arpSettings->syncType = SYNC_TYPE_EVEN;
		arpSettings->syncLevel = SYNC_LEVEL_NONE;
		reader.match('{');
		while (*(tagName = reader.readNextTagOrAttributeName())) {
			bool readAndExited = arpSettings->readCommonTagsFromFile(reader, tagName, song);
			if (!readAndExited) {
				reader.exitTag(tagName);
			}
		}

		reader.exitTag("arpeggiator", true);
	}

	// Stutter

	else if (!strcmp(tagName, "stutter")) {
		// Set default values in case they are not configured
		stutterConfig.useSongStutter = true;
		stutterConfig.quantized = true;
		stutterConfig.reversed = false;
		stutterConfig.pingPong = false;
		reader.match('{');
		while (*(tagName = reader.readNextTagOrAttributeName())) {
			if (!strcmp(tagName, "quantized")) {
				int32_t contents = reader.readTagOrAttributeValueInt();
				stutterConfig.quantized = static_cast<bool>(std::clamp(contents, 0_i32, 1_i32));
				reader.exitTag("quantized");
			}
			else if (!strcmp(tagName, "reverse")) {
				int32_t contents = reader.readTagOrAttributeValueInt();
				stutterConfig.reversed = static_cast<bool>(std::clamp(contents, 0_i32, 1_i32));
				reader.exitTag("reverse");
			}
			else if (!strcmp(tagName, "pingPong")) {
				int32_t contents = reader.readTagOrAttributeValueInt();
				stutterConfig.pingPong = static_cast<bool>(std::clamp(contents, 0_i32, 1_i32));
				reader.exitTag("pingPong");
			}
		}
		reader.exitTag("stutter", true);
	}

	else if (!strcmp(tagName, "delay")) {
		// Set default values in case they are not configured
		delay.syncType = SYNC_TYPE_EVEN;
		delay.syncLevel = SYNC_LEVEL_NONE;
		reader.match('{');
		while (*(tagName = reader.readNextTagOrAttributeName())) {

			// These first two ensure compatibility with old files (pre late 2016 I think?)
			if (!strcmp(tagName, "feedback")) {
				p = params::GLOBAL_DELAY_FEEDBACK;
doReadPatchedParam:
				if (paramManager) {
					if (!paramManager->containsAnyMainParamCollections()) {
						Error error = Sound::createParamManagerForLoading(paramManager);
						if (error != Error::NONE) {
							return error;
						}
					}
					ParamCollectionSummary* patchedParamsSummary = paramManager->getPatchedParamSetSummary();
					PatchedParamSet* patchedParams = (PatchedParamSet*)patchedParamsSummary->paramCollection;
					patchedParams->readParam(reader, patchedParamsSummary, params::GLOBAL_DELAY_FEEDBACK,
					                         readAutomationUpToPos);
				}
				reader.exitTag();
			}
			else if (!strcmp(tagName, "rate")) {
				p = params::GLOBAL_DELAY_RATE;
				goto doReadPatchedParam;
			}

			else if (!strcmp(tagName, "pingPong")) {
				int32_t contents = reader.readTagOrAttributeValueInt();
				delay.pingPong = static_cast<bool>(std::clamp(contents, 0_i32, 1_i32));
				reader.exitTag("pingPong");
			}
			else if (!strcmp(tagName, "analog")) {
				int32_t contents = reader.readTagOrAttributeValueInt();
				delay.analog = static_cast<bool>(std::clamp(contents, 0_i32, 1_i32));
				reader.exitTag("analog");
			}
			else if (!strcmp(tagName, "syncType")) {
				delay.syncType = (SyncType)reader.readTagOrAttributeValueInt();
				reader.exitTag("syncType");
			}
			else if (!strcmp(tagName, "syncLevel")) {
				delay.syncLevel =
				    (SyncLevel)song->convertSyncLevelFromFileValueToInternalValue(reader.readTagOrAttributeValueInt());
				reader.exitTag("syncLevel");
			}
			else {
				reader.exitTag(tagName);
			}
		}
		reader.exitTag("delay", true);
	}

	else if (!strcmp(tagName, "audioCompressor")) {
		reader.match('{');
		while (*(tagName = reader.readNextTagOrAttributeName())) {
			if (!strcmp(tagName, "attack")) {
				q31_t masterCompressorAttack = reader.readTagOrAttributeValueInt();
				compressor.setAttack(masterCompressorAttack);
				reader.exitTag("attack");
			}
			else if (!strcmp(tagName, "release")) {
				q31_t masterCompressorRelease = reader.readTagOrAttributeValueInt();
				compressor.setRelease(masterCompressorRelease);
				reader.exitTag("release");
			}
			else if (!strcmp(tagName, "thresh")) {
				q31_t masterCompressorThresh = reader.readTagOrAttributeValueInt();
				compressor.setThreshold(masterCompressorThresh);
				reader.exitTag("thresh");
			}
			else if (!strcmp(tagName, "ratio")) {
				q31_t masterCompressorRatio = reader.readTagOrAttributeValueInt();
				compressor.setRatio(masterCompressorRatio);
				reader.exitTag("ratio");
			}
			else if (!strcmp(tagName, "compHPF")) {
				q31_t masterCompressorSidechain = reader.readTagOrAttributeValueInt();
				compressor.setSidechain(masterCompressorSidechain);
				reader.exitTag("compHPF");
			}
			else if (!strcmp(tagName, "compBlend")) {
				q31_t masterCompressorBlend = reader.readTagOrAttributeValueInt();
				compressor.setBlend(masterCompressorBlend);
				reader.exitTag("compBlend");
			}
			else {
				reader.exitTag(tagName);
			}
		}
		reader.exitTag("audioCompressor", true);
	}
	// this is actually the sidechain but pre c1.1 songs save it as compressor
	else if (!strcmp(tagName, "compressor") || !strcmp(tagName, "sidechain")) { // Remember, Song doesn't use this
		// Set default values in case they are not configured
		const char* name = tagName;
		sidechain.syncType = SYNC_TYPE_EVEN;
		sidechain.syncLevel = SYNC_LEVEL_NONE;

		reader.match('{');
		while (*(tagName = reader.readNextTagOrAttributeName())) {
			if (!strcmp(tagName, "attack")) {
				sidechain.attack = reader.readTagOrAttributeValueInt();
				reader.exitTag("attack");
			}
			else if (!strcmp(tagName, "release")) {
				sidechain.release = reader.readTagOrAttributeValueInt();
				reader.exitTag("release");
			}
			else if (!strcmp(tagName, "syncType")) {
				sidechain.syncType = (SyncType)reader.readTagOrAttributeValueInt();
				reader.exitTag("syncType");
			}
			else if (!strcmp(tagName, "syncLevel")) {
				sidechain.syncLevel =
				    (SyncLevel)song->convertSyncLevelFromFileValueToInternalValue(reader.readTagOrAttributeValueInt());
				reader.exitTag("syncLevel");
			}
			else {
				reader.exitTag(tagName);
			}
		}
		reader.exitTag(name, true);
	}

	else if (!strcmp(tagName, "midiKnobs")) {
		reader.match('[');
		while (*(tagName = reader.readNextTagOrAttributeName())) {
			if (reader.match('{') && !strcmp(tagName, "midiKnob")) {

				MIDICable* cable = nullptr;
				uint8_t channel = 0;
				uint8_t cc_number = 0;
				bool relative = false;
				uint8_t p = params::GLOBAL_NONE;
				PatchSource s = PatchSource::NOT_AVAILABLE;
				PatchSource s2 = PatchSource::NOT_AVAILABLE;

				while (*(tagName = reader.readNextTagOrAttributeName())) {
					if (!strcmp(tagName, "device")) {
						cable = MIDIDeviceManager::readDeviceReferenceFromFile(reader);
					}
					else if (!strcmp(tagName, "channel")) {
						channel = reader.readTagOrAttributeValueInt();
					}
					else if (strcmp(tagName, "ccNumber") == 0) {
						cc_number = reader.readTagOrAttributeValueInt();
					}
					else if (!strcmp(tagName, "relative")) {
						relative = reader.readTagOrAttributeValueInt() != 0;
					}
					else if (!strcmp(tagName, "controlsParam")) {
						// if the unpatched kind for the current mod controllable is sound then we also want to check
						// against patched params. Otherwise skip them to avoid a bug from patched volume params having
						// the same name in files as unpatched global volumes
						p = params::fileStringToParam(unpatchedParamKind_, reader.readTagOrAttributeValue(),
						                              unpatchedParamKind_
						                                  == deluge::modulation::params::Kind::UNPATCHED_SOUND);
					}
					else if (!strcmp(tagName, "patchAmountFromSource")) {
						s = stringToSource(reader.readTagOrAttributeValue());
					}
					else if (!strcmp(tagName, "patchAmountFromSecondSource")) {
						s2 = stringToSource(reader.readTagOrAttributeValue());
					}
					reader.exitTag();
				}
				reader.match('}'); // close value object.
				reader.match('}'); // close box.

				if (p != params::GLOBAL_NONE && p != params::PLACEHOLDER_RANGE) {
					try {
						MIDIKnob& new_knob = midi_knobs.emplace_back();
						new_knob.midiInput.cable = cable;
						new_knob.midiInput.channelOrZone = channel;
						new_knob.midiInput.noteOrCC = cc_number;
						new_knob.relative = relative;

						if (s == PatchSource::NOT_AVAILABLE) {
							new_knob.paramDescriptor.setToHaveParamOnly(p);
						}
						else if (s2 == PatchSource::NOT_AVAILABLE) {
							new_knob.paramDescriptor.setToHaveParamAndSource(p, s);
						}
						else {
							new_knob.paramDescriptor.setToHaveParamAndTwoSources(p, s, s2);
						}
					} catch (deluge::exception e) {
						if (e == deluge::exception::BAD_ALLOC) {
							// If we run out of memory, we just ignore the knob
							// TODO(@stellar-aria): This is bad practice, we should handle this better, but it
							//  currently follows the previous implementation
						}
						else {
							throw e;
						}
					}
				}
			}
			reader.exitTag();
		}
		reader.match(']'); // close array.
		reader.exitTag("midiKnobs");
	}

	else {
		return Error::RESULT_TAG_UNUSED;
	}

	return Error::NONE;
}

ModelStackWithAutoParam* ModControllableAudio::getParamFromMIDIKnob(MIDIKnob& knob,
                                                                    ModelStackWithThreeMainThings* modelStack) {

	ParamCollectionSummary* summary = modelStack->paramManager->getUnpatchedParamSetSummary();
	ParamCollection* paramCollection = summary->paramCollection;

	int32_t param_id = knob.paramDescriptor.getJustTheParam() - params::UNPATCHED_START;

	ModelStackWithParamId* modelStackWithParamId =
	    modelStack->addParamCollectionAndId(paramCollection, summary, param_id);

	ModelStackWithAutoParam* modelStackWithAutoParam = paramCollection->getAutoParamFromId(modelStackWithParamId);

	return modelStackWithAutoParam;
}

ModelStackWithThreeMainThings* ModControllableAudio::addNoteRowIndexAndStuff(ModelStackWithTimelineCounter* modelStack,
                                                                             int32_t noteRowIndex) {
	NoteRow* noteRow = nullptr;
	int32_t noteRowId = 0;
	ParamManager* paramManager;

	if (noteRowIndex != -1) {
		InstrumentClip* clip = (InstrumentClip*)modelStack->getTimelineCounter();
		if (noteRowIndex >= clip->noteRows.getNumElements()) {
			FREEZE_WITH_ERROR("E406");
			// If resumed, fall back to the Clip-level paramManager rather than reading past the end of noteRows
			return modelStack->addNoteRow(0, nullptr)->addOtherTwoThings(this, &clip->paramManager);
		}
		noteRow = clip->noteRows.getElement(noteRowIndex);
		noteRowId = clip->getNoteRowId(noteRow, noteRowIndex);
		paramManager = &noteRow->paramManager;
	}
	else {
		if (modelStack->timelineCounterIsSet()) {
			paramManager = &modelStack->getTimelineCounter()->paramManager;
		}
		else {
			paramManager = modelStack->song->getBackedUpParamManagerPreferablyWithClip(
			    this,
			    nullptr); // Could be NULL if a NonAudioInstrument - those don't back up any paramManagers (when they
			              // even have them).
		}
	}

	ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
	    modelStack->addNoteRow(noteRowId, noteRow)->addOtherTwoThings(this, paramManager);
	return modelStackWithThreeMainThings;
}

bool ModControllableAudio::offerReceivedCCToLearnedParamsForClip(MIDICable& cable, uint8_t channel, uint8_t ccNumber,
                                                                 uint8_t value,
                                                                 ModelStackWithTimelineCounter* modelStack,
                                                                 int32_t noteRowIndex) {
	bool messageUsed = false;

	// For each MIDI knob...
	for (MIDIKnob& knob : midi_knobs) {

		// If this is the knob...
		if (knob.midiInput.equalsNoteOrCC(&cable, channel, ccNumber)) {

			messageUsed = true;

			// See if this message is evidence that the knob is not "relative"
			if (value >= 16 && value < 112) {
				knob.relative = false;
			}

			int32_t modPos = 0;
			int32_t modLength = 0;
			bool isStepEditing = false;

			if (modelStack->timelineCounterIsSet()) {
				TimelineCounter* timelineCounter = modelStack->getTimelineCounter();

				// Only if this exact TimelineCounter is having automation step-edited, we can set the value for just a
				// region.
				if (view.modLength
				    && timelineCounter == view.activeModControllableModelStack.getTimelineCounterAllowNull()) {
					modPos = view.modPos;
					modLength = view.modLength;
					isStepEditing = true;
				}

				timelineCounter->possiblyCloneForArrangementRecording(modelStack);
			}

			// Ok, that above might have just changed modelStack->timelineCounter. So we're basically starting from
			// scratch now from that.
			ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
			    addNoteRowIndexAndStuff(modelStack, noteRowIndex);

			ModelStackWithAutoParam* modelStackWithParam = getParamFromMIDIKnob(knob, modelStackWithThreeMainThings);

			if (modelStackWithParam && modelStackWithParam->autoParam) {
				int32_t newKnobPos;
				int32_t currentValue;

				// Holding note pads in the clip view locks a local param on those notes instead of step-automating it
				HeldNoteLock held = isStepEditing
				                        ? instrumentClipView.noteLocks.getHeldValue(modelStackWithParam, &currentValue)
				                        : HeldNoteLock::NONE;
				if (held == HeldNoteLock::NO_NOTE) {
					continue; // No held note plays this param's Sound
				}
				bool noteLock = (held == HeldNoteLock::LOCK);

				// get current value
				if (noteLock) {}
				else if (isStepEditing) {
					currentValue = modelStackWithParam->autoParam->getValuePossiblyAtPos(modPos, modelStackWithParam);
				}
				else {
					currentValue = modelStackWithParam->paramCollection->getValueForControl(modelStackWithParam);
				}

				// convert current value to knobPos to compare to cc value being received
				int32_t knobPos =
				    modelStackWithParam->paramCollection->paramValueToKnobPos(currentValue, modelStackWithParam);

				// calculate new knob position based on value received and deluge current value
				newKnobPos =
				    MidiTakeover::calculateKnobPos(cable, knobPos, value, &knob, false, CC_NUMBER_NONE, isStepEditing);

				// is the cc being received for the same value as the current knob pos? If so, do nothing
				if (newKnobPos == knobPos) {
					continue;
				}

				// Convert the New Knob Position to a Parameter Value
				int32_t newValue =
				    modelStackWithParam->paramCollection->knobPosToParamValue(newKnobPos, modelStackWithParam);

				// Set the new Parameter Value for the MIDI Learned Parameter
				if (noteLock) {
					instrumentClipView.noteLocks.setHeldValue(modelStackWithParam, newValue);
				}
				else {
					modelStackWithParam->paramCollection->setValueFromControl(newValue, modelStackWithParam, modPos,
					                                                          modLength);
				}

				// if you're in automation view and editing the same parameter that was just updated
				// by a learned midi knob, then re-render the pads on the automation editor grid
				if (getRootUI() == &automationView && !automationView.onArrangerView) {
					Clip* clip = (Clip*)modelStack->getTimelineCounter();
					// check that the clip that the param is being edited for is the same as the
					// current clip as the current clip is what's actively displayed in automation view
					if (clip == getCurrentClip()) {
						// pass the current clip because you want to check that you're editing the param
						// for the same clip active in automation view
						int32_t id = modelStackWithParam->paramId;
						params::Kind kind = modelStackWithParam->paramCollection->getParamKind();
						automationView.possiblyRefreshAutomationEditorGrid(clip, kind, id);
					}
				}
			}
		}
	}
	return messageUsed;
}

bool ModControllableAudio::offerReceivedCCToLearnedParamsForSong(
    MIDICable& cable, uint8_t channel, uint8_t ccNumber, uint8_t value,
    ModelStackWithThreeMainThings* modelStackWithThreeMainThings) {
	bool messageUsed = false;

	// For each MIDI knob...
	for (MIDIKnob& knob : midi_knobs) {

		// If this is the knob...
		if (knob.midiInput.equalsNoteOrCC(&cable, channel, ccNumber)) {

			messageUsed = true;

			// See if this message is evidence that the knob is not "relative"
			if (value >= 16 && value < 112) {
				knob.relative = false;
			}

			int32_t modPos = 0;
			int32_t modLength = 0;
			bool isStepEditing = false;

			if (modelStackWithThreeMainThings->timelineCounterIsSet()) {
				TimelineCounter* timelineCounter = modelStackWithThreeMainThings->getTimelineCounter();

				// Only if this exact TimelineCounter is having automation step-edited, we can set the value for just a
				// region.
				if (view.modLength
				    && timelineCounter == view.activeModControllableModelStack.getTimelineCounterAllowNull()) {
					modPos = view.modPos;
					modLength = view.modLength;
					isStepEditing = true;
				}
			}

			ModelStackWithAutoParam* modelStackWithParam = getParamFromMIDIKnob(knob, modelStackWithThreeMainThings);

			if (modelStackWithParam && modelStackWithParam->autoParam) {
				int32_t newKnobPos;
				int32_t currentValue;

				// Holding note pads in the clip view locks a local param on those notes instead of step-automating it
				HeldNoteLock held = isStepEditing
				                        ? instrumentClipView.noteLocks.getHeldValue(modelStackWithParam, &currentValue)
				                        : HeldNoteLock::NONE;
				if (held == HeldNoteLock::NO_NOTE) {
					continue; // No held note plays this param's Sound
				}
				bool noteLock = (held == HeldNoteLock::LOCK);

				// get current value
				if (noteLock) {}
				else if (isStepEditing) {
					currentValue = modelStackWithParam->autoParam->getValuePossiblyAtPos(modPos, modelStackWithParam);
				}
				else {
					currentValue = modelStackWithParam->paramCollection->getValueForControl(modelStackWithParam);
				}

				// convert current value to knobPos to compare to cc value being received
				int32_t knobPos =
				    modelStackWithParam->paramCollection->paramValueToKnobPos(currentValue, modelStackWithParam);

				// calculate new knob position based on value received and deluge current value
				newKnobPos =
				    MidiTakeover::calculateKnobPos(cable, knobPos, value, &knob, false, CC_NUMBER_NONE, isStepEditing);

				// is the cc being received for the same value as the current knob pos? If so, do nothing
				if (newKnobPos == knobPos) {
					continue;
				}

				// Convert the New Knob Position to a Parameter Value
				int32_t newValue =
				    modelStackWithParam->paramCollection->knobPosToParamValue(newKnobPos, modelStackWithParam);

				// Set the new Parameter Value for the MIDI Learned Parameter
				if (noteLock) {
					instrumentClipView.noteLocks.setHeldValue(modelStackWithParam, newValue);
				}
				else {
					modelStackWithParam->paramCollection->setValueFromControl(newValue, modelStackWithParam, modPos,
					                                                          modLength);
				}

				// check if you're currently editing the same learned param in automation view or
				// performance view if so, you will need to refresh the automation editor grid or the
				// performance view
				RootUI* rootUI = getRootUI();
				if (rootUI == &automationView || rootUI == &performanceView) {
					int32_t id = modelStackWithParam->paramId;
					params::Kind kind = modelStackWithParam->paramCollection->getParamKind();

					if (rootUI == &automationView) {
						automationView.possiblyRefreshAutomationEditorGrid(nullptr, kind, id);
					}
					else {
						performanceView.possiblyRefreshPerformanceViewDisplay(kind, id, newKnobPos);
					}
				}
			}
		}
	}
	return messageUsed;
}

// Returns true if the message was used by something
bool ModControllableAudio::offerReceivedPitchBendToLearnedParams(MIDICable& cable, uint8_t channel, uint8_t data1,
                                                                 uint8_t data2,
                                                                 ModelStackWithTimelineCounter* modelStack,
                                                                 int32_t noteRowIndex) {

	bool messageUsed = false;

	// For each MIDI knob...
	for (MIDIKnob& knob : midi_knobs) {

		// If this is the knob...
		if (knob.midiInput.equalsNoteOrCC(&cable, channel,
		                                  128)) { // I've got 128 representing pitch bend here... why again?

			messageUsed = true;

			// Only if this exact TimelineCounter is having automation step-edited, we can set the value for just a
			// region.
			int32_t modPos = 0;
			int32_t modLength = 0;

			if (modelStack->timelineCounterIsSet()) {
				TimelineCounter* timelineCounter = modelStack->getTimelineCounter();
				if (view.modLength
				    && timelineCounter == view.activeModControllableModelStack.getTimelineCounterAllowNull()) {
					modPos = view.modPos;
					modLength = view.modLength;
				}

				timelineCounter->possiblyCloneForArrangementRecording(modelStack);
			}

			// Ok, that above might have just changed modelStack->timelineCounter. So we're basically starting from
			// scratch now from that.
			ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
			    addNoteRowIndexAndStuff(modelStack, noteRowIndex);

			ModelStackWithAutoParam* modelStackWithParam = getParamFromMIDIKnob(knob, modelStackWithThreeMainThings);

			if (modelStackWithParam->autoParam) {

				uint32_t value14 = (uint32_t)data1 | ((uint32_t)data2 << 7);

				int32_t newValue = (value14 << 18) - 2147483648;

				// Holding note pads in the clip view locks a local param on those notes instead of step-automating it
				int32_t heldValue;
				HeldNoteLock held = modLength
				                        ? instrumentClipView.noteLocks.getHeldValue(modelStackWithParam, &heldValue)
				                        : HeldNoteLock::NONE;
				if (held == HeldNoteLock::LOCK) {
					instrumentClipView.noteLocks.setHeldValue(modelStackWithParam, newValue);
				}
				else if (held == HeldNoteLock::NONE) {
					modelStackWithParam->paramCollection->setValueFromControl(newValue, modelStackWithParam, modPos,
					                                                          modLength);
				}
				return true;
			}
		}
	}
	return messageUsed;
}

const uint32_t stutterUIModes[] = {UI_MODE_CLIP_PRESSED_IN_SONG_VIEW, UI_MODE_HOLDING_ARRANGEMENT_ROW,
                                   UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION, UI_MODE_AUDITIONING, 0};

void ModControllableAudio::beginStutter(ParamManagerForTimeline* paramManager) {
	if (!isUIModeWithinRange(stutterUIModes)) {
		return;
	}
	if (Error::NONE
	    == stutterer.beginStutter(
	        this, paramManager,
	        stutterConfig.useSongStutter ? currentSong->globalEffectable.stutterConfig : stutterConfig,
	        currentSong->getInputTickMagnitude(), playbackHandler.getTimePerInternalTickInverse())) {
		// Redraw the LEDs. Really only for quantized stutter, but doing it for unquantized won't hurt.
		view.notifyParamAutomationOccurred(paramManager);
		enterUIMode(UI_MODE_STUTTERING);
	}
}

void ModControllableAudio::processStutter(std::span<StereoSample> buffer, ParamManager* paramManager) {
	if (stutterer.isStuttering(this)) {
		stutterer.processStutter(buffer, paramManager, currentSong->getInputTickMagnitude(),
		                         playbackHandler.getTimePerInternalTickInverse());
	}
}

// paramManager is optional - if you don't send it, it won't restore the stutter rate and we won't redraw the LEDs
void ModControllableAudio::endStutter(ParamManagerForTimeline* paramManager) {
	stutterer.endStutter(paramManager);
	if (paramManager) {
		// Redraw the LEDs.
		view.notifyParamAutomationOccurred(paramManager);
	}
	exitUIMode(UI_MODE_STUTTERING);
}

void ModControllableAudio::switchDelayPingPong() {
	delay.pingPong = !delay.pingPong;
}

void ModControllableAudio::switchDelayAnalog() {
	delay.analog = !delay.analog;
}

char const* ModControllableAudio::getDelayTypeDisplayName() {
	switch (delay.analog) {
		using enum deluge::l10n::String;
	case 0:
		return l10n::get(STRING_FOR_DIGITAL_DELAY);
	default:
		return l10n::get(STRING_FOR_ANALOG_DELAY);
	}
}

void ModControllableAudio::switchDelaySyncType() {
	switch (delay.syncType) {
	case SYNC_TYPE_TRIPLET:
		delay.syncType = SYNC_TYPE_DOTTED;
		break;
	case SYNC_TYPE_DOTTED:
		delay.syncType = SYNC_TYPE_EVEN;
		break;

	default: // SYNC_TYPE_EVEN
		delay.syncType = SYNC_TYPE_TRIPLET;
		break;
	}
}

char const* ModControllableAudio::getDelaySyncTypeDisplayName() {
	switch (delay.syncType) {
	case SYNC_TYPE_TRIPLET:
		return "Triplet";
	case SYNC_TYPE_DOTTED:
		return "Dotted";
	default: // SYNC_TYPE_EVEN
		return "Even";
	}
}

void ModControllableAudio::switchDelaySyncLevel() {
	// Note: SYNC_LEVEL_NONE (value 0) can't be selected
	delay.syncLevel = (SyncLevel)((delay.syncLevel) % SyncLevel::SYNC_LEVEL_256TH + 1); // cycle from 1 to 9 (omit 0)
}

void ModControllableAudio::getDelaySyncLevelDisplayName(char* displayName) {
	// Note: SYNC_LEVEL_NONE (value 0) can't be selected
	delay.syncLevel = (SyncLevel)(delay.syncLevel % SyncLevel::SYNC_LEVEL_256TH); // cycle from 1 to 9 (omit 0)
	StringBuf buffer{shortStringBuffer, kShortStringBufferSize};
	currentSong->getNoteLengthName(buffer, (uint32_t)3 << (SYNC_LEVEL_256TH - delay.syncLevel));
	strncpy(displayName, buffer.data(), 29);
}

char const* ModControllableAudio::getFilterTypeDisplayName(FilterType currentFilterType) {
	using enum deluge::l10n::String;
	switch (currentFilterType) {
	case FilterType::LPF:
		return l10n::get(STRING_FOR_LPF);
	case FilterType::HPF:
		return l10n::get(STRING_FOR_HPF);
	case FilterType::EQ:
		return l10n::get(STRING_FOR_EQ);
	default:
		return l10n::get(STRING_FOR_NONE);
	}
}

void ModControllableAudio::switchLPFMode() {
	lpfMode = static_cast<FilterMode>((util::to_underlying(lpfMode) + 1) % kNumLPFModes);
}

// for future use with FM
void ModControllableAudio::switchLPFModeWithOff() {
	lpfMode = static_cast<FilterMode>((util::to_underlying(lpfMode) + 1) % kNumLPFModes);
	switch (lpfMode) {
	case FilterMode::OFF:
		lpfMode = FilterMode::TRANSISTOR_12DB;
		break;
	case lastLpfMode:
		lpfMode = FilterMode::OFF;
		break;
	default:
		lpfMode = static_cast<FilterMode>((util::to_underlying(lpfMode) + 1));
	}
}

char const* ModControllableAudio::getFilterModeDisplayName(FilterType currentFilterType) {
	switch (currentFilterType) {
	case FilterType::LPF:
		return getLPFModeDisplayName();
	case FilterType::HPF:
		return getHPFModeDisplayName();
	default:
		return l10n::get(deluge::l10n::String::STRING_FOR_NONE);
	}
}

char const* ModControllableAudio::getLPFModeDisplayName() {

	using enum deluge::l10n::String;
	switch (lpfMode) {
	case FilterMode::TRANSISTOR_12DB:
		return l10n::get(STRING_FOR_12DB_LADDER);
	case FilterMode::TRANSISTOR_24DB:
		return l10n::get(STRING_FOR_24DB_LADDER);
	case FilterMode::TRANSISTOR_24DB_DRIVE:
		return l10n::get(STRING_FOR_DRIVE);
	case FilterMode::SVF_BAND:
		return l10n::get(STRING_FOR_SVF_BAND);
	case FilterMode::SVF_NOTCH:
		return l10n::get(STRING_FOR_SVF_NOTCH);
	default:
		return l10n::get(STRING_FOR_NONE);
	}
}

void ModControllableAudio::switchHPFMode() {
	// this works fine, the offset to the first hpf doesn't matter with the modulus
	hpfMode = static_cast<FilterMode>((util::to_underlying(hpfMode) + 1) % kNumHPFModes + kFirstHPFMode);
}

// for future use with FM
void ModControllableAudio::switchHPFModeWithOff() {
	switch (hpfMode) {
	case FilterMode::OFF:
		hpfMode = firstHPFMode;
		break;
	default:
		hpfMode = static_cast<FilterMode>((util::to_underlying(hpfMode) + 1));
	}
}

char const* ModControllableAudio::getHPFModeDisplayName() {
	using enum deluge::l10n::String;
	switch (hpfMode) {
	case FilterMode::HPLADDER:
		return l10n::get(STRING_FOR_HPLADDER);
	case FilterMode::SVF_BAND:
		return l10n::get(STRING_FOR_SVF_BAND);
	case FilterMode::SVF_NOTCH:
		return l10n::get(STRING_FOR_SVF_NOTCH);
	default:
		return l10n::get(STRING_FOR_NONE);
	}
}

// This can get called either for hibernation, or because drum now has no active noteRow
void ModControllableAudio::wontBeRenderedForAWhile() {
	delay.discardBuffers();
	endStutter(nullptr);
}

void ModControllableAudio::clearModFXMemory() {
	if (modFXType_ == ModFXType::GRAIN) {
		if (grainFX) { // Null if enableGrain()'s allocation failed
			grainFX->clearGrainFXBuffer();
		}
	}
	else if (modFXType_ != ModFXType::NONE) {
		modfx.resetMemory();
	}
}

int32_t ModControllableAudio::getSamplesUntilFXTailsEnd(ModFXType modFXType) const {
	if (modFXType == ModFXType::NONE && compressor.getThreshold() <= 0) {
		return 0;
	}
	int32_t modFXSamples = 0;
	switch (modFXType) {
	case ModFXType::NONE:
		break;
	case ModFXType::CHORUS:
		[[fallthrough]];
	case ModFXType::CHORUS_STEREO:
		[[fallthrough]];
	case ModFXType::DIMENSION:
		modFXSamples = kModFXTailSamplesWithoutFeedback;
		break;
	case ModFXType::GRAIN:
		modFXSamples = (grainFX != nullptr) ? grainFX->getSamplesToShutdown() : 0;
		break;
	default:
		modFXSamples = kModFXTailSamplesWithFeedback;
	}
	return std::max(modFXSamples, static_cast<int32_t>(compressor.getReleaseMS() * 44));
}

bool ModControllableAudio::setModFXType(ModFXType newType) {
	// For us ModControllableAudios, this is really simple. Memory gets allocated in
	// GlobalEffectable::processFXForGlobalEffectable(). This function is overridden in Sound
	modFXType_ = newType;
	return true;
}

// whichKnob is either which physical mod knob, or which MIDI CC code.
// For mod knobs, supply midiChannel as 255
// Returns false if fail due to insufficient RAM.
bool ModControllableAudio::learnKnob(MIDICable* cable, ParamDescriptor paramDescriptor, uint8_t whichKnob,
                                     uint8_t modKnobMode, uint8_t midiChannel, Song* song) {
	// If a mod knob
	if (midiChannel >= 16) {
		return false;
	}

	// Was there a MIDI knob already set to control this thing?
	auto result = std::ranges::find_if(midi_knobs, [&](const MIDIKnob& knob) -> bool {
		return knob.midiInput.equalsNoteOrCC(cable, midiChannel, whichKnob) && paramDescriptor == knob.paramDescriptor;
	});

	try {
		MIDIKnob& knob = result != midi_knobs.end()
		                     ? *result                    // If it already exists, use that one
		                     : midi_knobs.emplace_back(); // If it doesn't exist, create a new one
		knob.midiInput.noteOrCC = whichKnob;
		knob.midiInput.channelOrZone = midiChannel;
		knob.midiInput.cable = cable;
		knob.paramDescriptor = paramDescriptor;
		knob.relative = (whichKnob != 128); // Guess that it's relative, unless this is a pitch-bend "knob"
		return true;

	} catch (...) {
		return false;
	}
}

// Returns whether anything was found to unlearn
bool ModControllableAudio::unlearnKnobs(ParamDescriptor paramDescriptor, Song* song) {
	// I've deactivated the unlearning of mod knobs, mainly because, if you want to unlearn a MIDI knob, you might not
	// want to also deactivate a mod knob to the same param at the same time
	size_t erased = std::erase_if(midi_knobs, [&](const MIDIKnob& knob) -> bool {
		return knob.paramDescriptor == paramDescriptor; //<
	});

	if (erased > 0) {
		ensureInaccessibleParamPresetValuesWithoutKnobsAreZero(song);
	}

	return erased > 0;
}

void ModControllableAudio::displayFilterSettings(bool on, FilterType currentFilterType) {
	if (display->haveOLED()) {
		if (on) {
			DEF_STACK_STRING_BUF(popupMsg, 40);
			popupMsg.append(getFilterTypeDisplayName(currentFilterType));
			if (currentFilterType != FilterType::EQ) {
				popupMsg.append("\n");
				popupMsg.append(getFilterModeDisplayName(currentFilterType));
			}
			display->popupText(popupMsg.c_str());
		}
		else {
			display->cancelPopup();
		}
	}
	else {
		if (on) {
			display->displayPopup(getFilterTypeDisplayName(currentFilterType));
		}
		else {
			display->displayPopup(getFilterModeDisplayName(currentFilterType));
		}
	}
}

void ModControllableAudio::displayDelaySettings(bool on) {
	if (display->haveOLED()) {
		if (on) {
			DEF_STACK_STRING_BUF(popupMsg, 100);
			if (runtimeFeatureSettings.get(RuntimeFeatureSettingType::AltGoldenKnobDelayParams)
			    == RuntimeFeatureStateToggle::On) {
				popupMsg.append("Type: ");
				popupMsg.append(getDelaySyncTypeDisplayName());

				popupMsg.append("\nSync: ");
				char displayName[30];
				getDelaySyncLevelDisplayName(displayName);
				popupMsg.append(displayName);
			}
			else {
				popupMsg.append("Ping pong: ");
				popupMsg.append(getDelayPingPongStatusDisplayName());
				popupMsg.append("\n");
				popupMsg.append(getDelayTypeDisplayName());
			}

			display->popupText(popupMsg.c_str());
		}
		else {
			display->cancelPopup();
		}
	}
	else {
		if (runtimeFeatureSettings.get(RuntimeFeatureSettingType::AltGoldenKnobDelayParams)
		    == RuntimeFeatureStateToggle::On) {
			if (on) {
				display->displayPopup(getDelaySyncTypeDisplayName());
			}
			else {
				char displayName[30];
				getDelaySyncLevelDisplayName(displayName);
				display->displayPopup(displayName);
			}
		}
		else {
			if (on) {
				display->displayPopup(getDelayPingPongStatusDisplayName());
			}
			else {
				display->displayPopup(getDelayTypeDisplayName());
			}
		}
	}
}

char const* ModControllableAudio::getDelayPingPongStatusDisplayName() {
	using enum deluge::l10n::String;
	switch (delay.pingPong) {
	case 0:
		return l10n::get(STRING_FOR_DISABLED);
	default:
		return l10n::get(STRING_FOR_ENABLED);
	}
}

void ModControllableAudio::displaySidechainAndReverbSettings(bool on) {
	// Sidechain
	if (display->haveOLED()) {
		if (on) {
			DEF_STACK_STRING_BUF(popupMsg, 100);
			// Sidechain
			popupMsg.append("Sidechain: ");
			popupMsg.append(getSidechainDisplayName());

			popupMsg.append("\n");

			// Reverb
			popupMsg.append(view.getReverbPresetDisplayName(view.getCurrentReverbPreset()));

			display->popupText(popupMsg.c_str());
		}
		else {
			display->cancelPopup();
		}
	}
	else {
		if (on) {
			display->displayPopup(getSidechainDisplayName());
		}
		else {
			display->displayPopup(view.getReverbPresetDisplayName(view.getCurrentReverbPreset()));
		}
	}
}

char const* ModControllableAudio::getSidechainDisplayName() {
	int32_t insideWorldTickMagnitude;
	if (currentSong) { // Bit of a hack just referring to currentSong in here...
		insideWorldTickMagnitude =
		    (currentSong->insideWorldTickMagnitude + currentSong->insideWorldTickMagnitudeOffsetFromBPM);
	}
	else {
		insideWorldTickMagnitude = FlashStorage::defaultMagnitude;
	}
	using enum deluge::l10n::String;
	if (sidechain.syncLevel == (SyncLevel)(7 - insideWorldTickMagnitude)) {
		return l10n::get(STRING_FOR_SLOW);
	}
	else {
		return l10n::get(STRING_FOR_FAST);
	}
}

/// displays names of parameters assigned to gold knobs
void ModControllableAudio::displayOtherModKnobSettings(uint8_t whichModButton, bool on) {
	// the code below handles displaying parameter names on OLED and 7SEG

	/* logic for OLED:
	- it will display parameter names when you are holding down the mod button
	- it will display the parameter name assigned to the top and bottom gold knob
	- e.g. Volume
	       Pan
	*/

	/* logic for 7SEG:
	- while holding down mod button: display parameter assigned to top gold knob
	- after mod button is released: display parameter assigned to bottom gold knob
	*/

	DEF_STACK_STRING_BUF(popupMsg, 100);
	// if we have an OLED display
	// or a 7SEG display and mod button is pressed
	// then we will display the top gold knob parameter
	if (display->haveOLED() || on) {
		char parameterName[30];
		view.getParameterNameFromModEncoder(1, parameterName);
		popupMsg.append(parameterName);
	}
	// in the song context,
	// the bottom knob for modButton 6 (stutter) doesn't have a parameter
	if (!((whichModButton == 6) && (!view.isClipContext()))) {
		// if we have an OLED display, we want to add a new line so we can
		// display the bottom gold knob param below the top gold knob param
		if (display->haveOLED()) {
			popupMsg.append("\n");
		}
		// if we have an OLED display
		// or a 7SEG display and mod button is released
		// then we will display the bottom gold knob parameter
		// on OLED bottom gold knob param is rendered below the top gold knob param
		if (display->haveOLED() || !on) {

			char parameterName[30];
			view.getParameterNameFromModEncoder(0, parameterName);
			popupMsg.append(parameterName);
		}
	}
	// if we have OLED, a pop up is shown while we are holding down mod button
	// pop-up is removed after we release the mod button
	if (display->haveOLED()) {
		if (on) {
			display->popupText(popupMsg.c_str());
		}
		else {
			display->cancelPopup();
		}
	}
	// if we have 7SEG, we display a temporary popup whenever mod button is pressed
	// and when it is released
	else {
		display->displayPopup(popupMsg.c_str());
	}
}
bool ModControllableAudio::enableGrain() {

	if (grainFX == nullptr) {
		void* grainMemory = GeneralMemoryAllocator::get().allocMaxSpeed(sizeof(GranularProcessor));
		if (grainMemory) {
			grainFX = new (grainMemory) GranularProcessor;
			return true;
		}
	}
	else {
		grainFX->clearGrainFXBuffer();
		return false;
	}
	return false;
}
void ModControllableAudio::disableGrain() {
	// grainFX is lazily allocated (null until GRAIN mod-FX is first used), but this is called whenever
	// mod-FX is *not* grain — so null is the common case. Guard it like every other grainFX access.
	if (grainFX) {
		grainFX->startSkippingRendering();
	}
}

PLACE_SDRAM_TEXT int32_t* ModControllableAudio::getPresetValueStorage(params::Kind kind, int32_t id) {
	PresetValues* presets = ensurePresets();
	if (presets == nullptr) {
		return nullptr;
	}
	if (kind == params::Kind::PATCHED && id >= 0 && id < static_cast<int32_t>(presets->patched.size())) {
		return &presets->patched[id];
	}
	if ((kind == params::Kind::UNPATCHED_SOUND || kind == params::Kind::UNPATCHED_GLOBAL) && id >= 0
	    && id < static_cast<int32_t>(presets->unpatched.size())) {
		return &presets->unpatched[id];
	}
	if (kind == params::Kind::PATCH_CABLE) {
		for (int32_t c = 0; c < presets->patchCables.count; ++c) {
			if (presets->patchCables.entries[c].id == static_cast<uint32_t>(id)) {
				return &presets->patchCables.entries[c].value;
			}
		}
		if (presets->patchCables.count == kMaxNumPatchCables) {
			return nullptr;
		}
		auto& entry = presets->patchCables.entries[presets->patchCables.count++];
		entry = {.id = static_cast<uint32_t>(id), .value = 0};
		return &entry.value;
	}
	return nullptr;
}

PLACE_SDRAM_TEXT void ModControllableAudio::notePresetPatchCablePolarity(uint32_t id, Polarity polarity) {
	if (presets_ != nullptr) {
		presets_->patchCables.notePolarity(id, polarity, true);
	}
}

PLACE_SDRAM_TEXT int32_t* ModControllableAudio::reuseZeroPresetPatchCable(Song* song, uint32_t id) {
	// This is only needed when the stable slot table fills. Include undo-backed
	// clips and detached kit rows: their scalar pointers must not follow a reused ID.
	// Only bindings to the reused slot detach; other zero-baseline routes keep following the preset.
	if (presets_ == nullptr) {
		return nullptr;
	}
	const int32_t* slot = presets_->patchCables.zeroEntry();
	if (slot == nullptr) {
		return nullptr;
	}
	auto detach = [&](ParamManager& manager) {
		for (auto* summary = manager.summaries; summary->paramCollection != nullptr; ++summary) {
			if (summary->paramCollection->getParamKind() == params::Kind::PATCH_CABLE) {
				static_cast<PatchCableSet*>(summary->paramCollection)->detachPresetSlot(slot);
			}
		}
	};
	for (Clip* clip : AllClips::everywhere(song)) {
		detach(clip->paramManager);
		if (clip->type == ClipType::INSTRUMENT) {
			auto* instrument_clip = static_cast<InstrumentClip*>(clip);
			for (int32_t r = 0; r < instrument_clip->noteRows.getNumElements(); ++r) {
				detach(instrument_clip->noteRows.getElement(r)->paramManager);
			}
		}
	}
	for (int32_t i = 0; i < song->backedUpParamManagers.getNumElements(); ++i) {
		auto* backup = static_cast<BackedUpParamManager*>(song->backedUpParamManagers.getElementAddress(i));
		detach(backup->paramManager);
	}
	return presets_->patchCables.reuseZeroEntry(id);
}
