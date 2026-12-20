#include "CppUTest/TestHarness.h"
#include "model/arrangement_meter.h"

#include <vector>

namespace {

// A 4/4 bar at the usual tick magnitude.
constexpr uint32_t kFourFour = 192;

TimeSignature signature(uint8_t beats, uint8_t unit) {
	TimeSignature s{};
	s.beats = beats;
	s.unit = unit;
	return s;
}

// Every level from the smallest out to (and including) the first at or past limit.
std::vector<uint32_t> ladder(const ArrangementMeter& meter, uint32_t limit) {
	std::vector<uint32_t> levels{ArrangementMeter::kMinZoom};
	while (levels.back() < limit) {
		levels.push_back(meter.zoomOut(levels.back(), 0));
	}
	return levels;
}

void checkLadder(const std::vector<uint32_t>& expected, const std::vector<uint32_t>& actual) {
	CHECK_EQUAL(expected.size(), actual.size());
	for (size_t i = 0; i < expected.size(); i++) {
		CHECK_EQUAL(expected[i], actual[i]);
	}
}

TEST_GROUP(ArrangementMeter){};

TEST(ArrangementMeter, FourFourLadderIsThePowersOfTwo) {
	ArrangementMeter meter{TimeSignature{}, kFourFour};
	checkLadder({3, 6, 12, 24, 48, 96, 192, 384, 768}, ladder(meter, 768));
}

TEST(ArrangementMeter, ThreeFourSkipsTheHalfBar) {
	ArrangementMeter meter{signature(3, 4), kFourFour};
	checkLadder({3, 6, 12, 24, 48, 144, 288, 576}, ladder(meter, 576));
}

TEST(ArrangementMeter, SevenEightGoesFromEighthToBar) {
	ArrangementMeter meter{signature(7, 8), kFourFour};
	checkLadder({3, 6, 12, 24, 168, 336}, ladder(meter, 336));
}

TEST(ArrangementMeter, FiveSixteenGoesFromSixteenthToBar) {
	ArrangementMeter meter{signature(5, 16), kFourFour};
	checkLadder({3, 6, 12, 60, 120}, ladder(meter, 120));
}

TEST(ArrangementMeter, ZoomInRetracesZoomOut) {
	for (auto [beats, unit] : {std::pair{4, 4}, std::pair{3, 4}, std::pair{7, 8}, std::pair{5, 16}, std::pair{6, 8}}) {
		ArrangementMeter meter{signature(beats, unit), kFourFour};
		auto levels = ladder(meter, 4000);
		for (size_t i = levels.size() - 1; i > 0; i--) {
			CHECK_EQUAL(levels[i - 1], meter.zoomIn(levels[i], 0));
		}
		CHECK_EQUAL(ArrangementMeter::kMinZoom, meter.zoomIn(ArrangementMeter::kMinZoom, 0));
	}
}

TEST(ArrangementMeter, SnapRoundsDownOntoTheLadder) {
	ArrangementMeter threeFour{signature(3, 4), kFourFour};
	CHECK_EQUAL(48u, threeFour.snapZoom(96, 0));   // A 4/4 half bar isn't a 3/4 level
	CHECK_EQUAL(144u, threeFour.snapZoom(192, 0)); // A 4/4 bar is more than a 3/4 bar, less than two
	CHECK_EQUAL(288u, threeFour.snapZoom(384, 0));
	CHECK_EQUAL(144u, threeFour.snapZoom(144, 0));
	CHECK_EQUAL(3u, threeFour.snapZoom(1, 0));

	ArrangementMeter fourFour{TimeSignature{}, kFourFour};
	for (uint32_t level = 3; level <= 3072; level <<= 1) {
		CHECK_EQUAL(level, fourFour.snapZoom(level, 0));
	}
}

TEST(ArrangementMeter, BarsCountInTheSignature) {
	ArrangementMeter meter{signature(7, 8), kFourFour};
	auto bar = meter.barAt(168 * 3 + 50);
	CHECK_EQUAL(3u, bar.index);
	CHECK_EQUAL(168u * 3, bar.start);
	CHECK_EQUAL(168u, bar.length);
	CHECK_EQUAL(24u, bar.beatLength);
	CHECK_EQUAL(7, bar.signature.beats);
}

TEST(ArrangementMeter, BarsPerPad) {
	ArrangementMeter meter{signature(3, 4), kFourFour};
	CHECK_EQUAL(0u, meter.barsPerPad(48, 0));
	CHECK_EQUAL(1u, meter.barsPerPad(144, 0));
	CHECK_EQUAL(4u, meter.barsPerPad(576, 0));
}

} // namespace
