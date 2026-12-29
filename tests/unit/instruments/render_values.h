// The values the firmware's sound engine renders a parameter at, or its MIDI output sends, read as they read them:
// what the instrument value tests check, rather than the value an edit stores.
#pragma once
#include "instruments.h"
#include "model/clip/clip.h"
#include "model/fx/stutterer.h"
#include "model/global_effectable/global_effectable_for_clip.h"
#include "model/model_stack.h"
#include "model/voice/voice.h"
#include "modulation/arpeggiator.h"
#include "modulation/params/param.h"
#include "modulation/params/param_descriptor.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "playback/playback_handler.h"
#include "processing/sound/sound.h"
#include <optional>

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

// What owns an unpatched parameter, which decides how rendering converts it. The firmware is built without RTTI, so
// the tests say which it is.
enum class Owner { SOUND, KIT, AUDIO_OUTPUT, SONG };

namespace detail {
// GlobalEffectableForClip::RenderAdjustments, which converts a kit's or an audio output's volume and pitch as its
// render reads them. It's the clip's own, protected, and a test reaches it through a class of its own.
struct ClipRender : GlobalEffectableForClip {
	using GlobalEffectableForClip::RenderAdjustments;
};

// An arp parameter as the arpeggiator reads it (ArpParams::of()), for each it reads there.
inline std::optional<int64_t> arp(ParamManager& params, int32_t p) {
	namespace params_ = deluge::modulation::params;
	ArpParams const values = ArpParams::of(params);
	switch (p) {
	case params_::SEQUENCER_ARP_RHYTHM:
		return values.rhythm();
	case params_::SEQUENCER_ARP_SEQUENCE_LENGTH:
		return values.sequenceLength();
	case params_::SEQUENCER_ARP_CHORD_POLYPHONY:
		return values.chordPolyphony();
	case params_::SEQUENCER_ARP_RATCHET_AMOUNT:
		return values.ratchetAmount();
	case params_::SEQUENCER_NOTE_PROBABILITY:
		return values.noteProbability();
	case params_::SEQUENCER_ARP_BASS_PROBABILITY:
		return values.bassProbability();
	case params_::SEQUENCER_ARP_SWAP_PROBABILITY:
		return values.swapProbability();
	case params_::SEQUENCER_ARP_GLIDE_PROBABILITY:
		return values.glideProbability();
	case params_::SEQUENCER_REVERSE_PROBABILITY:
		return values.reverseProbability();
	case params_::SEQUENCER_ARP_CHORD_PROBABILITY:
		return values.chordProbability();
	case params_::SEQUENCER_ARP_RATCHET_PROBABILITY:
		return values.ratchetProbability();
	case params_::SEQUENCER_SPREAD_VELOCITY:
		return values.spreadVelocity();
	case params_::SEQUENCER_ARP_SPREAD_GATE:
		return values.spreadGate();
	case params_::SEQUENCER_ARP_SPREAD_OCTAVE:
		return values.spreadOctave();
	default:
		return std::nullopt;
	}
}

// An unpatched filter parameter of a kit, an audio output or the song, as its filters are configured with it
// (GlobalEffectable::setupFilterSetConfig()), for each of the filters' frequencies, resonances and morphs.
inline std::optional<int64_t> filter(GlobalEffectable& effectable, ParamManager& params, int32_t p) {
	namespace params_ = deluge::modulation::params;
	auto field = [p]() -> q31_t dsp::filter::FilterSet::ConfigArgs::* {
		switch (p) {
		case params_::UNPATCHED_LPF_FREQ:
			return &dsp::filter::FilterSet::ConfigArgs::lpfFrequency;
		case params_::UNPATCHED_LPF_RES:
			return &dsp::filter::FilterSet::ConfigArgs::lpfResonance;
		case params_::UNPATCHED_LPF_MORPH:
			return &dsp::filter::FilterSet::ConfigArgs::lpfMorph;
		case params_::UNPATCHED_HPF_FREQ:
			return &dsp::filter::FilterSet::ConfigArgs::hpfFrequency;
		case params_::UNPATCHED_HPF_RES:
			return &dsp::filter::FilterSet::ConfigArgs::hpfResonance;
		case params_::UNPATCHED_HPF_MORPH:
			return &dsp::filter::FilterSet::ConfigArgs::hpfMorph;
		default:
			return nullptr;
		}
	}();
	if (field == nullptr) {
		return std::nullopt;
	}
	// The volume the filters' gain adjusts, which the values configured don't depend on.
	int32_t volume = 134217728;
	effectable.setupFilterSetConfig(&volume, &params);
	return effectable.filterSet.lastConfig().*field;
}
} // namespace detail

// An unpatched parameter, as the sound engine reads it. Where rendering converts one through a function of its own,
// it's read through that function:
// - a kit's or an audio output's volume and pitch, as its render does (GlobalEffectableForClip::RenderAdjustments);
// - the delay's amount and rate of a kit, an audio output or the song, as its delay's working state has them
//   (GlobalEffectable::createDelayWorkingState()). With no sound coming in, that's each converted, before the delay's
//   memory is allocated or its rate synced to the tempo;
// - the filters' frequencies, resonances and morphs of a kit, an audio output or the song, as its filters are
//   configured with them (GlobalEffectable::setupFilterSetConfig(), then FilterSet::lastConfig());
// - anything's stutter rate, as a stutter plays at it (Stutterer::getStutterRate()), at the song's tempo.
// The rest are converted inline in rendering, where a test can't reach, and are read as rendering reads them: the
// clip's value layered on its baseline (ParamManager::getUnpatchedValueForRender()).
inline int64_t unpatched(Owner owner, ModControllable& controls, ParamManager& params, int32_t p) {
	namespace params_ = deluge::modulation::params;
	if (owner == Owner::KIT || owner == Owner::AUDIO_OUTPUT) {
		detail::ClipRender::RenderAdjustments adjustments(static_cast<GlobalEffectableForClip&>(controls), params, 0,
		                                                  false);
		if (p == params_::UNPATCHED_VOLUME) {
			return adjustments.volume();
		}
		if (p == params_::UNPATCHED_PITCH_ADJUST) {
			return adjustments.pitch();
		}
	}
	if (owner != Owner::SOUND && (p == params_::UNPATCHED_DELAY_AMOUNT || p == params_::UNPATCHED_DELAY_RATE)) {
		const Delay::State state =
		    static_cast<GlobalEffectable&>(controls).createDelayWorkingState(params, false, false);
		return p == params_::UNPATCHED_DELAY_AMOUNT ? state.delayFeedbackAmount : state.userDelayRate;
	}
	if (owner != Owner::SOUND) {
		if (std::optional<int64_t> value = detail::filter(static_cast<GlobalEffectable&>(controls), params, p)) {
			return *value;
		}
	}
	if (p == params_::UNPATCHED_STUTTER_RATE) {
		// The tempo's magnitude and tick time, as ModControllableAudio::beginStutter() gives them.
		return stutterer.getStutterRate(&params, currentSong->getInputTickMagnitude(),
		                                playbackHandler.getTimePerInternalTickInverse());
	}
	return params.getUnpatchedValueForRender(p);
}

// A sequencer parameter of a sound or a kit: an arp parameter the arpeggiator converts, as it reads it, and the rest
// as rendering reads them, the clip's value layered on its baseline (ParamManager::sequencerRenderValues()).
inline int64_t sequencer(ParamManager& params, int32_t p) {
	if (std::optional<int64_t> value = detail::arp(params, p)) {
		return *value;
	}
	return params.sequencerRenderValues().get(p);
}

// Which owns the unpatched parameter a model stack names: a sound's set is its own kind, the song's mod controls are
// its global effectable, and otherwise the clip's output is a kit or an audio output.
inline Owner ownerOf(ModelStackWithAutoParam const* stack) {
	if (stack->paramCollection->getParamKind() == deluge::modulation::params::Kind::UNPATCHED_SOUND) {
		return Owner::SOUND;
	}
	if (stack->modControllable == &currentSong->globalEffectable) {
		return Owner::SONG;
	}
	auto* clip = static_cast<Clip*>(stack->getTimelineCounter());
	return clip->output->type == OutputType::KIT ? Owner::KIT : Owner::AUDIO_OUTPUT;
}

// The parameter a model stack names, as the sound engine renders it, or, for a MIDI clip's CC, as its output sends it
// (MIDIParamCollection::sendMIDI()). A route's knob shows in the parameter it reaches.
inline int64_t of(ModelStackWithAutoParam const* stack) {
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
		return unpatched(ownerOf(stack), *stack->modControllable, *stack->paramManager, stack->paramId);
	case params::Kind::SEQUENCER:
		return sequencer(*stack->paramManager, stack->paramId);
	default:
		return stack->autoParam->getCurrentValue();
	}
}
} // namespace render_values
