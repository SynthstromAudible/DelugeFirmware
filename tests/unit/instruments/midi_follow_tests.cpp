// MIDI Follow's own state, apart from the parameters it reaches: its default mappings. Its CCs reaching the current
// clip, its track channels and its echo filter are in instrument_input_tests.cpp.
#include "CppUTest/TestHarness.h"
#include "io/midi/midi_follow.h"
#include <cstddef>
#include <cstdint>
#include <format>
#include <string>

namespace {
// MIDI Follow's mark of a CC it maps to no parameter (midi_follow.cpp).
constexpr uint8_t kNoParam = 255;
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
