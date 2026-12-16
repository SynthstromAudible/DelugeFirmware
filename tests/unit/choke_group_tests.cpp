#include "CppUTest/TestHarness.h"
#include "model/drum/choke_group.h"

#include <cstdint>
#include <string>
#include <vector>

using deluge::drum::readChokeGroupFromFile;
using deluge::drum::shouldChoke;
using deluge::drum::writeChokeGroupToFile;

namespace {

// Lightweight stand-ins exposing exactly the members writeChokeGroupToFile() / readChokeGroupFromFile()
// touch - enough to exercise the real read/write logic on the host, with no Serializer/Deserializer.
struct MockWriter {
	std::vector<std::string> attributeNames;
	std::vector<int32_t> attributeValues;

	void writeAttribute(char const* name, int32_t value, bool onNewLine = true) {
		attributeNames.emplace_back(name);
		attributeValues.push_back(value);
	}
};

struct MockReader {
	int32_t valueToReturn = 0;
	int32_t exitTagCalls = 0;

	int32_t readTagOrAttributeValueInt() { return valueToReturn; }
	void exitTag(char const* name = nullptr, bool closeObject = false) { exitTagCalls++; }
};

} // namespace

TEST_GROUP(ChokeGroup){};

TEST(ChokeGroup, sameGroupChokesEachOther) {
	CHECK_TRUE(shouldChoke(PolyphonyMode::CHOKE, 3, 3));
}

TEST(ChokeGroup, differentGroupsDoNotChokeEachOther) {
	CHECK_FALSE(shouldChoke(PolyphonyMode::CHOKE, 3, 4));
}

TEST(ChokeGroup, nonChokeDrumNeverChokesRegardlessOfGroup) {
	// A drum that isn't even in CHOKE mode must never be silenced by a choke broadcast, even if
	// its (otherwise meaningless) chokeGroup happens to match the triggering group.
	CHECK_FALSE(shouldChoke(PolyphonyMode::MONO, 3, 3));
	CHECK_FALSE(shouldChoke(PolyphonyMode::POLY, 3, 3));
	CHECK_FALSE(shouldChoke(PolyphonyMode::AUTO, 3, 3));
	CHECK_FALSE(shouldChoke(PolyphonyMode::LEGATO, 3, 3));
}

TEST(ChokeGroup, xmlRoundTrip) {
	MockWriter writer;
	writeChokeGroupToFile(writer, 5);

	CHECK_EQUAL(1u, writer.attributeNames.size());
	STRCMP_EQUAL("chokeGroup", writer.attributeNames[0].c_str());
	CHECK_EQUAL(5, writer.attributeValues[0]);

	MockReader reader;
	reader.valueToReturn = writer.attributeValues[0];
	uint8_t readBack = readChokeGroupFromFile(reader);

	CHECK_EQUAL(5, readBack);
	CHECK_EQUAL(1, reader.exitTagCalls);
}

TEST(ChokeGroup, xmlRoundTripAcrossAllValidGroups) {
	// Group 1 is the omitted-attribute case, covered separately below.
	for (uint8_t group = 2; group <= 8; group++) {
		MockWriter writer;
		writeChokeGroupToFile(writer, group);

		MockReader reader;
		reader.valueToReturn = writer.attributeValues[0];
		CHECK_EQUAL(group, readChokeGroupFromFile(reader));
	}
}

TEST(ChokeGroup, xmlDefaultGroupIsOmittedButStillRoundTrips) {
	// Group 1 writes nothing at all, so a kit nobody has assigned groups in saves exactly as it did
	// before the feature existed - no attribute appears on any drum, and re-saving an untouched song
	// doesn't show a change on every drum in it.
	MockWriter writer;
	writeChokeGroupToFile(writer, 1);
	CHECK_EQUAL(0u, writer.attributeNames.size());

	// The omission is lossless: SoundDrum's field initialiser gives an absent attribute group 1
	// anyway, and a file that does carry an explicit 1 still reads back as 1.
	MockReader reader;
	reader.valueToReturn = 1;
	CHECK_EQUAL(1, readChokeGroupFromFile(reader));
}

TEST(ChokeGroup, xmlOutOfRangeValuesFallBackToDefaultGroup) {
	// Out-of-range values can only come from hand-edited or corrupted song files. They fall back to
	// group 1 - the same group every pre-feature CHOKE drum lands in - so untrusted data behaves
	// like legacy data. 257 in particular guards the truncation trap: naively read into a uint8_t
	// it would wrap to a "valid" 1 before any validation could see it.
	for (int32_t invalid : {0, -1, 9, 100, 256, 257}) {
		MockReader reader;
		reader.valueToReturn = invalid;
		CHECK_EQUAL(1, readChokeGroupFromFile(reader));
	}
}
