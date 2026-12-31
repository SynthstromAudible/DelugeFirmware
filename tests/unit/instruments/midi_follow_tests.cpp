// MIDI Follow's own state, apart from the parameters it reaches: its mapping file, written to a card and read back, and
// its default mappings. Its CCs and feedback for each of the arp's parameters are in arp_param_tests.cpp, and its CCs
// reaching the current clip, its track channels and its echo filter in instrument_input_tests.cpp.
#include "CppUTest/TestHarness.h"
#include "firmware_host.h"
#include "instruments.h"
#include "io/midi/midi_engine.h"
#include "io/midi/midi_follow.h"
#include "modulation/params/param.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <format>
#include <memory>
#include <string>
#include <vector>

namespace {
// MIDI Follow's mark of a CC it maps to no parameter (midi_follow.cpp).
constexpr uint8_t kNoParam = 255;

namespace params = deluge::modulation::params;

// Whether name, as MIDI Follow's mapping file names a parameter, is a, which may have no name.
bool sameName(char const* name, char const* a) {
	return a != nullptr && std::strcmp(name, a) == 0;
}

// The sound parameter MIDI Follow's mapping file names name, as its reader looks one up
// (MidiFollow::readDefaultMappingsFromFile()): a patched one, else an unpatched one. -1 if none.
int32_t soundParamNamed(char const* name) {
	for (int32_t p = 0; p < params::GLOBAL_NONE; ++p) {
		if (sameName(name, params::paramNameForFile(params::Kind::PATCHED, p, true))) {
			return p;
		}
	}
	for (int32_t p = 0; p < params::UNPATCHED_SOUND_MAX_NUM; ++p) {
		if (sameName(name,
		             params::paramNameForFile(params::Kind::UNPATCHED_SOUND, params::UNPATCHED_START + p, true))) {
			return params::UNPATCHED_START + p;
		}
	}
	return -1;
}
} // namespace

TEST_GROUP(MidiFollowTests){};

// MIDI Follow's default mappings (MidiFollow::initDefaultMappings()) agree each way: each CC's parameter has that CC,
// and each parameter's CC has that parameter. Feedback and the automation view find a parameter's CC in one table, and
// a CC received finds its parameter in the other.
TEST(MidiFollowTests, MidiFollowsDefaultMappingsAgreeEachWay) {
	std::string differences;
	auto check = [&](char const* what, auto const& cc_to_param, auto const& param_to_cc) {
		for (size_t cc = 0; cc < cc_to_param.size(); ++cc) {
			const uint8_t param = cc_to_param[cc];
			if (param != kNoParam && param_to_cc[param] != cc) {
				differences +=
				    std::format("CC{} maps to {} parameter {}, which has CC{}\n", cc, what, param, param_to_cc[param]);
			}
		}
		for (size_t param = 0; param < param_to_cc.size(); ++param) {
			const uint8_t cc = param_to_cc[param];
			if (cc != MIDI_CC_NONE && cc_to_param[cc] != param) {
				differences +=
				    std::format("{} parameter {} has CC{}, which maps to {}\n", what, param, cc, cc_to_param[cc]);
			}
		}
	};
	check("sound", midiFollow.ccToSoundParam, midiFollow.soundParamToCC);
	check("global", midiFollow.ccToGlobalParam, midiFollow.globalParamToCC);
	STRCMP_EQUAL("", differences.c_str());
}

// A parameter that's both a sound's and a kit's or an audio clip's own has one name in MIDI Follow's mapping file, and
// reading the file maps both to its CC (MidiFollow::readDefaultMappingsFromFile()). So the defaults map both too
// (MidiFollow::initDefaultMappings()): its CC reaches a kit's and an audio clip's own parameter whether or not
// MIDIFollow.XML is on the card.
TEST(MidiFollowTests, ASharedParametersGlobalTwinHasItsCCByDefault) {
	std::string differences;
	for (int32_t global = 0; global < params::UNPATCHED_GLOBAL_MAX_NUM; ++global) {
		char const* name =
		    params::paramNameForFile(params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_START + global, true);
		if (name == nullptr || *name == '\0') {
			continue;
		}
		const int32_t sound = soundParamNamed(name);
		if (sound < 0) {
			continue;
		}
		const uint8_t cc = midiFollow.soundParamToCC[sound];
		if (midiFollow.globalParamToCC[global] != cc) {
			differences += std::format("global parameter {} ({}) has CC{}, its sound twin CC{}\n", global, name,
			                           midiFollow.globalParamToCC[global], cc);
		}
	}
	STRCMP_EQUAL("", differences.c_str());
}

// MIDI Follow's mapping file names each mapped parameter (MidiFollow::writeDefaultsToFile()), and read back maps each
// CC to the parameter it did (MidiFollow::readDefaultsFromFile()): the arp's among them.
namespace {
// Writes MIDI Follow's mapping file (MIDIFollow.XML) and reads it back into emptied mappings, then puts every mapping
// and setting back as it was.
struct MappingFileRoundTrip {
	decltype(midiFollow.ccToSoundParam) sound = midiFollow.ccToSoundParam;
	decltype(midiFollow.ccToGlobalParam) global = midiFollow.ccToGlobalParam;
	decltype(midiFollow.soundParamToCC) sound_ccs = midiFollow.soundParamToCC;
	decltype(midiFollow.globalParamToCC) global_ccs = midiFollow.globalParamToCC;
	decltype(midiFollow.ccToSoundParam) read_sound{};
	decltype(midiFollow.ccToGlobalParam) read_global{};
	decltype(midiFollow.soundParamToCC) read_sound_ccs{};
	decltype(midiFollow.globalParamToCC) read_global_ccs{};
	std::vector<LearnedMIDI> channels{std::begin(midiEngine.midiFollowChannelType),
	                                  std::end(midiEngine.midiFollowChannelType)};
	MIDIFollowFeedbackChannelType feedback = midiEngine.midiFollowFeedbackChannelType;
	uint8_t root_note = midiEngine.midiFollowKitRootNote;
	bool display = midiEngine.midiFollowDisplayParam;
	MIDIFollowFeedbackAutomationMode automation = midiEngine.midiFollowFeedbackAutomation;
	bool filter = midiEngine.midiFollowFeedbackFilter;
	bool written = false;

	MappingFileRoundTrip() {
		firmware_host::CardIn card;
		CHECK(card.mounted == Error::NONE);
		written = midiFollow.writeDefaultsToFile();
		// As the firmware starts again: MIDI Follow reads its file only the first time it's asked
		// (MidiFollow::readDefaultsFromFile()), and another test may have had it read already
		std::destroy_at(&midiFollow);
		std::construct_at(&midiFollow);
		std::ranges::fill(midiFollow.ccToSoundParam, kNoParam);
		std::ranges::fill(midiFollow.ccToGlobalParam, kNoParam);
		std::ranges::fill(midiFollow.soundParamToCC, MIDI_CC_NONE);
		std::ranges::fill(midiFollow.globalParamToCC, MIDI_CC_NONE);
		midiFollow.readDefaultsFromFile();
		read_sound = midiFollow.ccToSoundParam;
		read_global = midiFollow.ccToGlobalParam;
		read_sound_ccs = midiFollow.soundParamToCC;
		read_global_ccs = midiFollow.globalParamToCC;
	}
	MappingFileRoundTrip(const MappingFileRoundTrip&) = delete;
	MappingFileRoundTrip& operator=(const MappingFileRoundTrip&) = delete;
	MappingFileRoundTrip(MappingFileRoundTrip&&) = delete;
	MappingFileRoundTrip& operator=(MappingFileRoundTrip&&) = delete;
	~MappingFileRoundTrip() {
		midiFollow.ccToSoundParam = sound;
		midiFollow.ccToGlobalParam = global;
		midiFollow.soundParamToCC = sound_ccs;
		midiFollow.globalParamToCC = global_ccs;
		std::ranges::copy(channels, std::begin(midiEngine.midiFollowChannelType));
		midiEngine.midiFollowFeedbackChannelType = feedback;
		midiEngine.midiFollowKitRootNote = root_note;
		midiEngine.midiFollowDisplayParam = display;
		midiEngine.midiFollowFeedbackAutomation = automation;
		midiEngine.midiFollowFeedbackFilter = filter;
	}
};

void addDifferences(std::string& differences, char const* what, auto const& was, auto const& is) {
	for (size_t i = 0; i < was.size(); ++i) {
		if (was[i] != is[i]) {
			differences += std::format("{}[{}]: was {}, read {}\n", what, i, was[i], is[i]);
		}
	}
}

} // namespace

// The sound mappings, which hold the arp's parameters for synths and drums, and the kit's arp rate, the one arp
// parameter mapped to a kit's or an audio clip's own parameters by default.
TEST(MidiFollowTests, MidiFollowsMappingFileLoadsBackEachSoundMappingAndTheKitsArpRate) {
	std::string differences;
	{
		MappingFileRoundTrip trip;
		CHECK(trip.written);
		addDifferences(differences, "CC to sound parameter", trip.sound, trip.read_sound);
		addDifferences(differences, "sound parameter to CC", trip.sound_ccs, trip.read_sound_ccs);
		const uint8_t rate_cc = trip.global_ccs[params::UNPATCHED_ARP_RATE];
		CHECK(rate_cc != MIDI_CC_NONE);
		if (trip.read_global_ccs[params::UNPATCHED_ARP_RATE] != rate_cc) {
			differences += std::format("the kit's arp rate: was CC{}, read CC{}\n", rate_cc,
			                           trip.read_global_ccs[params::UNPATCHED_ARP_RATE]);
		}
		if (trip.read_global[rate_cc] != params::UNPATCHED_ARP_RATE) {
			differences += std::format("CC{}: read global parameter {}\n", rate_cc, trip.read_global[rate_cc]);
		}
	}
	STRCMP_EQUAL("", differences.c_str());
}

// Read back, the mapping file maps each CC to the global parameter it did, and each global parameter to its CC. A
// parameter that's both a sound's and a kit's or an audio clip's own is listed once, and read back its CC maps both
// (MidiFollow::readDefaultMappingsFromFile()), so the defaults map both too (MidiFollow::initDefaultMappings()): the
// arp's CCs and CC27 reach a kit's and an audio clip's own parameters whether or not MIDIFollow.XML is on the card.
TEST(MidiFollowTests, MidiFollowsMappingFileLoadsBackEachGlobalMapping) {
	std::string differences;
	{
		MappingFileRoundTrip trip;
		CHECK(trip.written);
		addDifferences(differences, "CC to global parameter", trip.global, trip.read_global);
		addDifferences(differences, "global parameter to CC", trip.global_ccs, trip.read_global_ccs);
	}
	STRCMP_EQUAL("", differences.c_str());
}
