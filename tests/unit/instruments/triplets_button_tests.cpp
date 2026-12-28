// The triplets button, as the Triplets button community setting has it
// (RuntimeFeatureSettingType::TripletsButtonAction): triplets view only, as it always was, or also latching the sustain
// of the shown clip's synth, as a sustain pedal (CC 64) does. Triplets + Latch latches with Shift held, and Latch +
// Triplets on a plain press, when the button's LED shows the latch. Each test presses the button as the hardware does
// (Buttons::buttonAction()).
#include "CppUTest/TestHarness.h"
#include "firmware_host.h"
#include "gui/ui/keyboard/keyboard_screen.h"
#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/session_view.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "hid/led/indicator_leds.h"
#include "instruments.h"
#include "model/settings/runtime_feature_settings.h"
#include "processing/engines/audio_engine.h"
#include "storage/flash_storage.h"
#include <array>

// Which LEDs are on, which indicator_leds.cpp keeps without declaring.
namespace indicator_leds {
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables,cppcoreguidelines-avoid-c-arrays)
extern bool ledStates[NUM_LED_COLS * NUM_LED_ROWS];
} // namespace indicator_leds

TEST_GROUP(TripletsButtonTests){};

namespace {
using enum RuntimeFeatureStateTripletsButton;

// A song with the instruments, its synth's clip shown in the given view, and the button doing what the setting says.
class TripletsButton {
public:
	Instruments world;

	explicit TripletsButton(RuntimeFeatureStateTripletsButton action, RootUI* ui = &instrumentClipView,
	                        InstrumentClip* (*choose)(Instruments&) = nullptr)
	    : saved_(runtimeFeatureSettings.get(RuntimeFeatureSettingType::TripletsButtonAction)) {
		runtimeFeatureSettings.set(RuntimeFeatureSettingType::TripletsButtonAction, static_cast<uint32_t>(action));
		world.song->setCurrentClip(choose != nullptr ? choose(world) : world.synth_clip);
		world.song->tripletsOn = false;
		deluge::gui::changeRootUI(ui);
	}
	TripletsButton(TripletsButton const&) = delete;
	TripletsButton& operator=(TripletsButton const&) = delete;
	TripletsButton(TripletsButton&&) = delete;
	TripletsButton& operator=(TripletsButton&&) = delete;
	~TripletsButton() {
		runtimeFeatureSettings.set(RuntimeFeatureSettingType::TripletsButtonAction, saved_);
		world.song->setCurrentClip(nullptr);
		firmware_host::showNoUI();
	}

	// A short press: shorter than the hold press time, as sticky shift tells them apart
	static void press(bool shift = false) {
		down(shift);
		up(shift);
	}
	// A long press, as long as the hold press time
	static void hold(bool shift = false) {
		down(shift);
		AudioEngine::audioSampleTimer += FlashStorage::holdTime;
		up(shift);
	}
	static void down(bool shift = false) {
		if (shift) {
			Buttons::buttonAction(deluge::hid::button::SHIFT, true, false);
		}
		Buttons::buttonAction(deluge::hid::button::TRIPLETS, true, false);
	}
	// Shift goes before the button, as a hand lets go of both
	static void up(bool shift = false) {
		if (shift) {
			Buttons::buttonAction(deluge::hid::button::SHIFT, false, false);
		}
		Buttons::buttonAction(deluge::hid::button::TRIPLETS, false, false);
	}

	[[nodiscard]] static bool led() { return indicator_leds::ledStates[static_cast<int32_t>(IndicatorLED::TRIPLETS)]; }
	[[nodiscard]] bool latched() const { return world.synth->sustainPedalDown; }
	[[nodiscard]] bool triplets() const { return world.song->tripletsOn; }

	// A sustain pedal on the synth's MIDI input, as the tests of the pedal press it.
	void pedal(bool down) {
		bool thru = false;
		std::array<char, MODEL_STACK_MAX_SIZE> stack_memory{};
		world.synth->receivedCC(world.stack(stack_memory)->addTimelineCounter(world.synth_clip), world.cable,
		                        MIDIMatchType::CHANNEL, 0, 64, down ? 127 : 0, &thru);
	}

private:
	uint32_t saved_;
};
} // namespace

// As the setting starts, the button is the triplets button it always was, with Shift held too, and never latches.
TEST(TripletsButtonTests, AsTheSettingStartsTheButtonOnlyTogglesTripletsView) {
	TripletsButton button(Triplets);
	TripletsButton::press();
	CHECK(button.triplets());
	CHECK(TripletsButton::led());
	TripletsButton::press(true);
	CHECK_FALSE(button.triplets());
	CHECK_FALSE(TripletsButton::led());
	CHECK_FALSE(button.latched());
}

// Triplets + Latch: a plain press toggles triplets view, and one with Shift held latches the synth's sustain and lets
// it go, leaving triplets view alone. The LED shows triplets view.
TEST(TripletsButtonTests, TripletsPlusLatchLatchesTheSynthsSustainWithShift) {
	TripletsButton button(TripletsThenLatch);
	TripletsButton::press(true);
	CHECK(button.latched());
	CHECK_FALSE(button.triplets());
	CHECK_FALSE(TripletsButton::led());
	TripletsButton::press();
	CHECK(button.triplets());
	CHECK(button.latched());
	CHECK(TripletsButton::led());
	TripletsButton::press(true);
	CHECK_FALSE(button.latched());
	CHECK(button.triplets());
}

// Latch + Triplets: a plain press latches the synth's sustain and lets it go, and one with Shift held toggles triplets
// view. The LED shows the latch.
TEST(TripletsButtonTests, LatchPlusTripletsLatchesOnAPlainPressAndItsLEDShowsTheLatch) {
	TripletsButton button(LatchThenTriplets);
	CHECK_FALSE(TripletsButton::led());
	TripletsButton::press();
	CHECK(button.latched());
	CHECK_FALSE(button.triplets());
	CHECK(TripletsButton::led());
	TripletsButton::press(true);
	CHECK(button.triplets());
	CHECK(button.latched());
	CHECK(TripletsButton::led());
	TripletsButton::press();
	CHECK_FALSE(button.latched());
	CHECK(button.triplets());
	CHECK_FALSE(TripletsButton::led());
}

// A short press latches and leaves the sustain latched, as a short press of sticky shift sticks it, and one more lets
// go. A long press latches only while it's held, and lets go as it's released. Latched already, a long press leaves it
// latched, as sticky shift stays stuck.
TEST(TripletsButtonTests, ALongPressLatchesOnlyWhileItsHeld) {
	for (auto action : {LatchThenTriplets, TripletsThenLatch}) {
		const bool shift = action == TripletsThenLatch;
		TripletsButton button(action);
		TripletsButton::down(shift);
		CHECK(button.latched());
		AudioEngine::audioSampleTimer += FlashStorage::holdTime;
		TripletsButton::up(shift);
		CHECK_FALSE(button.latched());
		CHECK_FALSE(button.triplets());

		TripletsButton::press(shift);
		CHECK(button.latched());
		TripletsButton::hold(shift);
		CHECK(button.latched());
		TripletsButton::press(shift);
		CHECK_FALSE(button.latched());
		CHECK_FALSE(button.triplets());
	}
}

// The LED of Latch + Triplets is on while a long press holds the latch, and goes off as it lets go.
TEST(TripletsButtonTests, TheLEDShowsALongPresssLatchWhileItsHeld) {
	TripletsButton button(LatchThenTriplets);
	TripletsButton::down();
	CHECK(TripletsButton::led());
	AudioEngine::audioSampleTimer += FlashStorage::holdTime;
	TripletsButton::up();
	CHECK_FALSE(TripletsButton::led());
}

// The latch is the synth's sustain pedal, so a pedal on its MIDI input lets go of what the button latched, and the
// button lets go of what the pedal holds. The LED follows either.
TEST(TripletsButtonTests, TheLatchIsTheSynthsSustainPedal) {
	TripletsButton button(LatchThenTriplets);
	button.pedal(true);
	CHECK(button.latched());
	CHECK(TripletsButton::led());
	TripletsButton::press();
	CHECK_FALSE(button.latched());
	CHECK_FALSE(TripletsButton::led());
	TripletsButton::press();
	button.pedal(false);
	CHECK_FALSE(button.latched());
	CHECK_FALSE(TripletsButton::led());
}

// The keyboard view has no triplets view, but the button latches there as in the clip view, where a synth is played
// live: with Shift held for Triplets + Latch, and on a plain press for Latch + Triplets. Otherwise it does nothing
// there, as before.
TEST(TripletsButtonTests, TheButtonLatchesInTheKeyboardView) {
	{
		TripletsButton button(LatchThenTriplets, &keyboardScreen);
		TripletsButton::press();
		CHECK(button.latched());
		CHECK(TripletsButton::led());
		TripletsButton::press(true);
		CHECK_FALSE(button.triplets());
		CHECK(button.latched());
		TripletsButton::press();
		CHECK_FALSE(button.latched());
		CHECK_FALSE(TripletsButton::led());
	}
	{
		TripletsButton button(TripletsThenLatch, &keyboardScreen);
		TripletsButton::press();
		CHECK_FALSE(button.latched());
		CHECK_FALSE(button.triplets());
		TripletsButton::press(true);
		CHECK(button.latched());
		TripletsButton::press(true);
		CHECK_FALSE(button.latched());
	}
}

// Only a synth has a sustain to latch: shown a kit's clip, a latching press leaves every sound as it was, and the LED
// off.
TEST(TripletsButtonTests, ALatchingPressShownAKitLatchesNothing) {
	TripletsButton button(LatchThenTriplets, &instrumentClipView, [](Instruments& w) { return w.kit_clip; });
	TripletsButton::press();
	CHECK_FALSE(button.latched());
	CHECK_FALSE(button.world.drum->sustainPedalDown);
	CHECK_FALSE(button.triplets());
	CHECK_FALSE(TripletsButton::led());
}

// Song view shows no clip to latch, so there the button stays the triplets button whatever the setting.
TEST(TripletsButtonTests, InSongViewTheButtonStaysTheTripletsButton) {
	TripletsButton button(LatchThenTriplets, &sessionView);
	TripletsButton::press();
	CHECK_FALSE(button.latched());
}
