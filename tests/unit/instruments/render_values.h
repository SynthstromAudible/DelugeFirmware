// The values the firmware's sound engine renders a parameter at, or its MIDI output sends, read as they read them:
// what the instrument value tests check, rather than the value an edit stores.
#pragma once
#include "instruments.h"
#include "model/model_stack.h"
#include "model/voice/voice.h"
#include "modulation/params/param.h"
#include "modulation/params/param_descriptor.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "processing/sound/sound.h"

namespace render_values {
// Every patch source's value while a value is read, so a route's strength shows in what it reaches.
constexpr int32_t kSourceValue = 0x20000000;

// A patched parameter, as the sound engine renders it: the sound's patcher for a parameter of the whole sound, and a
// voice's, as a note starts (Voice::noteOn()), for one of each voice. Each combines the clip's value with the routes
// to it, at kSourceValue.
inline int32_t patched(Sound& sound, ParamManager& params, int32_t p) {
	sound.globalSourceValues.fill(kSourceValue);
	if (p >= deluge::modulation::params::FIRST_GLOBAL) {
		sound.patcher.performInitialPatching(sound, params);
		return sound.paramFinalValues[p - deluge::modulation::params::FIRST_GLOBAL];
	}
	auto* voice = create<Voice>(sound);
	voice->sourceValues.fill(kSourceValue);
	voice->patcher.performInitialPatching(sound, params);
	const int32_t value = voice->paramFinalValues[p];
	voice->~Voice();
	delugeDealloc(voice);
	return value;
}

// An unpatched parameter, as the sound engine reads it.
inline int32_t unpatched(ParamManager& params, int32_t p) {
	return params.getUnpatchedParamSet()->getValue(p);
}

// The parameter a model stack names, as the sound engine renders it, or, for a MIDI clip's CC, as its output sends it
// (MIDIParamCollection::sendMIDI()). A route's knob shows in the parameter it reaches.
inline int32_t of(ModelStackWithAutoParam const* stack) {
	namespace params = deluge::modulation::params;
	switch (stack->paramCollection->getParamKind()) {
	case params::Kind::PATCHED:
		return patched(*static_cast<Sound*>(stack->modControllable), *stack->paramManager, stack->paramId);
	case params::Kind::PATCH_CABLE: {
		ParamDescriptor route;
		route.data = stack->paramId;
		return patched(*static_cast<Sound*>(stack->modControllable), *stack->paramManager, route.getJustTheParam());
	}
	case params::Kind::UNPATCHED_SOUND:
	case params::Kind::UNPATCHED_GLOBAL:
		return unpatched(*stack->paramManager, stack->paramId);
	default:
		return stack->autoParam->getCurrentValue();
	}
}
} // namespace render_values
