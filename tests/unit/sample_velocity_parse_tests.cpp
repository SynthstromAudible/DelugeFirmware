#include "CppUTest/TestHarness.h"
#include "util/sample_velocity_parse.h"
#include <string>

TEST_GROUP(SampleVelocityParse){};

TEST(SampleVelocityParse, parsesShortVelPrefix) {
	uint8_t velocity = 0;
	CHECK_TRUE(tryParseVelocityFromFilename("Kick_C1_vel100.wav", &velocity));
	CHECK_EQUAL(100, velocity);
}

TEST(SampleVelocityParse, caseInsensitiveAndDashSeparated) {
	uint8_t velocity = 0;
	CHECK_TRUE(tryParseVelocityFromFilename("Snare-VEL64.wav", &velocity));
	CHECK_EQUAL(64, velocity);
}

TEST(SampleVelocityParse, matchesFullWordVelocity) {
	uint8_t velocity = 0;
	CHECK_TRUE(tryParseVelocityFromFilename("HatVelocity1.wav", &velocity));
	CHECK_EQUAL(1, velocity);
}

TEST(SampleVelocityParse, spaceSeparated) {
	uint8_t velocity = 0;
	CHECK_TRUE(tryParseVelocityFromFilename("Clap vel 127.wav", &velocity));
	CHECK_EQUAL(127, velocity);
}

TEST(SampleVelocityParse, noVelTokenReturnsFalse) {
	uint8_t velocity = 42;
	CHECK_FALSE(tryParseVelocityFromFilename("Kick_C1.wav", &velocity));
	CHECK_EQUAL(42, velocity); // untouched
}

TEST(SampleVelocityParse, bareVPrefixIsNotAMatch) {
	// A bare "v" collides with common version-tag conventions ("Kick_v2.wav" = version 2).
	uint8_t velocity = 0;
	CHECK_FALSE(tryParseVelocityFromFilename("Kick_v2.wav", &velocity));
}

TEST(SampleVelocityParse, valueAboveRealVelocityRangeIsRejected) {
	uint8_t velocity = 0;
	CHECK_FALSE(tryParseVelocityFromFilename("Tom_vel200.wav", &velocity));
}

TEST(SampleVelocityParse, zeroIsRejected) {
	uint8_t velocity = 0;
	CHECK_FALSE(tryParseVelocityFromFilename("Tom_vel000.wav", &velocity));
}

TEST(SampleVelocityParse, fourDigitRunIsRejectedNotTruncated) {
	// Looks like it could parse as "127" but the 4th digit means this is some other number
	// (e.g. a date or catalogue id), not a velocity - must not be silently truncated.
	uint8_t velocity = 0;
	CHECK_FALSE(tryParseVelocityFromFilename("Kick_vel1270.wav", &velocity));
}

TEST(SampleVelocityParse, lettersAfterVelWithNoDigitsIsNotAMatch) {
	uint8_t velocity = 0;
	CHECK_FALSE(tryParseVelocityFromFilename("Ride_velvet.wav", &velocity));
}

TEST(SampleVelocityParse, lastOccurrenceWins) {
	uint8_t velocity = 0;
	CHECK_TRUE(tryParseVelocityFromFilename("velocitySampleFolder_Kick_vel90.wav", &velocity));
	CHECK_EQUAL(90, velocity);
}

TEST(SampleVelocityParse, velInsideAWordIsNotAMatch) {
	uint8_t velocity = 0;
	CHECK_FALSE(tryParseVelocityFromFilename("Level 3.wav", &velocity));
	CHECK_FALSE(tryParseVelocityFromFilename("Piano_Level_2.wav", &velocity));
	CHECK_FALSE(tryParseVelocityFromFilename("Novel2.wav", &velocity));
	CHECK_FALSE(tryParseVelocityFromFilename("GRAVEL-4.wav", &velocity));
	CHECK_EQUAL(0, velocity);
}

TEST(SampleVelocityParse, velStartingAWordIsAMatch) {
	uint8_t velocity = 0;
	CHECK_TRUE(tryParseVelocityFromFilename("vel90.wav", &velocity));
	CHECK_EQUAL(90, velocity);
	CHECK_TRUE(tryParseVelocityFromFilename("Kick1vel80.wav", &velocity));
	CHECK_EQUAL(80, velocity);
	CHECK_TRUE(tryParseVelocityFromFilename("SnareVel100.wav", &velocity));
	CHECK_EQUAL(100, velocity);
	CHECK_TRUE(tryParseVelocityFromFilename("Tom.Velocity 64.wav", &velocity));
	CHECK_EQUAL(64, velocity);
	// A real tag after a false start still counts.
	CHECK_TRUE(tryParseVelocityFromFilename("Level 3 vel40.wav", &velocity));
	CHECK_EQUAL(40, velocity);
}

TEST(SampleVelocityParse, boundaryValuesAreAccepted) {
	uint8_t velocity = 0;
	CHECK_TRUE(tryParseVelocityFromFilename("A_vel1.wav", &velocity));
	CHECK_EQUAL(1, velocity);
	CHECK_TRUE(tryParseVelocityFromFilename("A_vel127.wav", &velocity));
	CHECK_EQUAL(127, velocity);
}

TEST_GROUP(VelocityLayerBoundaries){};

TEST(VelocityLayerBoundaries, twoSlotsAlreadyInOrder) {
	uint8_t velocities[] = {40, 100};
	uint8_t min[2], max[2];
	computeVelocityLayerBoundaries(velocities, 2, min, max);

	CHECK_EQUAL(1, min[0]);
	CHECK_EQUAL(70, max[0]); // (40+100)/2 = 70
	CHECK_EQUAL(71, min[1]);
	CHECK_EQUAL(127, max[1]);
}

TEST(VelocityLayerBoundaries, coversFullRangeWithNoGapsOrOverlaps) {
	uint8_t velocities[] = {40, 100};
	uint8_t min[2], max[2];
	computeVelocityLayerBoundaries(velocities, 2, min, max);

	CHECK_EQUAL(1, min[0]);
	CHECK_EQUAL(127, max[1]);
	CHECK_EQUAL(max[0] + 1, min[1]); // adjacent, no gap
}

TEST(VelocityLayerBoundaries, outputIsIndexedBySlotNotSortRank) {
	// Slot 0 (index 0) has the *highest* velocity here - output must still be indexed by the
	// original slot position, not by sorted rank.
	uint8_t velocities[] = {100, 40};
	uint8_t min[2], max[2];
	computeVelocityLayerBoundaries(velocities, 2, min, max);

	CHECK_EQUAL(71, min[0]); // slot 0 (velocity 100) got the upper half
	CHECK_EQUAL(127, max[0]);
	CHECK_EQUAL(1, min[1]); // slot 1 (velocity 40) got the lower half
	CHECK_EQUAL(70, max[1]);
}

TEST(VelocityLayerBoundaries, fourSlotsPartitionCleanly) {
	uint8_t velocities[] = {10, 50, 90, 120};
	uint8_t min[4], max[4];
	computeVelocityLayerBoundaries(velocities, 4, min, max);

	CHECK_EQUAL(1, min[0]);
	CHECK_EQUAL(127, max[3]);
	for (int i = 0; i < 3; i++) {
		CHECK_EQUAL(max[i] + 1, min[i + 1]); // every adjacent pair touches with no gap
	}
	for (int i = 0; i < 4; i++) {
		CHECK(min[i] <= velocities[i] && velocities[i] <= max[i]); // each slot's own value is in its own range
	}
}

TEST(VelocityLayerBoundaries, tiedValuesShareOneBand) {
	// Two takes of a soft layer and two of a hard one.
	uint8_t velocities[] = {64, 64, 127, 127};
	uint8_t min[4], max[4];
	CHECK_EQUAL(2, computeVelocityLayerBoundaries(velocities, 4, min, max));

	CHECK_EQUAL(1, min[0]);
	CHECK_EQUAL(95, max[0]);
	CHECK_EQUAL(1, min[1]);
	CHECK_EQUAL(95, max[1]);
	CHECK_EQUAL(96, min[2]);
	CHECK_EQUAL(127, max[2]);
	CHECK_EQUAL(96, min[3]);
	CHECK_EQUAL(127, max[3]);
}

TEST(VelocityLayerBoundaries, tiedValuesNeedNotBeAdjacentInSlotOrder) {
	uint8_t velocities[] = {127, 40, 127};
	uint8_t min[3], max[3];
	CHECK_EQUAL(2, computeVelocityLayerBoundaries(velocities, 3, min, max));

	CHECK_EQUAL(1, min[1]);
	CHECK_EQUAL(83, max[1]);
	CHECK_EQUAL(84, min[0]);
	CHECK_EQUAL(127, max[0]);
	CHECK_EQUAL(84, min[2]);
	CHECK_EQUAL(127, max[2]);
}

TEST(VelocityLayerBoundaries, everySlotOnOneValueIsASingleFullLayer) {
	// The top value used to leave its second slot on 128-127, which nothing could play.
	uint8_t velocities[] = {127, 127};
	uint8_t min[2], max[2];
	CHECK_EQUAL(1, computeVelocityLayerBoundaries(velocities, 2, min, max));

	for (int32_t slot = 0; slot < 2; slot++) {
		CHECK_EQUAL(1, min[slot]);
		CHECK_EQUAL(127, max[slot]);
	}
}

TEST(VelocityLayerBoundaries, bandsNeverLeaveTheVelocityRange) {
	uint8_t tags[] = {1, 2, 64, 126, 127};
	for (uint8_t a : tags) {
		for (uint8_t b : tags) {
			for (uint8_t c : tags) {
				uint8_t velocities[] = {a, b, c};
				uint8_t min[3], max[3];
				computeVelocityLayerBoundaries(velocities, 3, min, max);
				for (int32_t slot = 0; slot < 3; slot++) {
					CHECK(min[slot] >= 1);
					CHECK(max[slot] <= 127);
					CHECK(min[slot] <= max[slot]);
					// A slot's own tag always falls inside its band.
					CHECK(velocities[slot] >= min[slot] && velocities[slot] <= max[slot]);
				}
			}
		}
	}
}

TEST(VelocityLayerBoundaries, singleSlotIsNoOp) {
	uint8_t velocities[] = {64};
	uint8_t min[1] = {99};
	uint8_t max[1] = {99};
	computeVelocityLayerBoundaries(velocities, 1, min, max);

	// count <= 1 is documented as a no-op - untouched.
	CHECK_EQUAL(99, min[0]);
	CHECK_EQUAL(99, max[0]);
}

namespace {
std::string takeName(char const* filename) {
	char name[kMaxSampleTakeNameLength + 1];
	getSampleTakeName(filename, name, sizeof(name));
	return name;
}
} // namespace

TEST_GROUP(SampleTakeName){};

TEST(SampleTakeName, roundRobinTagsComeOut) {
	STRCMP_EQUAL("Snare", takeName("Snare_rr1.wav").c_str());
	STRCMP_EQUAL("Snare", takeName("Snare-RR2.WAV").c_str());
	STRCMP_EQUAL("Snare", takeName("Snare rr 3.aif").c_str());
	STRCMP_EQUAL("Snare", takeName("SnareRR4.wav").c_str());
}

TEST(SampleTakeName, variationTagsComeOutToo) {
	STRCMP_EQUAL("Clap", takeName("Clap_var1.wav").c_str());
	STRCMP_EQUAL("Clap", takeName("Clap-VARI2.wav").c_str());
	STRCMP_EQUAL("Clap", takeName("Clap variation 3.wav").c_str());
	STRCMP_EQUAL("Clap", takeName("ClapVariation4.wav").c_str());
	STRCMP_EQUAL("Clap", takeName("Clap_vel100_var2.wav").c_str());
	CHECK_TRUE(areTakesOfSameSample("Clap_rr1.wav", "Clap_variation2.wav"));
}

TEST(SampleTakeName, wordsStartingLikeAVariationAreNoTag) {
	// Only the four tags themselves, followed by a number: not another word that starts the same way
	STRCMP_EQUAL("Pad_various1", takeName("Pad_various1.wav").c_str());
	STRCMP_EQUAL("Bass_variant2", takeName("Bass_variant2.wav").c_str());
	STRCMP_EQUAL("Kick_varied", takeName("Kick_varied.wav").c_str());
	STRCMP_EQUAL("Hat_var", takeName("Hat_var.wav").c_str());
	STRCMP_EQUAL("Avar1", takeName("Avar1.wav").c_str());
}

TEST(SampleTakeName, velocityTagsComeOut) {
	STRCMP_EQUAL("Snare", takeName("Snare_vel40.wav").c_str());
	STRCMP_EQUAL("Snare", takeName("Snare_velocity_127.wav").c_str());
	STRCMP_EQUAL("Snare", takeName("Snare_vel40_rr2.wav").c_str());
	STRCMP_EQUAL("Snare", takeName("Snare_RR2_Vel100.wav").c_str());
}

TEST(SampleTakeName, textAroundATagStays) {
	STRCMP_EQUAL("Snare_hard", takeName("Snare_rr1_hard.wav").c_str());
	STRCMP_EQUAL("Kick", takeName("rr3 Kick.wav").c_str());
	STRCMP_EQUAL("808 Kick", takeName("808 Kick vel100.wav").c_str());
}

TEST(SampleTakeName, otherNumbersAreNoTag) {
	// Tom1 and Tom2 are different drums, not takes of one
	STRCMP_EQUAL("Tom1", takeName("Tom1.wav").c_str());
	STRCMP_EQUAL("Kick_v2", takeName("Kick_v2.wav").c_str());
	// the same rules as the velocity tag: inside a word, out of range, or a longer number
	STRCMP_EQUAL("Burr1", takeName("Burr1.wav").c_str());
	STRCMP_EQUAL("Level 3", takeName("Level 3.wav").c_str());
	STRCMP_EQUAL("Tom_vel200", takeName("Tom_vel200.wav").c_str());
	STRCMP_EQUAL("Hat_rr2024", takeName("Hat_rr2024.wav").c_str());
}

TEST(SampleTakeName, noExtension) {
	STRCMP_EQUAL("Snare", takeName("Snare_rr1").c_str());
}

TEST(SampleTakeName, truncatesToTheBuffer) {
	char name[6];
	CHECK_EQUAL(5, getSampleTakeName("Snare_drum_rr1.wav", name, sizeof(name)));
	STRCMP_EQUAL("Snare", name);
}

TEST(SampleTakeName, takesOfTheSameDrumMatch) {
	CHECK_TRUE(areTakesOfSameSample("Snare_rr1.wav", "Snare_rr2.wav"));
	CHECK_TRUE(areTakesOfSameSample("Snare_vel40.wav", "snare_VEL100.WAV"));
	CHECK_TRUE(areTakesOfSameSample("Snare.wav", "Snare_rr2.wav"));
	CHECK_FALSE(areTakesOfSameSample("Tom1.wav", "Tom2.wav"));
	CHECK_FALSE(areTakesOfSameSample("Snare_rr1.wav", "SnareRim_rr1.wav"));
}

TEST(SampleTakeName, takesOfASoundShareAKey) {
	CHECK_EQUAL(getSampleTakeKey("Snare_rr1.wav"), getSampleTakeKey("snare_RR2.WAV"));
	CHECK_EQUAL(getSampleTakeKey("Snare_rr1.wav"), getSampleTakeKey("Snare_vel40_var3.aif"));
	CHECK_EQUAL(getSampleTakeKey("Snare_rr1.wav"), getSampleTakeKey("Snare.wav"));
	CHECK(getSampleTakeKey("Snare_rr1.wav") != getSampleTakeKey("Kick_rr1.wav"));
	CHECK(getSampleTakeKey("Tom1.wav") != getSampleTakeKey("Tom2.wav"));
}

TEST(SampleTakeName, aFileIsATakeOfANamedSound) {
	CHECK_TRUE(isTakeOfSample("Snare", "Snare_rr3.wav"));
	CHECK_TRUE(isTakeOfSample("snare", "SNARE_vel100.WAV"));
	CHECK_FALSE(isTakeOfSample("Snare", "SnareRim_rr1.wav"));
}
