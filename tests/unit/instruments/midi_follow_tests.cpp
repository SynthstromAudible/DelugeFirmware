// MIDI Follow's own state, apart from the parameters it reaches: its default mappings. Its CCs reaching the current
// clip, its track channels and its echo filter are in instrument_input_tests.cpp.
#include "CppUTest/TestHarness.h"
#include "io/midi/midi_follow.h"
#include "modulation/params/param.h"
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <format>
#include <string>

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
