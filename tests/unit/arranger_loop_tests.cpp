#include "CppUTest/TestHarness.h"
#include "model/arranger_loop.h"

namespace {
constexpr int32_t kBar = 384;
constexpr int32_t kSong = 16 * kBar;

ArrangerLoop loopFrom(int32_t start, int32_t end) {
	ArrangerLoop loop;
	loop.start = start;
	loop.end = end;
	return loop;
}

void checkRegion(int32_t start, int32_t end, const ArrangerLoop& loop, int32_t arrangementLength = kSong) {
	ArrangerLoop::Region region = loop.getRegion(arrangementLength);
	LONGS_EQUAL(start, region.start);
	LONGS_EQUAL(end, region.end);
}
} // namespace

TEST_GROUP(ArrangerLoopTest){};

TEST(ArrangerLoopTest, loopsTheWholeArrangementUntilPlaced) {
	ArrangerLoop loop;
	CHECK(loop.on);
	checkRegion(0, kSong, loop);
	checkRegion(0, kSong + kBar, loop, kSong + kBar); // Follows the arrangement as it grows
	CHECK(loop.getRegion(0).isEmpty());               // Nothing in the arrangement
}

TEST(ArrangerLoopTest, startAloneLeavesTheEndFollowingTheArrangement) {
	ArrangerLoop loop;
	loop.placeStart(4 * kBar, kSong);
	checkRegion(4 * kBar, kSong, loop);
	checkRegion(4 * kBar, kSong + kBar, loop, kSong + kBar);
	CHECK(loop.getRegion(2 * kBar).isEmpty()); // The arrangement has got shorter than that

	loop.end = 2 * kBar; // Makes no sense, but a song file could say so
	checkRegion(4 * kBar, kSong, loop);
}

TEST(ArrangerLoopTest, placesEitherEndInsideTheArrangement) {
	ArrangerLoop loop = loopFrom(4 * kBar, 8 * kBar);
	loop.placeStart(6 * kBar, kSong);
	checkRegion(6 * kBar, 8 * kBar, loop);
	loop.placeEnd(7 * kBar, kBar, kSong);
	checkRegion(6 * kBar, 7 * kBar, loop);
	loop.placeEnd(kSong + 4 * kBar, kBar, kSong); // May be beyond the arrangement
	checkRegion(6 * kBar, kSong + 4 * kBar, loop);
}

TEST(ArrangerLoopTest, startPlacedAtOrBeyondTheEndTakesTheEndAlong) {
	ArrangerLoop loop = loopFrom(4 * kBar, 8 * kBar);
	loop.placeStart(8 * kBar, kSong);
	checkRegion(8 * kBar, 12 * kBar, loop);
	loop.placeStart(20 * kBar, kSong);
	checkRegion(20 * kBar, 24 * kBar, loop);

	loop.placeStart(kMaxSequenceLength - kBar, kSong); // No room for the end
	checkRegion(20 * kBar, 24 * kBar, loop);
}

TEST(ArrangerLoopTest, endPlacedAtOrBeforeTheStartTakesTheStartAlong) {
	ArrangerLoop loop = loopFrom(8 * kBar, 12 * kBar);
	loop.placeEnd(8 * kBar, kBar, kSong);
	checkRegion(4 * kBar, 8 * kBar, loop);
	loop.placeEnd(kBar, kBar, kSong); // Only a bar of room left before it
	checkRegion(0, kBar, loop);

	loop.placeEnd(kMaxSequenceLength + 1, kBar, kSong); // Longer than anything may be
	checkRegion(0, kBar, loop);
}

TEST(ArrangerLoopTest, endPlacedInAnEmptyArrangement) {
	ArrangerLoop loop;
	loop.placeEnd(4 * kBar, kBar, 0);
	checkRegion(0, 4 * kBar, loop, 0);

	loop = loopFrom(8 * kBar, 0);
	loop.placeEnd(4 * kBar, kBar, 0); // The loop has no length to keep, so it gets the one given
	checkRegion(3 * kBar, 4 * kBar, loop, 0);
}

TEST(ArrangerLoopTest, resetPointsKeepsItOnOrOff) {
	ArrangerLoop loop = loopFrom(4 * kBar, 8 * kBar);
	loop.on = false;
	loop.resetPoints();
	checkRegion(0, kSong, loop);
	CHECK_FALSE(loop.on);
}

TEST(ArrangerLoopTest, endIsReachedOnlyByTheStepThatGetsThere) {
	ArrangerLoop::Region region{.start = 4 * kBar, .end = 8 * kBar};
	CHECK(region.isEndReached(8 * kBar, 1));
	CHECK(region.isEndReached(8 * kBar, 8 * kBar));
	CHECK(region.isEndReached(8 * kBar + 5, 10)); // B moved to just behind the play-head
	CHECK_FALSE(region.isEndReached(8 * kBar - 1, 10));
	CHECK_FALSE(region.isEndReached(8 * kBar, 0)); // Playback began right there
	CHECK_FALSE(region.isEndReached(8 * kBar + 10, 10));
	CHECK_FALSE(region.isEndReached(9 * kBar, 10));

	ArrangerLoop::Region empty{.start = 4 * kBar, .end = 4 * kBar};
	CHECK_FALSE(empty.isEndReached(4 * kBar, 10));
}

TEST(ArrangerLoopTest, wrapsToTheStartAndKeepsTheBeat) {
	ArrangerLoop::Region region{.start = 4 * kBar, .end = 8 * kBar};
	LONGS_EQUAL(4 * kBar, region.wrap(8 * kBar));
	LONGS_EQUAL(4 * kBar + 5, region.wrap(8 * kBar + 5));

	ArrangerLoop::Region shorterThanTheStep{.start = 100, .end = 110};
	LONGS_EQUAL(103, shorterThanTheStep.wrap(133));
}
