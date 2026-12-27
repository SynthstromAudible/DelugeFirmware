#include "CppUTest/TestHarness.h"
#include "io/midi/device_specific/launch_control_xl_sysex.h"
#include <algorithm>
#include <array>
#include <cstdint>

using namespace launch_control_xl;

namespace {
// What two units sent back, on firmware 59
constexpr std::array<uint8_t, 17> kReply{0xF0, 0x7E, 0x00, 0x06, 0x02, 0x00, 0x20, 0x29, 0x61,
                                         0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0x09, 0xF7};
} // namespace

TEST_GROUP(LaunchControlXLTests){};

TEST(LaunchControlXLTests, RecognisesAUnitsIdentityReply) {
	CHECK(isIdentityReply(kReply));
}

TEST(LaunchControlXLTests, RecognisesAnyDeviceIDAndFirmware) {
	auto reply = kReply;
	reply[2] = 0x03;
	reply[14] = 0x03;
	reply[15] = 0x06;
	CHECK(isIdentityReply(reply));
}

TEST(LaunchControlXLTests, IgnoresOtherSysEx) {
	// The identity request itself
	CHECK_FALSE(isIdentityReply(std::array<uint8_t, 6>{0xF0, 0x7E, 0x7F, 0x06, 0x01, 0xF7}));

	auto other_model = kReply;
	other_model[8] = 0x48;
	CHECK_FALSE(isIdentityReply(other_model));

	auto other_maker = kReply;
	other_maker[6] = 0x21;
	CHECK_FALSE(isIdentityReply(other_maker));

	// A template change, which it sends unasked
	CHECK_FALSE(isIdentityReply(std::array<uint8_t, 9>{0xF0, 0x00, 0x20, 0x29, 0x02, 0x11, 0x77, 0x07, 0xF7}));
}

TEST(LaunchControlXLTests, IgnoresATruncatedReply) {
	for (size_t length = 0; length <= 12; length++) {
		CHECK_FALSE(isIdentityReply(std::span(kReply).first(length)));
	}
}

TEST(LaunchControlXLTests, LightsEachColumnsButtons) {
	LEDMessage const message =
	    ledMessage({MIDIFollowTrackState::PLAYING, MIDIFollowTrackState::MUTED, MIDIFollowTrackState::SOLOED}, 9);
	constexpr LEDMessage kExpected{0xF0, 0x00, 0x20, 0x29, 0x02, 0x11, 0x78, 9, // Header, template
	                               24,   60,   32,   12,                        // Playing: green, off
	                               25,   13,   33,   12,                        // Muted: dim red, off
	                               26,   12,   34,   62,                        // Soloed: off, yellow
	                               27,   12,   35,   12,   28,   12,   36,   12, 29, 12,  37,
	                               12,   30,   12,   38,   12,   31,   12,   39, 12, 0xF7};
	CHECK(message == kExpected);
}
