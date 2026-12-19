// The Template menu's lists for each synth mode, the SID mode's templates, and switching a sound to the SID mode.
#include "CppUTest/TestHarness.h"
#include "firmware_host.h"
#include "gui/menu_item/synth_mode.h"
#include "instruments.h"
#include "modulation/arpeggiator.h"
#include "modulation/lfo.h"
#include "processing/sound/sound_template.h"
#include <algorithm>
#include <limits>
#include <optional>
#include <vector>

namespace {

using deluge::SoundTemplate;
using SidWave = deluge::dsp::fixed::sid::Wave;

constexpr std::array kSidTemplates{SoundTemplate::SID_CHIP, SoundTemplate::SID_ARP, SoundTemplate::SID_BASS,
                                   SoundTemplate::SID_LEAD, SoundTemplate::SID_PWM, SoundTemplate::SID_SYNC,
                                   SoundTemplate::SID_RING, SoundTemplate::SID_DRUM};

ModelStackWithThreeMainThings* synthStack(std::array<char, MODEL_STACK_MAX_SIZE>& memory, Instruments& world) {
	return setupModelStackWithThreeMainThingsButNoNoteRow(memory.data(), world.song, world.synth, world.synth_clip,
	                                                      &world.synth_clip->paramManager);
}

int32_t patched(Instruments& world, int32_t p) {
	return world.synth_clip->paramManager.getPatchedParamSet()->getClipValue(p);
}

int32_t unpatched(Instruments& world, int32_t p) {
	return world.synth_clip->paramManager.getUnpatchedParamSet()->getClipValue(p);
}

PatchCableSet& cables(Instruments& world) {
	return *world.synth_clip->paramManager.getPatchCableSet();
}

// The index of the synth's cable from source to p, or nothing.
std::optional<uint8_t> cableTo(Instruments& world, PatchSource source, int32_t p) {
	ParamDescriptor destination;
	destination.setToHaveParamOnly(p);
	uint8_t c = cables(world).getPatchCableIndex(source, destination);
	return c == 255 ? std::nullopt : std::optional<uint8_t>{c};
}

bool apply(Instruments& world, SoundTemplate t) {
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	return world.synth->applyTemplate(t, synthStack(memory, world));
}

} // namespace

TEST_GROUP(SidTemplateTests){};

// Each mode lists the templates made for it: subtractive keeps the sample and DX7 setups, which switch to it; the
// other modes share ADSR, Drum and MPE; the SID mode has its own, starting with its default, Chip, and keeps MPE.
TEST(SidTemplateTests, EachSynthModeListsItsOwnTemplates) {
	using enum SoundTemplate;
	auto list = [](SynthMode mode) {
		auto span = deluge::templatesFor(mode);
		return std::vector<SoundTemplate>(span.begin(), span.end());
	};
	CHECK((list(SynthMode::SUBTRACTIVE) == std::vector{ADSR, DRUM, MPE, SAMPLE, DX7}));
	for (SynthMode mode : {SynthMode::FM, SynthMode::RINGMOD, SynthMode::VIRTUAL_ANALOG}) {
		CHECK((list(mode) == std::vector{ADSR, DRUM, MPE}));
	}
	CHECK((list(SynthMode::SID)
	       == std::vector{SID_CHIP, SID_ARP, SID_BASS, SID_LEAD, SID_PWM, SID_SYNC, SID_RING, SID_DRUM, MPE}));
}

// Chip, the SID mode's default, is a classic chip sound: osc 1's 25% pulse alone, held at full while the note is (an
// organ's envelope), with a new synth's velocity and expression cables. Through the SID's filter, all the way open,
// and the HP ladder all the way down: next to no filtering, but both there for their knobs to bring in.
TEST(SidTemplateTests, ChipIsAPlainPulseThroughOpenFilters) {
	Instruments world;
	world.synth->lpfMode = FilterMode::TRANSISTOR_24DB;
	world.synth->sources[1].transpose = 12;
	CHECK_TRUE(apply(world, SoundTemplate::SID_CHIP));

	Sound& sound = *world.synth;
	CHECK(sound.synthMode == SynthMode::SID);
	CHECK(sound.sidWaves[0] == SidWave::PULSE);
	CHECK(sound.lpfMode == FilterMode::SID_6581);
	CHECK(sound.hpfMode == FilterMode::HPLADDER);
	CHECK_EQUAL(getParamFromUserValue(params::LOCAL_LPF_FREQ, 50), patched(world, params::LOCAL_LPF_FREQ));
	CHECK_EQUAL(std::numeric_limits<int32_t>::min(), patched(world, params::LOCAL_LPF_RESONANCE));
	CHECK_EQUAL(std::numeric_limits<int32_t>::min(), patched(world, params::LOCAL_LPF_MORPH));
	CHECK_EQUAL(std::numeric_limits<int32_t>::min(), patched(world, params::LOCAL_HPF_FREQ));
	CHECK_FALSE(sound.oscillatorSync);
	CHECK_FALSE(sound.sidRing[0]);
	CHECK_EQUAL(0, sound.sources[1].transpose);
	CHECK(sound.polyphonic == PolyphonyMode::POLY);
	CHECK(sound.envelopeConfig[0].mode == deluge::modulation::EnvelopeMode::ADSR);
	CHECK_EQUAL(std::numeric_limits<int32_t>::max(), patched(world, params::LOCAL_OSC_A_VOLUME));
	CHECK_EQUAL(std::numeric_limits<int32_t>::min(), patched(world, params::LOCAL_OSC_B_VOLUME));
	CHECK_EQUAL(getParamFromUserValue(params::LOCAL_OSC_A_PHASE_WIDTH, 25),
	            patched(world, params::LOCAL_OSC_A_PHASE_WIDTH));
	CHECK_EQUAL(getParamFromUserValue(params::LOCAL_ENV_0_SUSTAIN, 50), patched(world, params::LOCAL_ENV_0_SUSTAIN));
	CHECK(world.synth->getArpSettings(world.synth_clip)->preset == ArpPreset::OFF);

	CHECK(cableTo(world, PatchSource::VELOCITY, params::LOCAL_VOLUME).has_value());
	for (auto [source, p, user_amount] : deluge::defaultExpressionCables(SynthMode::SID)) {
		CHECK(cableTo(world, source, p).has_value());
	}
	// Y bends the pulse width, there being no filter for it to open
	CHECK(cableTo(world, PatchSource::Y, params::LOCAL_OSC_A_PHASE_WIDTH).has_value());
	CHECK_EQUAL(1 + std::ssize(deluge::defaultExpressionCables(SynthMode::SID)), cables(world).numPatchCables);
}

// Every SID template applies, switching the sound to the SID mode, and adds its own routes at the strength and
// polarity it states; each replaces the last one whole, so none of a template's routes outlives it.
TEST(SidTemplateTests, EachSidTemplateAddsItsRoutesAndDropsTheLast) {
	Instruments world;
	for (SoundTemplate before : kSidTemplates) {
		for (SoundTemplate t : kSidTemplates) {
			CHECK_TRUE(apply(world, before));
			CHECK_TRUE(apply(world, t));
			CHECK(world.synth->synthMode == SynthMode::SID);
			// The filters stay on, for their knobs
			CHECK(world.synth->lpfMode == FilterMode::SID_6581);
			CHECK(world.synth->hpfMode == FilterMode::HPLADDER);
			auto routes = deluge::sidTemplateRoutes(t);
			for (const deluge::SidTemplateRoute& route : routes) {
				auto c = cableTo(world, route.source, route.param);
				CHECK(c.has_value());
				if (!c) {
					continue;
				}
				CHECK(cables(world).patchCables[*c].polarity == route.polarity);
				const auto expected =
				    static_cast<int32_t>(int64_t{route.hundredths} * (1 << 30) / kMaxMenuPatchCableValue);
				int32_t id = PatchCableSet::getParamId(cables(world).patchCables[*c].destinationParamDescriptor,
				                                       cables(world).patchCables[*c].from);
				CHECK_EQUAL(expected, cables(world).getClipValueStorage(id)->getValue());
			}
			CHECK_EQUAL(1 + std::ssize(deluge::defaultExpressionCables(SynthMode::SID)) + std::ssize(routes),
			            cables(world).numPatchCables);
		}
	}
}

// The templates' own settings, those the presets made from the C64 techniques use.
TEST(SidTemplateTests, SidTemplatesSetUpTheirTechniques) {
	Instruments world;
	Sound& sound = *world.synth;
	ArpeggiatorSettings* arp = sound.getArpSettings(world.synth_clip);

	CHECK_TRUE(apply(world, SoundTemplate::SID_ARP));
	CHECK(arp->preset == ArpPreset::UP);
	CHECK_EQUAL(1, arp->numOctaves);
	CHECK(arp->syncLevel == SYNC_LEVEL_NONE);
	CHECK_EQUAL(getParamFromUserValue(params::GLOBAL_ARP_RATE, 35), patched(world, params::GLOBAL_ARP_RATE));

	CHECK_TRUE(apply(world, SoundTemplate::SID_BASS));
	CHECK(sound.polyphonic == PolyphonyMode::MONO);
	CHECK_EQUAL(2, arp->numOctaves);
	CHECK(arp->syncLevel == SYNC_LEVEL_16TH);

	CHECK_TRUE(apply(world, SoundTemplate::SID_LEAD));
	CHECK(arp->preset == ArpPreset::OFF);
	CHECK(sound.polyphonic == PolyphonyMode::LEGATO);
	CHECK_EQUAL(getParamFromUserValue(params::UNPATCHED_START + params::UNPATCHED_PORTAMENTO, 10),
	            unpatched(world, params::UNPATCHED_PORTAMENTO));
	CHECK(sound.lfoConfig[LFO1_ID].waveType == LFOType::SINE);

	CHECK_TRUE(apply(world, SoundTemplate::SID_SYNC));
	CHECK(sound.polyphonic == PolyphonyMode::POLY);
	CHECK_EQUAL(getParamFromUserValue(params::UNPATCHED_START + params::UNPATCHED_PORTAMENTO, 0),
	            unpatched(world, params::UNPATCHED_PORTAMENTO));
	CHECK_TRUE(sound.oscillatorSync);
	CHECK(sound.sidWaves[0] == SidWave::SAW);
	CHECK(sound.sidWaves[1] == SidWave::SAW);
	CHECK_EQUAL(7, sound.sources[1].transpose);
	CHECK_EQUAL(std::numeric_limits<int32_t>::min(), patched(world, params::LOCAL_OSC_A_VOLUME));
	CHECK_EQUAL(std::numeric_limits<int32_t>::max(), patched(world, params::LOCAL_OSC_B_VOLUME));

	CHECK_TRUE(apply(world, SoundTemplate::SID_RING));
	CHECK_FALSE(sound.oscillatorSync);
	CHECK_TRUE(sound.sidRing[0]);
	CHECK(sound.sidWaves[0] == SidWave::TRIANGLE);
	CHECK_EQUAL(6, sound.sources[1].transpose);
	CHECK_EQUAL(-17, sound.sources[1].cents);
	// The silent osc 2 still runs, as it rings osc 1
	CHECK_TRUE(sound.isSourceActiveEver(1, &world.synth_clip->paramManager));

	CHECK_TRUE(apply(world, SoundTemplate::SID_DRUM));
	CHECK_FALSE(sound.sidRing[0]);
	CHECK(sound.sidWaves[0] == SidWave::NOISE);
	CHECK(sound.sidWaves[1] == SidWave::TRIANGLE);
	CHECK_EQUAL(-24, sound.sources[1].transpose);
	CHECK(sound.envelopeConfig[0].mode == deluge::modulation::EnvelopeMode::AHD);
}

// Switching a sound to the SID mode from another applies Chip, so it sounds like a chip straight away rather than
// keeping settings made for the other mode. Switching to it again, or to another mode, sets nothing up.
TEST(SidTemplateTests, SwitchingToSidAppliesChip) {
	using deluge::gui::menu_item::SynthModeSelection;
	Instruments world;
	Sound& sound = *world.synth;
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	sound.lpfMode = FilterMode::TRANSISTOR_24DB;

	SynthModeSelection::setMode(sound, SynthMode::SID, synthStack(memory, world));
	CHECK(sound.synthMode == SynthMode::SID);
	CHECK(sound.lpfMode == FilterMode::SID_6581);
	CHECK(sound.sidWaves[0] == SidWave::PULSE);

	sound.sidWaves[0] = SidWave::SAW;
	SynthModeSelection::setMode(sound, SynthMode::SID, synthStack(memory, world));
	CHECK(sound.sidWaves[0] == SidWave::SAW);

	sound.lpfMode = FilterMode::TRANSISTOR_24DB;
	SynthModeSelection::setMode(sound, SynthMode::SUBTRACTIVE, synthStack(memory, world));
	CHECK(sound.synthMode == SynthMode::SUBTRACTIVE);
	CHECK(sound.lpfMode == FilterMode::TRANSISTOR_24DB);
}

// Chip sets the whole voice up, cables included: switching to the SID mode replaces the sound's cables with a new
// synth's, even with every slot taken, as the sound's own cables go first.
TEST(SidTemplateTests, SwitchingToSidReplacesTheSoundsCables) {
	using deluge::gui::menu_item::SynthModeSelection;
	Instruments world;
	Sound& sound = *world.synth;
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	// Routes from every source, to every local param, until the slots run out
	for (int32_t p = params::LOCAL_OSC_A_VOLUME;
	     p < params::FIRST_GLOBAL && cables(world).numPatchCables < kMaxNumPatchCables; ++p) {
		for (int32_t s = 0; s < kNumPatchSources && cables(world).numPatchCables < kMaxNumPatchCables; ++s) {
			ParamDescriptor cable;
			cable.setToHaveParamAndSource(p, static_cast<PatchSource>(s));
			auto* with_id =
			    synthStack(memory, world)
			        ->addParamCollectionAndId(&cables(world), world.synth_clip->paramManager.getPatchCableSetSummary(),
			                                  static_cast<int32_t>(cable.data));
			cables(world).getAutoParamFromId(with_id, true);
		}
	}
	CHECK_EQUAL(kMaxNumPatchCables, cables(world).numPatchCables);

	firmware_host::shownError() = Error::NONE;
	SynthModeSelection::setMode(sound, SynthMode::SID, synthStack(memory, world));
	CHECK(firmware_host::shownError() == Error::NONE);
	CHECK(sound.synthMode == SynthMode::SID);
	CHECK_EQUAL(1 + std::ssize(deluge::defaultExpressionCables(SynthMode::SID)), cables(world).numPatchCables);
	CHECK(cableTo(world, PatchSource::VELOCITY, params::LOCAL_VOLUME).has_value());
}
