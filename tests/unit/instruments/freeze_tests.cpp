// Scenarios found to freeze or crash the firmware, each with a test of what should happen instead (GESTURE_TESTS.md,
// "Findings"). FREEZE_WITH_ERROR() stops the firmware on a check it fails, showing the check's code; here it fails the
// test which reaches it, naming the code (../firmware/host_services.cpp), and ends the run, so each test is ignored
// until the firmware is fixed: run one with -ri. Once fixed, a test is made a TEST, or moved to its view's tests.
#include "CppUTest/TestHarness.h"
#include "automation_view.h"
#include "controls.h"
#include "gui/ui/ui.h"
#include "gui/views/automation_view.h"
#include "hid/button.h"
#include "instruments.h"
#include <string>

TEST_GROUP(FreezeTests){};

// Found to freeze ---------------------------------------------------------------------------------------------------

// A clip without notes or automation actions no tick until its loop's end, so its live position is its last
// processed one, 0, plus the ticks played since. Shortened to before that position while recording, the live
// position is past its end until the next tick is actioned; a gold knob turned before then records the 0.2 seconds
// it clears there, leaving nodes past the clip's end: "iiii" (AutoParam::homogenizeRegion()). On the device, the turn
// must come within a tick of the shortening.
IGNORE_TEST(FreezeTests, AKnobRecordedJustAfterAPlayingClipIsShortenedPastThePlayheadRecordsWithinTheClip) {
	Instruments world;
	ParamEditor editor(world, world.synth_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ);
	press(button::RECORD);
	release(button::RECORD);
	int32_t shortened = 0;
	{
		Playback playback(world);
		playback.play((136 * kSamplesPerTick) + 100);
		for (int32_t i = 0; i < 6; ++i) {
			shorten(-1);
		}
		shortened = world.synth_clip->loopLength;
		automationView.modEncoderAction(0, 10);
		press(button::RECORD);
		release(button::RECORD);
	}

	LONGS_EQUAL(120, shortened);
	CHECK(editor.automated());
	STRCMP_EQUAL("", editor.nodesMisplaced().c_str());
}
