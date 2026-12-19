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

#include "processing/sound/sound_template.h"
#include "definitions.h"
#include "model/model_stack.h"
#include "model/output.h"
#include "model/output_parameter_visitors.h"
#include "modulation/params/param.h"
#include "modulation/params/param_manager.h"
#include "modulation/patch/patch_cable_set.h"
#include "processing/sound/synth_mode_traits.h"
#include <algorithm>
#include <span>

namespace params = deluge::modulation::params;

namespace deluge {

std::array<CableDefault, 2> defaultExpressionCables(SynthMode synthMode) {
	CableDefault y{.source = PatchSource::Y, .param = params::LOCAL_LPF_FREQ, .userAmount = 20};
	if (synth_mode::hasModulators(synthMode)) {
		y = {.source = PatchSource::Y, .param = params::LOCAL_MODULATOR_0_VOLUME, .userAmount = 15};
	}
	else if (synth_mode::usesSidOscillators(synthMode)) {
		y = {.source = PatchSource::Y, .param = params::LOCAL_OSC_A_PHASE_WIDTH, .userAmount = 15};
	}
	return {{{.source = PatchSource::AFTERTOUCH, .param = params::LOCAL_VOLUME, .userAmount = 33}, y}};
}

std::span<const SoundTemplate> templatesFor(SynthMode synthMode) {
	using enum SoundTemplate;
	// Sample and DX7 set up the subtractive mode's oscillators, so only it offers them. The SID mode's own replace ADSR
	// (Chip) and Drum
	static constexpr std::array kSubtractive{ADSR, DRUM, MPE, SAMPLE, DX7};
	static constexpr std::array kOther{ADSR, DRUM, MPE};
	static constexpr std::array kSid{SID_CHIP, SID_ARP, SID_BASS, SID_LEAD, SID_PWM, SID_SYNC, SID_RING, SID_DRUM, MPE};
	switch (synthMode) {
	case SynthMode::SUBTRACTIVE:
		return kSubtractive;
	case SynthMode::FM:
	case SynthMode::RINGMOD:
	case SynthMode::VIRTUAL_ANALOG:
		return kOther;
	case SynthMode::SID:
		return kSid;
	}
	return kOther;
}

std::span<const SidTemplateRoute> sidTemplateRoutes(SoundTemplate soundTemplate) {
	using enum SoundTemplate;
	// Strengths as the route menu shows them, in hundredths (its 50.00 is 5000)
	static constexpr std::array kLead{
	    SidTemplateRoute{PatchSource::LFO_GLOBAL_1, params::LOCAL_PITCH_ADJUST, 550, Polarity::BIPOLAR}};
	static constexpr std::array kPwm{
	    SidTemplateRoute{PatchSource::LFO_GLOBAL_1, params::LOCAL_OSC_A_PHASE_WIDTH, 600, Polarity::BIPOLAR}};
	static constexpr std::array kSync{
	    SidTemplateRoute{PatchSource::ENVELOPE_1, params::LOCAL_OSC_B_PITCH_ADJUST, 3200, Polarity::UNIPOLAR}};
	static constexpr std::array kDrum{
	    SidTemplateRoute{PatchSource::ENVELOPE_1, params::LOCAL_OSC_B_PITCH_ADJUST, 2500, Polarity::UNIPOLAR}};
	switch (soundTemplate) {
	case SID_LEAD:
		return kLead;
	case SID_PWM:
		return kPwm;
	case SID_SYNC:
		return kSync;
	case SID_DRUM:
		return kDrum;
	default:
		return {};
	}
}

PLACE_SDRAM_TEXT bool mpeTemplateDropsCable(const PatchCable& cable, PatchCableSet& cables) {
	auto doubles_up = [&](PatchSource s, int32_t p) {
		ParamDescriptor envelope_destination;
		envelope_destination.setToHaveParamOnly(p);
		return (s == PatchSource::AFTERTOUCH && p == params::LOCAL_VOLUME)
		       || (s == PatchSource::Y
		           && cables.getPatchCableIndex(PatchSource::ENVELOPE_1, envelope_destination) != 255);
	};
	const ParamDescriptor& to = cable.destinationParamDescriptor;
	if (to.isJustAParam()) {
		return doubles_up(cable.from, to.getJustTheParam());
	}
	return to.hasJustOneSource() && doubles_up(to.getTopLevelSource(), to.getJustTheParam());
}

PLACE_SDRAM_TEXT Error soundTemplateFits(SoundTemplate soundTemplate, SynthMode synthMode,
                                         ModelStackWithThreeMainThings const* modelStack,
                                         PatchingReservation& reservation) {
	// The DX7 and sample templates delete the edited clip's cables first, and leave the sound subtractive. The SID
	// mode's delete them too, and leave it in the SID mode.
	bool empties =
	    soundTemplate == SoundTemplate::DX7 || soundTemplate == SoundTemplate::SAMPLE || isSidTemplate(soundTemplate);
	SynthMode modeAfter = synthMode;
	if (soundTemplate == SoundTemplate::DX7 || soundTemplate == SoundTemplate::SAMPLE) {
		modeAfter = SynthMode::SUBTRACTIVE;
	}
	else if (isSidTemplate(soundTemplate)) {
		modeAfter = SynthMode::SID;
	}
	PatchCableSet* cables = modelStack->paramManager->getPatchCableSet();
	std::array<int32_t, 4> ids{};
	size_t count = 0;
	auto add = [&](PatchSource s, int32_t p) {
		ParamDescriptor destination;
		destination.setToHaveParamOnly(p);
		if (empties || cables->getPatchCableIndex(s, destination) == 255) {
			ParamDescriptor route;
			route.setToHaveParamAndSource(p, s);
			ids.at(count++) = static_cast<int32_t>(route.data);
		}
	};
	bool drops = false;
	switch (soundTemplate) {
	case SoundTemplate::ADSR:
	case SoundTemplate::DRUM:
	case SoundTemplate::DX7:
		for (auto [source, p, userAmount] : defaultExpressionCables(modeAfter)) {
			add(source, p);
		}
		break;
	case SoundTemplate::SID_CHIP:
	case SoundTemplate::SID_ARP:
	case SoundTemplate::SID_BASS:
	case SoundTemplate::SID_LEAD:
	case SoundTemplate::SID_PWM:
	case SoundTemplate::SID_SYNC:
	case SoundTemplate::SID_RING:
	case SoundTemplate::SID_DRUM:
		// The cables a new synth has, and the template's own
		add(PatchSource::VELOCITY, params::LOCAL_VOLUME);
		for (auto [source, p, userAmount] : defaultExpressionCables(modeAfter)) {
			add(source, p);
		}
		for (const SidTemplateRoute& route : sidTemplateRoutes(soundTemplate)) {
			add(route.source, route.param);
		}
		break;
	case SoundTemplate::SAMPLE:
		add(PatchSource::VELOCITY, params::LOCAL_VOLUME);
		break;
	case SoundTemplate::MPE:
		drops = std::any_of(cables->patchCables, cables->patchCables + cables->numPatchCables,
		                    [&](const PatchCable& cable) { return mpeTemplateDropsCable(cable, *cables); });
		break;
	}
	// The edited clip needs a cable slot for each route it lacks, with Track Link or without.
	int32_t used = empties ? 0 : cables->numPatchCables;
	if (used + static_cast<int32_t>(count) > kMaxNumPatchCables) {
		return Error::TOO_MANY_PATCH_CABLES;
	}
	// Changing the edited clip's cables rebuilds its patching. A template which changes none, e.g. MPE on a sound
	// without the cables it drops, only sets values, so needs no memory for that.
	if ((empties || count != 0 || drops) && !reservation.add(cables)) {
		return Error::INSUFFICIENT_RAM;
	}
	// The DX7, sample and SID templates change the sound's oscillators and filters, which every clip sharing it
	// rebuilds its patching for (setupPatchingForAllParamManagers()), with Track Link or without: each clip's is
	// reserved, so the rebuild can't clear one clip's patching for memory after the template has changed the sound.
	TimelineCounter* timeline = modelStack->getTimelineCounterAllowNull();
	if (empties && timeline != nullptr && timeline != modelStack->song) {
		Error error =
		    visitOutputParameters(static_cast<Clip*>(timeline)->output, modelStack->song, modelStack->modControllable,
		                          params::Kind::PATCH_CABLE, 0, [&](ModelStackWithParamId* stack, Clip* /*clip*/) {
			                          return reservation.add(static_cast<PatchCableSet*>(stack->paramCollection))
			                                     ? Error::NONE
			                                     : Error::INSUFFICIENT_RAM;
		                          });
		if (error != Error::NONE) {
			return error;
		}
	}
	return Output::linkedRoutesFit(modelStack, std::span(ids).first(count), empties ? cables : nullptr, reservation);
}

} // namespace deluge
