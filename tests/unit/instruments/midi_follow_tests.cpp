// MIDI Follow's own state, apart from the parameters it reaches: its mapping file, written to a card and read back, and
// its default mappings. Its CCs and feedback for each of the arp's parameters are in arp_param_tests.cpp, and its CCs
// reaching the current clip, its track channels and its echo filter in instrument_input_tests.cpp.
#include "CppUTest/TestHarness.h"
#include "firmware_host.h"
#include "instruments.h"
#include "io/midi/midi_engine.h"
#include "io/midi/midi_follow.h"
#include <algorithm>
#include <format>
#include <memory>
#include <string>
#include <vector>

namespace {
// MIDI Follow's mark of a CC it maps to no parameter (midi_follow.cpp).
constexpr uint8_t kNoParam = 255;
} // namespace

TEST_GROUP(MidiFollowTests){};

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

// Firmware bug: reading the mapping file gives every global parameter that shares a name with a sound parameter the
// sound parameter's CC, as MidiFollow::readDefaultMappingsFromFile() goes on to the global parameters after it has
// found a sound one. So once MIDIFollow.XML is on the card, the arp's CCs (and CC27, CC71, CC74, CC81 and CC82) move a
// kit's and an audio clip's own parameters too, which they don't before the file is first written, and the global EQ's
// CCs change.
IGNORE_TEST(MidiFollowTests, MidiFollowsMappingFileLoadsBackEachGlobalMapping) {
	std::string differences;
	{
		MappingFileRoundTrip trip;
		CHECK(trip.written);
		addDifferences(differences, "CC to global parameter", trip.global, trip.read_global);
		addDifferences(differences, "global parameter to CC", trip.global_ccs, trip.read_global_ccs);
	}
	STRCMP_EQUAL("", differences.c_str());
}

// MIDI Follow's default mappings (MidiFollow::initDefaultMappings()) agree each way: each CC's parameter has that CC,
// and each parameter's CC has that parameter. Feedback and the automation view find a parameter's CC, and what it
// receives its parameter.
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
