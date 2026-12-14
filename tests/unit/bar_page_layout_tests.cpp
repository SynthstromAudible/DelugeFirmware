#include "CppUTest/TestHarness.h"
#include "gui/views/bar_page_layout.h"

using deluge::gui::BarPageLayout;
using deluge::gui::pageSegmentsFor;

namespace {

// A 4/4 bar of 96 ticks, so a sixteenth is 6.
constexpr uint32_t kBar = 96;

BarPageLayout layout(const char* signature, uint32_t xZoom) {
	auto parsed = TimeSignature::parse(signature);
	CHECK_TRUE(parsed.has_value());
	return BarPageLayout{pageSegmentsFor(*parsed, kBar, xZoom), xZoom};
}

TEST_GROUP(BarPageLayout){};

TEST(BarPageLayout, SevenFourFillsFullPagesFirst) {
	BarPageLayout l = layout("7/4", 6);
	CHECK_TRUE(l.active());
	CHECK_EQUAL(168, l.period());
	CHECK_EQUAL(0, l.pageStartContaining(95));
	CHECK_EQUAL(96, l.pageStartContaining(100));
	CHECK_EQUAL(96, l.pageStartContaining(167));
	CHECK_EQUAL(168, l.pageStartContaining(168));
	CHECK_EQUAL(264, l.pageStartContaining(270));
	CHECK_EQUAL(16, l.liveColumns(0));
	CHECK_EQUAL(12, l.liveColumns(96));
	CHECK_EQUAL(16, l.liveColumns(168));
	CHECK_EQUAL(12, l.liveColumns(264));
	CHECK_EQUAL(96, l.pageEnd(0));
	CHECK_EQUAL(168, l.pageEnd(96));
	CHECK_EQUAL(264, l.pageStartAfter(0, 3));
	CHECK_EQUAL(96, l.pageStartAfter(168, -1));
	CHECK_EQUAL(0, l.pageStartAfter(96, -5));
}

TEST(BarPageLayout, FiveFourLeavesFourLiveColumns) {
	BarPageLayout l = layout("5/4", 6);
	CHECK_EQUAL(4, l.liveColumns(96));
	CHECK_EQUAL(120, l.pageEnd(96));
	CHECK_EQUAL(216, l.pageStartAfter(120, 1));
}

TEST(BarPageLayout, SevenEightPacksWholeBars) {
	BarPageLayout sixteenths = layout("7/8", 6);
	CHECK_EQUAL(84, sixteenths.period());
	CHECK_EQUAL(14, sixteenths.liveColumns(84));
	CHECK_EQUAL(84, sixteenths.pageStartContaining(100));

	BarPageLayout eighths = layout("7/8", 12);
	CHECK_EQUAL(168, eighths.period());
	CHECK_EQUAL(14, eighths.liveColumns(0));
	CHECK_EQUAL(168, eighths.pageEnd(0));
}

TEST(BarPageLayout, GroupingSetsPageBreaks) {
	BarPageLayout threeFour = layout("7/4:3+4", 6);
	CHECK_EQUAL(12, threeFour.liveColumns(0));
	CHECK_EQUAL(72, threeFour.pageEnd(0));
	CHECK_EQUAL(16, threeFour.liveColumns(72));
	CHECK_EQUAL(168, threeFour.pageEnd(72));

	BarPageLayout fourThree = layout("7/4:4+3", 6);
	CHECK_EQUAL(16, fourThree.liveColumns(0));
	CHECK_EQUAL(12, fourThree.liveColumns(96));

	BarPageLayout twoTwoThree = layout("7/4:2+2+3", 6);
	CHECK_EQUAL(16, twoTwoThree.liveColumns(0));
	CHECK_EQUAL(96, twoTwoThree.pageEnd(0));
	CHECK_EQUAL(12, twoTwoThree.liveColumns(96));

	BarPageLayout threes = layout("9/4:3+3+3", 6);
	CHECK_EQUAL(72, threes.pageStartAfter(0, 1));
	CHECK_EQUAL(144, threes.pageStartAfter(0, 2));
	CHECK_EQUAL(12, threes.liveColumns(144));
	CHECK_EQUAL(216, threes.pageEnd(144));

	BarPageLayout grouped = layout("7/8:2+2+3", 6);
	BarPageLayout plain = layout("7/8", 6);
	CHECK_EQUAL(plain.period(), grouped.period());
	CHECK_EQUAL(plain.liveColumns(0), grouped.liveColumns(0));
}

TEST(BarPageLayout, AGroupLongerThanAPageFillsFullPagesFirst) {
	// 2+5 in 7/4: 8 columns, then 20 columns as 16 + 4.
	BarPageLayout l = layout("7/4:2+5", 6);
	CHECK_EQUAL(8, l.liveColumns(0));
	CHECK_EQUAL(16, l.liveColumns(48));
	CHECK_EQUAL(4, l.liveColumns(144));
	CHECK_EQUAL(168, l.pageEnd(144));
}

TEST(BarPageLayout, InactiveWhenNotWholeColumns) {
	BarPageLayout l = layout("7/8", 24);
	CHECK_FALSE(l.active());
	CHECK_EQUAL(384, l.pageStartContaining(400));
	CHECK_EQUAL(16, l.liveColumns(384));
	CHECK_EQUAL(768, l.pageEnd(384));

	// The bar, 168, isn't a multiple of 48.
	CHECK_FALSE(layout("7/4:3+4", 48).active());
}

TEST(BarPageLayout, FourFourIsPlainPagesAtEveryZoom) {
	for (uint32_t z : {3u, 6u, 12u, 24u, 48u}) {
		CHECK_FALSE(layout("4/4", z).active());
		BarPageLayout grouped = layout("4/4:2+2", z);
		BarPageLayout plain = layout("4/4", z);
		for (int32_t pos = 0; pos < static_cast<int32_t>(kBar) * 8; pos += 3) {
			int32_t start = grouped.pageStartContaining(pos);
			CHECK_EQUAL(plain.pageStartContaining(pos), start);
			CHECK_EQUAL(16, grouped.liveColumns(start));
		}
	}
}

} // namespace
