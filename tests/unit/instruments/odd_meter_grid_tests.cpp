// Odd time signatures: each section's, a clip's own override, and the grid laid out bar by bar from them
// (docs/superpowers/specs/2026-12-14-odd-time-signature-grid-design.md).
#include "CppUTest/TestHarness.h"
#include "firmware_host.h"
#include "gui/colour/colour.h"
#include "gui/menu_item/time_signature.h"
#include "gui/ui/menus.h"
#include "gui/ui/ui.h"
#include "gui/views/automation_view.h"
#include "gui/views/instrument_clip_view.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "hid/led/pad_leds.h"
#include "instruments.h"
#include "model/clip/clip.h"
#include "model/consequence/consequence_section_reorder.h"
#include "model/model_stack.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "model/time_signature.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include <algorithm>
#include <array>
#include <initializer_list>
#include <string>
#include <vector>

namespace {

TimeSignature signatureOf(const char* text) {
	auto parsed = TimeSignature::parse(text);
	CHECK_TRUE(parsed.has_value());
	return *parsed;
}

// The synth's clip in the instrument clip view, two bars of 7/4 long unless a test says otherwise, at sixteenths: z
// ticks a column. Its section, 0, has the time signature.
class Grid {
public:
	Grid(Instruments& world, const char* signature) : world_(world) {
		setRootUILowLevel(&instrumentClipView);
		world.song->setCurrentClip(world.synth_clip);
		z = static_cast<int32_t>(world.song->getBarLength() / 16);
		world.song->xZoom[NAVIGATION_CLIP] = z;
		world.song->xScroll[NAVIGATION_CLIP] = 0;
		world.song->sections[0].timeSignature = signatureOf(signature);
		world.synth_clip->loopLength = 56 * z;
	}
	~Grid() {
		world_.song->tripletsOn = false;
		world_.song->setCurrentClip(nullptr);
		firmware_host::showNoUI();
	}
	Grid(const Grid&) = delete;
	Grid& operator=(const Grid&) = delete;

	void scrollTo(int32_t pos) { world_.song->xScroll[NAVIGATION_CLIP] = pos; }
	int32_t z;

private:
	Instruments& world_;
};

namespace button = deluge::hid::button;

// The grid's animations, which the pads' driver runs on its timer; nothing else is done until they end.
void finishAnimations() {
	while (isUIModeActive(UI_MODE_HORIZONTAL_SCROLL)) {
		PadLEDs::horizontal::renderScroll();
	}
	if (isUIModeActive(UI_MODE_HORIZONTAL_ZOOM)) {
		AudioEngine::audioSampleTimer += kSampleRate;
		PadLEDs::renderZoom();
	}
}
// The horizontal encoder turned, which scrolls a page a detent; held and turned, which zooms, out to the left.
int32_t scroll(Song& song, int32_t offset) {
	instrumentClipView.horizontalEncoderAction(offset);
	finishAnimations();
	return song.xScroll[NAVIGATION_CLIP];
}
void zoom(int32_t offset) {
	Buttons::buttonAction(button::X_ENC, true, false);
	instrumentClipView.horizontalEncoderAction(offset);
	finishAnimations();
	Buttons::buttonAction(button::X_ENC, false, false);
}

int32_t notesIn(InstrumentClip& clip) {
	int32_t notes = 0;
	for (int32_t i = 0; i < clip.noteRows.getNumElements(); ++i) {
		notes += clip.noteRows.getElement(i)->notes.getNumElements();
	}
	return notes;
}

} // namespace

TEST_GROUP(OddMeterGrid){};

// A clip follows its section's time signature, and its own override wins over it wherever the clip is.
TEST(OddMeterGrid, AClipFollowsItsSection) {
	Instruments world;
	Song& song = *world.song;
	Clip& clip = *world.synth_clip;
	song.sections[2].timeSignature = signatureOf("7/4");
	CHECK_TRUE(clip.getEffectiveTimeSignature(song).isDefault());

	clip.section = 2;
	CHECK_TRUE(clip.getEffectiveTimeSignature(song) == signatureOf("7/4"));

	clip.timeSignatureOverride = signatureOf("5/4");
	CHECK_TRUE(clip.getEffectiveTimeSignature(song) == signatureOf("5/4"));

	clip.section = 0;
	CHECK_TRUE(clip.getEffectiveTimeSignature(song) == signatureOf("5/4"));
}

// The song's time signature is every clip's, unless its section has its own, unless the clip has its own.
TEST(OddMeterGrid, ClipOverridesSectionOverridesSong) {
	Instruments world;
	Song& song = *world.song;
	Clip& clip = *world.synth_clip;
	song.timeSignature = signatureOf("3/4");
	CHECK_TRUE(clip.getEffectiveTimeSignature(song) == signatureOf("3/4"));

	song.sections[0].timeSignature = signatureOf("7/8");
	CHECK_TRUE(clip.getEffectiveTimeSignature(song) == signatureOf("7/8"));
	CHECK_TRUE(world.kit_clip->getEffectiveTimeSignature(song) == signatureOf("7/8"));

	clip.timeSignatureOverride = signatureOf("5/4");
	CHECK_TRUE(clip.getEffectiveTimeSignature(song) == signatureOf("5/4"));
	CHECK_TRUE(world.kit_clip->getEffectiveTimeSignature(song) == signatureOf("7/8"));

	// A section set to 4/4 is 4/4, not the song's
	song.sections[0].timeSignature = TimeSignature{};
	CHECK_TRUE(world.kit_clip->getEffectiveTimeSignature(song).isDefault());

	// A clip without a section follows the song
	clip.timeSignatureOverride.reset();
	clip.section = 255;
	CHECK_TRUE(clip.getEffectiveTimeSignature(song) == signatureOf("3/4"));
	clip.section = 0;
}

// Reordering sections carries each one's time signature with it, so its clips keep their meter.
TEST(OddMeterGrid, SectionReorderCarriesTheSignature) {
	Instruments world;
	Song& song = *world.song;
	song.sections[0].timeSignature = signatureOf("7/8");
	CHECK_EQUAL(0, world.synth_clip->section);

	ConsequenceSectionReorder::swapSections(song, 0, 1);

	CHECK_EQUAL(1, world.synth_clip->section);
	CHECK_TRUE(world.synth_clip->getEffectiveTimeSignature(song) == signatureOf("7/8"));
	CHECK_FALSE(song.sections[0].timeSignature.has_value());
}

// A clip copied into the arrangement leaves its section but keeps the meter it had, as its own override; one which
// already had an override keeps that.
TEST(OddMeterGrid, ACopyIntoTheArrangementKeepsItsMeter) {
	Instruments world;
	Song& song = *world.song;
	song.sections[1].timeSignature = signatureOf("7/4");
	world.synth_clip->section = 1;
	world.kit_clip->section = 1;
	world.kit_clip->timeSignatureOverride = signatureOf("5/4");

	world.synth_clip->detachFromSection(song);
	world.kit_clip->detachFromSection(song);

	CHECK_EQUAL(255, world.synth_clip->section);
	CHECK_TRUE(world.synth_clip->timeSignatureOverride == signatureOf("7/4"));
	CHECK_TRUE(world.kit_clip->timeSignatureOverride == signatureOf("5/4"));
	// Back in a section so the song's destruction finds them where it expects.
	world.synth_clip->section = 0;
	world.kit_clip->section = 0;
}

// A clip in a 4/4 section, detached, takes no override: it stays 4/4 with nothing to write.
TEST(OddMeterGrid, ADetachedFourFourClipTakesNoOverride) {
	Instruments world;
	world.synth_clip->detachFromSection(*world.song);
	CHECK_FALSE(world.synth_clip->timeSignatureOverride.has_value());
	world.synth_clip->section = 0;
}

// A clip following the song, detached, takes no override: outside a section it still follows the song. One in a
// section with its own takes that, even 4/4 in a 7/4 song.
TEST(OddMeterGrid, ADetachedClipFollowingTheSongTakesNoOverride) {
	Instruments world;
	Song& song = *world.song;
	song.timeSignature = signatureOf("7/4");
	world.synth_clip->detachFromSection(song);
	CHECK_FALSE(world.synth_clip->timeSignatureOverride.has_value());

	song.sections[0].timeSignature = TimeSignature{};
	world.kit_clip->detachFromSection(song);
	CHECK_TRUE(world.kit_clip->timeSignatureOverride == TimeSignature{});
	world.synth_clip->section = 0;
	world.kit_clip->section = 0;
}

// Bar 1 of 7/4's second page has 12 live columns; the last 4 are greyed, and squares off the page carry on after it.
TEST(OddMeterGrid, SevenFourRemainderPageGreysItsLastFourColumns) {
	Instruments world;
	Grid grid(world, "7/4");
	const int32_t z = grid.z;
	grid.scrollTo(16 * z);
	CHECK_TRUE(instrumentClipView.isSquareDefined(11));
	CHECK_FALSE(instrumentClipView.isSquareDefined(12));
	CHECK_FALSE(instrumentClipView.isSquareDefined(15));
	CHECK_TRUE(instrumentClipView.isSquareDefined(16));
	CHECK_EQUAL(27 * z, instrumentClipView.getPosFromSquare(11));
	CHECK_EQUAL(28 * z, instrumentClipView.getPosFromSquare(12));
	CHECK_EQUAL(28 * z, instrumentClipView.getPosFromSquare(16));
	CHECK_EQUAL(29 * z, instrumentClipView.getPosFromSquare(17));
	CHECK_EQUAL(16, instrumentClipView.getSquareFromPos(28 * z));
	CHECK_EQUAL(17, instrumentClipView.getSquareFromPos(29 * z));
	CHECK_EQUAL(11, instrumentClipView.getSquareFromPos(27 * z + 1));
	CHECK_EQUAL(-1, instrumentClipView.getSquareFromPos(15 * z));
	bool rightOnSquare = false;
	instrumentClipView.getSquareFromPos(28 * z, &rightOnSquare);
	CHECK_TRUE(rightOnSquare);
	instrumentClipView.getSquareFromPos(27 * z + 1, &rightOnSquare);
	CHECK_FALSE(rightOnSquare);
}

// With 7/4 grouped 3+4, the bar's first page is its 3 beats.
TEST(OddMeterGrid, GroupingDrivesTheGrid) {
	Instruments world;
	Grid grid(world, "7/4:3+4");
	CHECK_TRUE(instrumentClipView.isSquareDefined(11));
	CHECK_FALSE(instrumentClipView.isSquareDefined(12));
	CHECK_EQUAL(12 * grid.z, instrumentClipView.getPosFromSquare(16));
}

// A scroll left mid-page, as switching clips leaves it, shows the page containing it; a 4/4 clip shows plain pages.
TEST(OddMeterGrid, AMisalignedScrollShowsThePageContainingIt) {
	Instruments world;
	Grid grid(world, "7/4");
	const int32_t z = grid.z;
	grid.scrollTo(20 * z);
	CHECK_EQUAL(16 * z, instrumentClipView.getPosFromSquare(0));
	CHECK_FALSE(instrumentClipView.isSquareDefined(12));

	world.kit_clip->section = 1; // 4/4
	world.song->setCurrentClip(world.kit_clip);
	CHECK_EQUAL(20 * z, instrumentClipView.getPosFromSquare(0));
	for (int32_t square = 0; square <= 16; ++square) {
		CHECK_TRUE(instrumentClipView.isSquareDefined(square));
	}
	world.kit_clip->section = 0;
}

// Triplets view, with triplets of sixteenths: each block of 4 columns is a beat's 3 triplets and a grey column.
static void turnTripletsOn(Instruments& world, const Grid& grid) {
	world.song->tripletsOn = true;
	world.song->tripletsLevel = grid.z * 4 / 3;
}

// Which of the page's columns are grey, '.' live and 'g' grey.
static std::string greyColumnsOf(Instruments& world, int32_t xScroll, uint32_t xZoom) {
	std::array<RGB, kDisplayWidth> row{};
	world.synth_clip->drawUndefinedArea(xScroll, xZoom, world.synth_clip->loopLength, row.data(), nullptr,
	                                    kDisplayWidth, &instrumentClipView, true);
	std::string grey;
	for (RGB colour : row) {
		grey += colour == deluge::gui::colours::grey ? 'g' : '.';
	}
	return grey;
}

// In triplets view the page ends at the bar too: 3/4's bar is 3 beats of triplets, and the columns after it are grey,
// not the next bar's first beat.
TEST(OddMeterGrid, TripletsViewEndsThePageAtTheBar) {
	Instruments world;
	Grid grid(world, "3/4");
	const int32_t z = grid.z;
	const int32_t triplet = z * 4 / 3;
	turnTripletsOn(world, grid);
	CHECK_EQUAL(triplet, instrumentClipView.getPosFromSquare(1));
	CHECK_EQUAL(8 * z + 2 * triplet, instrumentClipView.getPosFromSquare(10));
	CHECK_TRUE(instrumentClipView.isSquareDefined(10));
	CHECK_FALSE(instrumentClipView.isSquareDefined(11));
	for (int32_t square = 12; square < kDisplayWidth; ++square) {
		CHECK_EQUAL(12 * z, instrumentClipView.getPosFromSquare(square));
		CHECK_FALSE(instrumentClipView.isSquareDefined(square));
	}
	// Squares off the page are the next bar's page
	CHECK_EQUAL(12 * z, instrumentClipView.getPosFromSquare(16));
	CHECK_EQUAL(12 * z + triplet, instrumentClipView.getPosFromSquare(17));
	CHECK_TRUE(instrumentClipView.isSquareDefined(16));
	CHECK_EQUAL(16, instrumentClipView.getSquareFromPos(12 * z));
	CHECK_EQUAL(17, instrumentClipView.getSquareFromPos(12 * z + triplet));
	CHECK_EQUAL(9, instrumentClipView.getSquareFromPos(10 * z));
	bool rightOnSquare = false;
	instrumentClipView.getSquareFromPos(8 * z, &rightOnSquare);
	CHECK_TRUE(rightOnSquare);
	STRCMP_EQUAL("...g...g...ggggg", greyColumnsOf(world, 0, z).c_str());

	// The encoder steps a bar
	CHECK_EQUAL(12 * z, scroll(*world.song, 1));
	CHECK_EQUAL(12 * z, instrumentClipView.getPosFromSquare(0));
	CHECK_EQUAL(24 * z, instrumentClipView.getPosFromSquare(12));
}

// A bar starting part way through a beat starts its triplets on its downbeat: 7/8's second bar, a beat and a half of
// triplets after its third beat, ends at the bar.
TEST(OddMeterGrid, TripletsCountFromTheBarsStart) {
	Instruments world;
	Grid grid(world, "7/8");
	const int32_t z = grid.z;
	const int32_t triplet = z * 4 / 3;
	turnTripletsOn(world, grid);
	grid.scrollTo(14 * z);
	CHECK_EQUAL(14 * z, instrumentClipView.getPosFromSquare(0));
	CHECK_EQUAL(14 * z + triplet, instrumentClipView.getPosFromSquare(1));
	CHECK_EQUAL(26 * z, instrumentClipView.getPosFromSquare(12));
	CHECK_EQUAL(26 * z + triplet, instrumentClipView.getPosFromSquare(13));
	CHECK_EQUAL(28 * z, instrumentClipView.getPosFromSquare(14));
	CHECK_EQUAL(28 * z, instrumentClipView.getPosFromSquare(16));
	CHECK_TRUE(instrumentClipView.isSquareDefined(13));
	CHECK_FALSE(instrumentClipView.isSquareDefined(14));
	CHECK_FALSE(instrumentClipView.isSquareDefined(15));
	CHECK_EQUAL(0, instrumentClipView.getSquareFromPos(14 * z));
	STRCMP_EQUAL("...g...g...g..gg", greyColumnsOf(world, 14 * z, z).c_str());
}

// A bar longer than a page: its last page of triplets ends at the bar.
TEST(OddMeterGrid, TripletsOnALongBarsLastPage) {
	Instruments world;
	Grid grid(world, "7/4");
	const int32_t z = grid.z;
	turnTripletsOn(world, grid);
	grid.scrollTo(16 * z);
	CHECK_EQUAL(16 * z, instrumentClipView.getPosFromSquare(0));
	CHECK_EQUAL(28 * z, instrumentClipView.getPosFromSquare(11));
	CHECK_EQUAL(28 * z, instrumentClipView.getPosFromSquare(16));
	STRCMP_EQUAL("...g...g...ggggg", greyColumnsOf(world, 16 * z, z).c_str());
}

// Zoomed out to triplets of eighths, two bars of 3/4 share a page, and the columns after them are grey.
TEST(OddMeterGrid, TripletsOfEighthsEndAtTheBars) {
	Instruments world;
	Grid grid(world, "3/4");
	const int32_t z = grid.z;
	turnTripletsOn(world, grid);
	world.song->xZoom[NAVIGATION_CLIP] = 2 * z;
	CHECK_EQUAL(12 * z, instrumentClipView.getPosFromSquare(6));
	CHECK_EQUAL(22 * z + 2 * z / 3, instrumentClipView.getPosFromSquare(11));
	CHECK_EQUAL(24 * z, instrumentClipView.getPosFromSquare(12));
	CHECK_EQUAL(24 * z, instrumentClipView.getPosFromSquare(16));
	CHECK_TRUE(instrumentClipView.isSquareDefined(11));
	CHECK_FALSE(instrumentClipView.isSquareDefined(12));
	CHECK_TRUE(instrumentClipView.isSquareDefined(16));
	STRCMP_EQUAL("............gggg", greyColumnsOf(world, 0, 2 * z).c_str());
}

// A kit's clip takes the same triplets layout.
TEST(OddMeterGrid, KitTripletsEndAtTheBar) {
	Instruments world;
	Grid grid(world, "3/4");
	turnTripletsOn(world, grid);
	world.song->setCurrentClip(world.kit_clip);
	CHECK_EQUAL(12 * grid.z, instrumentClipView.getPosFromSquare(12));
	CHECK_FALSE(instrumentClipView.isSquareDefined(12));
}

// At a zoom where 7/8's bar isn't whole columns, the grid shows plain pages.
TEST(OddMeterGrid, WholeColumnsOnlyAtThisZoom) {
	Instruments world;
	Grid grid(world, "7/8");
	const int32_t z = grid.z;
	world.song->xZoom[NAVIGATION_CLIP] = 4 * z;
	for (int32_t square = 0; square <= 16; ++square) {
		CHECK_TRUE(instrumentClipView.isSquareDefined(square));
	}
	CHECK_EQUAL(64 * z, instrumentClipView.getPosFromSquare(16));
}

// The columns past the clip's end are grey, as always, and so are those past the bar on its last page.
TEST(OddMeterGrid, ClipEndAndBarRemainderBothGrey) {
	Instruments world;
	Grid grid(world, "7/4");
	const int32_t z = grid.z;
	auto greyColumns = [&](int32_t length) {
		std::array<RGB, kDisplayWidth> row{};
		world.synth_clip->drawUndefinedArea(16 * z, z, length, row.data(), nullptr, kDisplayWidth, &instrumentClipView,
		                                    false);
		std::string grey;
		for (RGB colour : row) {
			grey += colour == deluge::gui::colours::grey ? 'g' : '.';
		}
		return grey;
	};
	STRCMP_EQUAL("....gggggggggggg", greyColumns(20 * z).c_str());
	STRCMP_EQUAL("............gggg", greyColumns(56 * z).c_str());
}

// The automation editor greys the bar's remainder too.
TEST(OddMeterGrid, AutomationViewGreysTheRemainderToo) {
	Instruments world;
	Grid grid(world, "7/4");
	const int32_t z = grid.z;
	setRootUILowLevel(&automationView);
	automationView.onArrangerView = false;
	automationView.navSysId = NAVIGATION_CLIP;
	RGB image[kDisplayHeight][kDisplayWidth + kSideBarWidth]{};
	uint8_t occupancy[kDisplayHeight][kDisplayWidth + kSideBarWidth]{};
	std::string grey;
	for (int32_t x = 0; x < kDisplayWidth; ++x) {
		automationView.renderUndefinedArea(16 * z, z, 56 * z, image, occupancy, kDisplayWidth, &automationView, false,
		                                   x);
		grey += image[0][x] == deluge::gui::colours::grey ? 'g' : '.';
	}
	STRCMP_EQUAL("............gggg", grey.c_str());
}

// A grey column takes no note; a live one does.
TEST(OddMeterGrid, PressingAGreyColumnAddsNoNote) {
	Instruments world;
	Grid grid(world, "7/4");
	grid.scrollTo(16 * grid.z);
	instrumentClipView.padAction(13, 3, 127);
	instrumentClipView.padAction(13, 3, 0);
	CHECK_EQUAL(0, notesIn(*world.synth_clip));
	instrumentClipView.padAction(5, 3, 127);
	instrumentClipView.padAction(5, 3, 0);
	CHECK_EQUAL(1, notesIn(*world.synth_clip));
}

// The encoder steps page by page through each bar, and stops at the clip's end.
TEST(OddMeterGrid, ScrollingStepsThroughBarPages) {
	Instruments world;
	Grid grid(world, "7/4");
	const int32_t z = grid.z;
	Song& song = *world.song;
	CHECK_EQUAL(16 * z, scroll(song, 1));
	CHECK_EQUAL(28 * z, scroll(song, 1));
	CHECK_EQUAL(44 * z, scroll(song, 1));
	CHECK_EQUAL(44 * z, scroll(song, 1));
	CHECK_EQUAL(28 * z, scroll(song, -1));
	CHECK_EQUAL(16 * z, scroll(song, -1));
	CHECK_EQUAL(0, scroll(song, -1));
}

// Scrolling's popup counts the bars and beats of the time signature, not of 4/4: the second page of 7/4 is still bar 1.
TEST(OddMeterGrid, TheScrollPopupCountsBarsNotPages) {
	Instruments world;
	Grid grid(world, "7/4");
	Song& song = *world.song;
	const auto scrollShows = [&](int32_t offset) {
		firmware_host::popupTextShown().clear();
		scroll(song, offset);
		return firmware_host::popupTextShown();
	};
	STRCMP_EQUAL("1 : 5 : 1", scrollShows(1).c_str());
	STRCMP_EQUAL("2 : 1 : 1", scrollShows(1).c_str());
	STRCMP_EQUAL("2 : 5 : 1", scrollShows(1).c_str());
	STRCMP_EQUAL("2 : 1 : 1", scrollShows(-1).c_str());
}

// A beat is the signature's beat unit; the count within it is in sixteenths. 4/4 counts as it always has.
TEST(OddMeterGrid, BarsAndBeatsFollowTheBeatUnit) {
	Instruments world;
	Grid grid(world, "7/8");
	const int32_t z = grid.z; // A sixteenth
	const auto shows = [&](int32_t pos, bool countFromOne) {
		instrumentClipView.displayNumberOfBarsAndBeats(pos, z, countFromOne, "FAR");
		return firmware_host::popupTextShown();
	};
	STRCMP_EQUAL("2 : 1 : 2", shows(15 * z, true).c_str());
	STRCMP_EQUAL("1 : 7 : 2", shows(13 * z, true).c_str());
	STRCMP_EQUAL("1 : 3 : 0", shows(20 * z, false).c_str()); // A length: one bar and three eighths
	world.song->sections[0].timeSignature = signatureOf("7/16");
	STRCMP_EQUAL("2 : 2 : 1", shows(8 * z, true).c_str());
	world.song->sections[0].timeSignature = TimeSignature{};
	STRCMP_EQUAL("2 : 1 : 1", shows(16 * z, true).c_str());
	STRCMP_EQUAL("1 : 1 : 0", shows(20 * z, false).c_str());
}

// Zooming in on bar 2 stays in bar 2.
TEST(OddMeterGrid, ZoomingInKeepsTheBar) {
	Instruments world;
	Grid grid(world, "7/4");
	const int32_t z = grid.z;
	grid.scrollTo(28 * z);
	zoom(1); // In, to the right
	CHECK_EQUAL(static_cast<uint32_t>(z / 2), world.song->xZoom[NAVIGATION_CLIP]);
	CHECK_EQUAL(28 * z, world.song->xScroll[NAVIGATION_CLIP]);
	zoom(-1);
	CHECK_EQUAL(static_cast<uint32_t>(z), world.song->xZoom[NAVIGATION_CLIP]);
	CHECK_EQUAL(28 * z, world.song->xScroll[NAVIGATION_CLIP]);
}

// Going to the clip's end lands on its last bar's last page.
TEST(OddMeterGrid, ScrollToEndLandsOnTheLastBarsPage) {
	Instruments world;
	Grid grid(world, "7/4");
	CHECK_TRUE(instrumentClipView.scrollRightToEndOfLengthIfNecessary(56 * grid.z));
	finishAnimations();
	CHECK_EQUAL(44 * grid.z, world.song->xScroll[NAVIGATION_CLIP]);
}

// A page past the clip's end goes back a page, to one of the bar's.
TEST(OddMeterGrid, ScrollLeftIfTooFarRightGoesBackABarPage) {
	Instruments world;
	Grid grid(world, "7/4");
	grid.scrollTo(28 * grid.z);
	CHECK_TRUE(instrumentClipView.scrollLeftIfTooFarRight(28 * grid.z));
	finishAnimations();
	CHECK_EQUAL(16 * grid.z, world.song->xScroll[NAVIGATION_CLIP]);
}

// Shift and the encoder lengthen a clip ending at the bar a column, past the greyed columns.
TEST(OddMeterGrid, ExtendingLengthFromTheRemainderPage) {
	Instruments world;
	Grid grid(world, "7/4");
	world.synth_clip->loopLength = 28 * grid.z;
	grid.scrollTo(16 * grid.z);
	Buttons::buttonAction(button::SHIFT, true, false);
	instrumentClipView.horizontalEncoderAction(1);
	Buttons::buttonAction(button::SHIFT, false, false);
	finishAnimations();
	CHECK_EQUAL(29 * grid.z, world.synth_clip->loopLength);
}

// 4/4 scrolls as it always has.
TEST(OddMeterGrid, FourFourScrollIsUnchanged) {
	Instruments world;
	Grid grid(world, "4/4");
	CHECK_EQUAL(16 * grid.z, scroll(*world.song, 1));
	CHECK_EQUAL(32 * grid.z, scroll(*world.song, 1));
}

// Cross-screen edit repeats a bar, or the whole bars on a page; in 4/4 a page, as always.
TEST(OddMeterGrid, CrossScreenRepeatsPerBar) {
	Instruments world;
	Grid grid(world, "7/4");
	const int32_t z = grid.z;
	CHECK_EQUAL(static_cast<uint32_t>(28 * z), instrumentClipView.getCrossScreenEditLevel());
	world.song->sections[0].timeSignature = signatureOf("7/4:3+4");
	CHECK_EQUAL(static_cast<uint32_t>(28 * z), instrumentClipView.getCrossScreenEditLevel());
	world.song->sections[0].timeSignature = signatureOf("7/8");
	world.song->xZoom[NAVIGATION_CLIP] = 2 * z;
	CHECK_EQUAL(static_cast<uint32_t>(28 * z),
	            instrumentClipView.getCrossScreenEditLevel()); // two bars of 7/8 on a page of eighths
	world.song->sections[0].timeSignature = TimeSignature{};
	world.song->xZoom[NAVIGATION_CLIP] = z;
	CHECK_EQUAL(static_cast<uint32_t>(16 * z), instrumentClipView.getCrossScreenEditLevel());
}

// The cross-screen button, in a 7/4 clip, sets the clip repeating every bar.
TEST(OddMeterGrid, TheCrossScreenButtonRepeatsEveryBar) {
	Instruments world;
	Grid grid(world, "7/4");
	Buttons::buttonAction(button::CROSS_SCREEN_EDIT, true, false);
	Buttons::buttonAction(button::CROSS_SCREEN_EDIT, false, false);
	CHECK_TRUE(world.synth_clip->wrapEditing);
	CHECK_EQUAL(static_cast<uint32_t>(28 * grid.z), world.synth_clip->wrapEditLevel);
	world.synth_clip->wrapEditing = false;
}

// A note on beat 1, pressed with cross-screen edit on in 7/4, lands on beat 1 of every bar, also in a clip two and a
// half bars long.
TEST(OddMeterGrid, ANoteOnBeatOneRepeatsOnEveryBar) {
	Instruments world;
	Grid grid(world, "7/4");
	const int32_t z = grid.z;
	world.synth_clip->loopLength = 70 * z;
	Buttons::buttonAction(button::CROSS_SCREEN_EDIT, true, false);
	Buttons::buttonAction(button::CROSS_SCREEN_EDIT, false, false);
	instrumentClipView.padAction(0, 3, 127);
	instrumentClipView.padAction(0, 3, 0);
	std::vector<int32_t> positions;
	for (int32_t r = 0; r < world.synth_clip->noteRows.getNumElements(); ++r) {
		NoteRow* row = world.synth_clip->noteRows.getElement(r);
		for (int32_t i = 0; i < row->notes.getNumElements(); ++i) {
			positions.push_back(row->notes.getElement(i)->pos);
		}
	}
	CHECK_TRUE((positions == std::vector<int32_t>{0, 28 * z, 56 * z}));
	world.synth_clip->wrapEditing = false;
}

// The playback handler's own: while it's set, a clip's live position is its last processed one.
extern bool currentlyActioningSwungTickOrResettingPlayPos;

namespace {
std::vector<int32_t> notePositions(InstrumentClip& clip) {
	std::vector<int32_t> positions;
	for (int32_t r = 0; r < clip.noteRows.getNumElements(); ++r) {
		NoteRow* row = clip.noteRows.getElement(r);
		for (int32_t i = 0; i < row->notes.getNumElements(); ++i) {
			positions.push_back(row->notes.getElement(i)->pos);
		}
	}
	std::sort(positions.begin(), positions.end());
	return positions;
}
void pressWhileHolding(std::initializer_list<deluge::hid::Button> held, deluge::hid::Button pressed) {
	for (auto b : held) {
		Buttons::buttonAction(b, true, false);
	}
	Buttons::buttonAction(pressed, true, false);
	Buttons::buttonAction(pressed, false, false);
	for (auto b : held) {
		Buttons::buttonAction(b, false, false);
	}
}
// Shift and the horizontal encoder pressed, already zoomed out to the whole clip: doubles it.
void pressDouble() {
	pressWhileHolding({deluge::hid::button::SHIFT}, deluge::hid::button::X_ENC);
	finishAnimations();
}
} // namespace

// Doubling a 7/4 clip that isn't whole bars long first lengthens it to the next whole bar, leaving the new part empty,
// and the next press doubles it, repeating whole bars.
TEST(OddMeterGrid, DoublingFirstLengthensToAWholeBar) {
	Instruments world;
	Grid grid(world, "7/4");
	const int32_t z = grid.z;
	world.synth_clip->loopLength = 20 * z;
	instrumentClipView.padAction(0, 3, 127);
	instrumentClipView.padAction(0, 3, 0);
	CHECK_TRUE((notePositions(*world.synth_clip) == std::vector<int32_t>{0}));

	world.song->xZoom[NAVIGATION_CLIP] = instrumentClipView.getMaxZoom();
	pressDouble();
	CHECK_EQUAL(28 * z, world.synth_clip->loopLength);
	CHECK_TRUE((notePositions(*world.synth_clip) == std::vector<int32_t>{0}));

	world.song->xZoom[NAVIGATION_CLIP] = instrumentClipView.getMaxZoom();
	pressDouble();
	CHECK_EQUAL(56 * z, world.synth_clip->loopLength);
	CHECK_TRUE((notePositions(*world.synth_clip) == std::vector<int32_t>{0, 28 * z}));
}

// A clip of whole bars doubles straight away, and in 4/4 a clip of part of a bar doubles as it always has.
TEST(OddMeterGrid, WholeBarsAndFourFourDoubleStraightAway) {
	Instruments world;
	Grid grid(world, "7/4");
	const int32_t z = grid.z;
	world.song->xZoom[NAVIGATION_CLIP] = instrumentClipView.getMaxZoom();
	pressDouble();
	CHECK_EQUAL(112 * z, world.synth_clip->loopLength);

	world.song->sections[0].timeSignature = TimeSignature{};
	world.synth_clip->loopLength = 12 * z;
	world.song->xZoom[NAVIGATION_CLIP] = instrumentClipView.getMaxZoom();
	pressDouble();
	CHECK_EQUAL(24 * z, world.synth_clip->loopLength);
}

// Pasting goes onto the page shown, even when the song's scroll, left by another clip, is part way into it.
TEST(OddMeterGrid, PastingOnAMisalignedPageLandsOnTheShownColumns) {
	Instruments world;
	Grid grid(world, "7/4");
	const int32_t z = grid.z;
	grid.scrollTo(16 * z); // Bar 1's remainder page: 16z..28z
	instrumentClipView.padAction(0, 3, 127);
	instrumentClipView.padAction(0, 3, 0);
	pressWhileHolding({button::LEARN}, button::X_ENC); // Copy

	grid.scrollTo(48 * z);                                            // Shows bar 2's remainder page, 44z..56z
	pressWhileHolding({button::LEARN, button::SHIFT}, button::X_ENC); // Paste

	const std::vector<int32_t> pasted = notePositions(*world.synth_clip);
	grid.scrollTo(28 * z); // An empty page: copying it lets go of what was copied
	pressWhileHolding({button::LEARN}, button::X_ENC);
	CHECK_TRUE((pasted == std::vector<int32_t>{16 * z, 44 * z}));
}

// Restarting playback from the current screen starts at the page shown.
TEST(OddMeterGrid, PlayingFromTheScreenStartsAtTheShownPage) {
	Instruments world;
	Grid grid(world, "7/4");
	const int32_t z = grid.z;
	grid.scrollTo(48 * z); // Shows 44z..56z
	const bool midiClock = playbackHandler.midiOutClockEnabled;
	playbackHandler.midiOutClockEnabled = false;
	playbackHandler.setupPlaybackUsingInternalClock(0, false, true, false);
	const int32_t started = static_cast<int32_t>(world.synth_clip->lastProcessedPos);
	playbackHandler.endPlayback();
	playbackHandler.midiOutClockEnabled = midiClock;
	CHECK_EQUAL(44 * z, started);
}

// Recording linearly, the grid follows the playhead onto each page in turn, remainder pages included.
TEST(OddMeterGrid, FollowingARecordingVisitsEveryPage) {
	Instruments world;
	Grid grid(world, "7/4");
	const int32_t z = grid.z;
	InstrumentClip& clip = *world.synth_clip;
	clip.loopLength = 140 * z; // Five bars
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	CHECK(clip.beginLinearRecording(world.stack(memory)->addTimelineCounter(&clip), 0) == Error::NONE);
	clip.armState = ArmState::OFF;
	clip.activeIfNoSolo = true;
	playbackHandler.playbackState = PLAYBACK_CLOCK_INTERNAL_ACTIVE;
	playbackHandler.ticksLeftInCountIn = 0;
	currentlyActioningSwungTickOrResettingPlayPos = true; // The live position is the last processed
	std::vector<int32_t> pages{0};
	for (int32_t i = 0; i < 7; ++i) {
		clip.lastProcessedPos = instrumentClipView.getPosFromSquare(kDisplayWidth); // The playhead reaches the page end
		instrumentClipView.graphicsRoutine();
		finishAnimations();
		pages.push_back(instrumentClipView.getPosFromSquare(0));
	}
	clip.abortRecording();
	instrumentClipView.graphicsRoutine(); // Recording over, the grid goes back to where it was
	finishAnimations();
	currentlyActioningSwungTickOrResettingPlayPos = false;
	playbackHandler.playbackState = 0;
	CHECK_TRUE((pages == std::vector<int32_t>{0, 16 * z, 28 * z, 44 * z, 56 * z, 72 * z, 84 * z, 100 * z}));
}

namespace {
namespace time_signature = deluge::gui::menu_item::time_signature;

// The clip's Time signature menu, on the synth's clip in the instrument clip view.
class Menu {
public:
	explicit Menu(Instruments& world) : world_(world) {
		setRootUILowLevel(&instrumentClipView);
		world.song->setCurrentClip(world.synth_clip);
	}
	~Menu() {
		time_signature::EditTarget::setSection(-1);
		world_.song->setCurrentClip(nullptr);
		firmware_host::showNoUI();
	}
	Menu(const Menu&) = delete;
	Menu& operator=(const Menu&) = delete;

	template <typename Item>
	static void set(Item& item, int32_t value) {
		item.readCurrentValue();
		item.setValue(value);
		item.writeCurrentValue();
	}

private:
	Instruments& world_;
};

} // namespace

// A clip's menu edits what the clip follows: the song by default, changing every clip that follows it, and its section
// once that has its own, changing every clip in it. The clip takes no override either way.
TEST(OddMeterGrid, EditingChangesWhatTheClipFollows) {
	Instruments world;
	Menu menu(world);
	time_signature::followsMenu.readCurrentValue();
	CHECK_EQUAL(time_signature::Follows::SONG, time_signature::followsMenu.getValue());
	Menu::set(time_signature::beatsMenu, 3);
	CHECK_TRUE(world.song->timeSignature == signatureOf("3/4"));
	CHECK_FALSE(world.song->sections[0].timeSignature.has_value());
	CHECK_FALSE(world.synth_clip->timeSignatureOverride.has_value());

	world.song->sections[0].timeSignature = TimeSignature{};
	Menu::set(time_signature::beatsMenu, 7);
	Menu::set(time_signature::unitMenu, 2); // "8"
	CHECK_TRUE(world.song->sections[0].timeSignature == signatureOf("7/8"));
	CHECK_TRUE(world.song->timeSignature == signatureOf("3/4"));
	CHECK_TRUE(world.kit_clip->getEffectiveTimeSignature(*world.song) == signatureOf("7/8"));
	CHECK_FALSE(world.synth_clip->timeSignatureOverride.has_value());

	time_signature::beatsMenu.readCurrentValue();
	CHECK_EQUAL(7, time_signature::beatsMenu.getValue());
	time_signature::unitMenu.readCurrentValue();
	CHECK_EQUAL(2, time_signature::unitMenu.getValue());
	CHECK_EQUAL(1, time_signature::beatsMenu.getMinValue());
	CHECK_EQUAL(32, time_signature::beatsMenu.getMaxValue());
}

// "This clip" copies the section's time signature into the clip, which then changes alone; following the section
// again drops it, and following the song drops the section's too.
TEST(OddMeterGrid, ThisClipCopiesThenDiverges) {
	Instruments world;
	world.song->timeSignature = signatureOf("3/4");
	world.song->sections[0].timeSignature = signatureOf("7/4");
	Menu menu(world);
	time_signature::followsMenu.readCurrentValue();
	CHECK_EQUAL(time_signature::Follows::SECTION, time_signature::followsMenu.getValue());

	Menu::set(time_signature::followsMenu, time_signature::Follows::THIS_CLIP);
	CHECK_TRUE(world.synth_clip->timeSignatureOverride == signatureOf("7/4"));

	Menu::set(time_signature::beatsMenu, 5);
	CHECK_TRUE(world.synth_clip->getEffectiveTimeSignature(*world.song) == signatureOf("5/4"));
	CHECK_TRUE(world.song->sections[0].timeSignature == signatureOf("7/4"));

	Menu::set(time_signature::followsMenu, time_signature::Follows::SECTION);
	CHECK_FALSE(world.synth_clip->timeSignatureOverride.has_value());
	CHECK_TRUE(world.synth_clip->getEffectiveTimeSignature(*world.song) == signatureOf("7/4"));

	Menu::set(time_signature::followsMenu, time_signature::Follows::SONG);
	CHECK_FALSE(world.song->sections[0].timeSignature.has_value());
	CHECK_TRUE(world.kit_clip->getEffectiveTimeSignature(*world.song) == signatureOf("3/4"));
}

// Choosing the section, for a section following the song, starts it as a copy of the song's.
TEST(OddMeterGrid, ChoosingTheSectionCopiesTheSongs) {
	Instruments world;
	world.song->timeSignature = signatureOf("6/8");
	Menu menu(world);
	Menu::set(time_signature::followsMenu, time_signature::Follows::SECTION);
	CHECK_TRUE(world.song->sections[0].timeSignature == signatureOf("6/8"));
	Menu::set(time_signature::beatsMenu, 5);
	CHECK_TRUE(world.song->sections[0].timeSignature == signatureOf("5/8"));
	CHECK_TRUE(world.song->timeSignature == signatureOf("6/8"));
}

// The follow options are the song, the clip's section, counted from 1, and the clip.
TEST(OddMeterGrid, TheFollowOptionNamesTheSection) {
	Instruments world;
	world.synth_clip->section = 2;
	Menu menu(world);
	auto options = time_signature::followsMenu.getOptions();
	CHECK_EQUAL(3, options.size());
	STRCMP_EQUAL("Song", std::string(options[0]).c_str());
	STRCMP_EQUAL("Section 3", std::string(options[1]).c_str());
	world.synth_clip->section = 0;
}

// Changing the beats drops a grouping that no longer adds up to them.
TEST(OddMeterGrid, BeatsDropsGroupingThatNoLongerFits) {
	Instruments world;
	world.song->sections[0].timeSignature = signatureOf("7/4:3+4");
	Menu menu(world);
	Menu::set(time_signature::unitMenu, 2);
	CHECK_TRUE(world.song->sections[0].timeSignature == signatureOf("7/8:3+4"));
	Menu::set(time_signature::beatsMenu, 5);
	CHECK_TRUE(world.song->sections[0].timeSignature == signatureOf("5/8"));
}

// A clip only in the arrangement has no section to follow: it follows the song, or has its own.
TEST(OddMeterGrid, AnArrangementOnlyClipFollowsTheSongOrItsOwn) {
	Instruments world;
	world.song->timeSignature = signatureOf("7/4");
	Menu menu(world);
	world.synth_clip->section = 255;
	CHECK_TRUE(time_signature::followsMenu.isRelevant(nullptr, 0));
	CHECK_EQUAL(2, time_signature::followsMenu.getOptions().size());
	time_signature::followsMenu.readCurrentValue();
	CHECK_EQUAL(0, time_signature::followsMenu.getValue()); // The song

	Menu::set(time_signature::followsMenu, 1); // This clip
	CHECK_TRUE(world.synth_clip->timeSignatureOverride == signatureOf("7/4"));
	Menu::set(time_signature::beatsMenu, 9);
	CHECK_TRUE(world.synth_clip->timeSignatureOverride == signatureOf("9/4"));
	CHECK_TRUE(world.song->timeSignature == signatureOf("7/4"));
	time_signature::followsMenu.readCurrentValue();
	CHECK_EQUAL(1, time_signature::followsMenu.getValue());

	Menu::set(time_signature::followsMenu, 0); // The song
	CHECK_FALSE(world.synth_clip->timeSignatureOverride.has_value());
	world.synth_clip->section = 0;
}

// Layer B's hook: pointed at a section, the items edit that section, whichever clip is current. A section following
// the song shows the song's, and takes its own on its first edit.
TEST(OddMeterGrid, TheLayerBTargetEditsTheSection) {
	Instruments world;
	world.song->timeSignature = signatureOf("3/4");
	Menu menu(world);
	time_signature::EditTarget::setSection(3);
	time_signature::beatsMenu.readCurrentValue();
	CHECK_EQUAL(3, time_signature::beatsMenu.getValue());
	CHECK_FALSE(world.song->sections[3].timeSignature.has_value());
	Menu::set(time_signature::beatsMenu, 9);
	CHECK_TRUE(world.song->sections[3].timeSignature == signatureOf("9/4"));
	CHECK_FALSE(world.song->sections[0].timeSignature.has_value());
	CHECK_TRUE(world.song->timeSignature == signatureOf("3/4"));
	CHECK_FALSE(world.synth_clip->timeSignatureOverride.has_value());
	CHECK_FALSE(time_signature::followsMenu.isRelevant(nullptr, 0));
}

// The song's menu edits the song's time signature, which the clips following it take, whichever is current.
TEST(OddMeterGrid, TheSongsMenuEditsTheSongs) {
	Instruments world;
	world.song->sections[0].timeSignature = signatureOf("7/4");
	world.kit_clip->section = 1;
	Menu::set(time_signature::songBeatsMenu, 5);
	Menu::set(time_signature::songUnitMenu, 2); // "8"
	CHECK_TRUE(world.song->timeSignature == signatureOf("5/8"));
	CHECK_TRUE(world.kit_clip->getEffectiveTimeSignature(*world.song) == signatureOf("5/8"));
	CHECK_TRUE(world.synth_clip->getEffectiveTimeSignature(*world.song) == signatureOf("7/4"));
	world.kit_clip->section = 0;
}
