// What a new synth of each type in the Shift + Synth list starts with (Sound::setupAsNewSynthType()). Not the DX7,
// whose engine isn't built for the tests.

#include "CppUTest/TestHarness.h"
#include "instruments.h"
#include "modulation/patch/patch_cable_set.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include <array>
#include <utility>

namespace params = deluge::modulation::params;
using deluge::modulation::EnvelopeMode;

namespace {
bool hasCable(ParamManagerForTimeline& manager, PatchSource source, int32_t p) {
	ParamDescriptor destination;
	destination.setToHaveParamOnly(p);
	return manager.getPatchCableSet()->getPatchCableIndex(source, destination) != 255;
}

template <typename SoundType>
void check(Song* song, SynthMode mode, int32_t volume, EnvelopeMode envelope) {
	SoundType sound;
	ParamManagerForTimeline manager;
	CHECK(manager.setupWithPatching() == Error::NONE);
	Sound::initParams(&manager);
	sound.setupAsNewSynthType({.mode = mode}, song, &manager);

	CHECK(sound.synthMode == mode);
	CHECK(sound.envelopeConfig[0].mode == envelope);
	CHECK_EQUAL(getParamFromUserValue(params::GLOBAL_VOLUME_POST_FX, volume),
	            manager.getPatchedValueForRender(params::GLOBAL_VOLUME_POST_FX));
	PatchCable const& velocity = manager.getPatchCableSet()->patchCables[0];
	CHECK(velocity.from == PatchSource::VELOCITY);
	CHECK(velocity.polarity == Polarity::UNIPOLAR);
	CHECK_EQUAL(getParamFromUserValue(params::PATCH_CABLE, 25), velocity.param.getCurrentValue());
	CHECK(hasCable(manager, PatchSource::AFTERTOUCH, params::LOCAL_VOLUME));
	const bool modulators = mode != SynthMode::SUBTRACTIVE;
	CHECK_EQUAL(modulators, hasCable(manager, PatchSource::Y, params::LOCAL_MODULATOR_0_VOLUME));
	CHECK_EQUAL(!modulators, hasCable(manager, PatchSource::Y, params::LOCAL_LPF_FREQ));
	// The physical mode's velocity cables, and its resonators at full level
	const bool physical = mode == SynthMode::PHYSICAL;
	for (int32_t p :
	     {params::LOCAL_OSC_A_PHASE_WIDTH, params::LOCAL_OSC_B_PHASE_WIDTH, params::LOCAL_OSC_A_WAVE_INDEX}) {
		CHECK_EQUAL(physical, hasCable(manager, PatchSource::VELOCITY, p));
	}
	CHECK_EQUAL(physical ? std::numeric_limits<int32_t>::max() : std::numeric_limits<int32_t>::min(),
	            manager.getPatchedValueForRender(params::LOCAL_MODULATOR_0_VOLUME));
}
} // namespace

TEST_GROUP(NewSynthTypeTests){};

TEST(NewSynthTypeTests, EachTypeGetsItsModeCablesAndTemplate) {
	Instruments world;
	for (const auto [mode, volume] : {std::pair{SynthMode::SUBTRACTIVE, 32}, std::pair{SynthMode::FM, 19},
	                                  std::pair{SynthMode::VIRTUAL_ANALOG, 26}, std::pair{SynthMode::PHYSICAL, 35}}) {
		check<SoundInstrument>(world.song, mode, volume, EnvelopeMode::ADSR);
		check<SoundDrum>(world.song, mode, volume, EnvelopeMode::AHD); // the Drum template
	}
}
