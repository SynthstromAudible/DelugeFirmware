#include "CppUTest/TestHarness.h"
#include "model/time_signature.h"

#include <array>
#include <string>

namespace {

std::string text(const TimeSignature& signature) {
	std::array<char, 64> buffer{};
	size_t written = signature.toString(buffer.data(), buffer.size());
	return {buffer.data(), written};
}

TimeSignature parsed(const char* source) {
	auto signature = TimeSignature::parse(source);
	CHECK_TRUE(signature.has_value());
	return *signature;
}

TEST_GROUP(TimeSignature){};

TEST(TimeSignature, DefaultIsFourFour) {
	TimeSignature signature{};
	CHECK_TRUE(signature.isDefault());
	CHECK_TRUE(signature.isValid());
	CHECK_EQUAL(96u, signature.barLength(96));
	STRCMP_EQUAL("4/4", text(signature).c_str());
}

TEST(TimeSignature, BarLengthScalesWithUnit) {
	CHECK_EQUAL(168u, parsed("7/4").barLength(96));
	CHECK_EQUAL(84u, parsed("7/8").barLength(96));
	CHECK_EQUAL(30u, parsed("5/16").barLength(96));
	CHECK_EQUAL(144u, parsed("3/2").barLength(96));
}

TEST(TimeSignature, RoundTripsThroughText) {
	for (const char* source : {"7/4", "7/8:2+2+3", "13/16:3+3+3+4", "32/2", "1/16"}) {
		STRCMP_EQUAL(source, text(parsed(source)).c_str());
	}
}

TEST(TimeSignature, GroupedFourFourIsNotDefault) {
	CHECK_FALSE(parsed("4/4:2+2").isDefault());
}

TEST(TimeSignature, RejectsInvalidText) {
	for (const char* source : {"0/4", "33/4", "7/3", "7/4:3+3", "7/4:", "x", "", "7/", "/4", "7/4:3+4+", "7/4:0+7",
	                           "7/4 ", "7/4:1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1"}) {
		CHECK_FALSE_TEXT(TimeSignature::parse(source).has_value(), source);
	}
}

TEST(TimeSignature, GroupLengths) {
	TimeSignature signature = parsed("7/4:3+4");
	CHECK_EQUAL(2, signature.numGroups);
	CHECK_EQUAL(72u, signature.groupLength(0, 96));
	CHECK_EQUAL(96u, signature.groupLength(1, 96));
}

TEST(TimeSignature, InvalidWhenGroupsDoNotSumToBeats) {
	TimeSignature signature = parsed("7/4:3+4");
	signature.beats = 5;
	CHECK_FALSE(signature.isValid());
}

} // namespace
