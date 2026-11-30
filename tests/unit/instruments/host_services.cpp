// What the instrument tests answer for the firmware they don't build. The firmware's instruments, clips, song and
// MIDI input are built whole; everything else they call is a stand-in which fails the test (unbuilt_*.cpp),
// but for the few questions here, which the tests' paths ask and which have one answer on a host with no UI shown,
// no audio running and no SD card.
#include "CppUTest/TestHarness.h"
#include "gui/ui/browser/browser.h"
#include "gui/ui/sound_editor.h"
#include "gui/ui/ui.h"
#include "hid/buttons.h"
#include "hid/display/display.h"
#include "io/midi/midi_engine.h"
#include "memory/general_memory_allocator.h"
#include "model/song/song.h"
#include "processing/engines/audio_engine.h"
#include "unbuilt.h"
#include <cstdio>
#include <cstdlib>

// A firmware function which isn't built was called (unbuilt.h): the test reached code it doesn't cover.
void unbuiltFirmware(std::source_location caller) {
	SimpleString message("Unbuilt firmware function called: ");
	message += caller.function_name();
	std::fputs(message.asCharString(), stderr);
	std::fputc('\n', stderr);
	FAIL(message.asCharString());
	std::abort();
}

// The firmware's allocator isn't built: the parameter tests' one stands in for it (../parameters/mocks/memory.cpp),
// and this is the C entry to it.
extern "C" void* delugeAlloc(unsigned int requiredSize, bool mayUseOnChipRam) {
	return GeneralMemoryAllocator::get().alloc(requiredSize, mayUseOnChipRam, false, nullptr);
}

// The song the firmware works on, which the firmware's start-up file defines.
Song* currentSong = nullptr;

// The MIDI engine itself isn't built, so its settings are their defaults: nothing is learned, MIDI Follow has no
// channels, and takeover is the first mode. The tests set the settings they use.
MidiEngine::MidiEngine() = default;
MidiEngine midiEngine;

// No UI is shown, so there's no current or root UI and no UI mode.
namespace deluge::gui {
uint32_t currentUIMode = 0;
UI* getCurrentUI() {
	return nullptr;
}
RootUI* getRootUI() {
	return nullptr;
}
bool isNoUIModeActive() {
	return true;
}
bool isUIModeActive(uint32_t /*uiMode*/) {
	return false;
}
bool isUIModeActiveExclusively(uint32_t /*uiMode*/) {
	return false;
}
// No UI mode is active, so leaving one changes nothing. An instrument taken out of a song ends its stutter, which
// leaves the stutter's mode.
void exitUIMode(uint32_t /*uiMode*/) {
}
// The file browser lists nothing, so it has no item pointing at an instrument which is being deleted.
void Browser::forgetOutput(Output const* /*output*/) {
}
// Nothing is on the pads to redraw.
void uiNeedsRendering(UI* /*ui*/, uint32_t /*whichMainRows*/, uint32_t /*whichSideRows*/) {
}
bool SoundEditor::inNoteEditor() {
	return false;
}
bool SoundEditor::inNoteRowEditor() {
	return false;
}
} // namespace deluge::gui

// No button is held. Recording automation asks whether shift is, which deletes it instead.
namespace Buttons {
bool isShiftButtonPressed() {
	return false;
}
} // namespace Buttons

// No audio runs and nothing loads from the card, so there's nothing for the firmware to yield to.
namespace AudioEngine {
void routineWithClusterLoading(bool /*mayProcessUserActionsBetween*/) {
}
// The audio log is a debugging aid, off in a release build. Destroying an instrument writes to it.
void logAudioAction(char const* /*string*/, const char* /*file*/, int /*line*/) {
}
} // namespace AudioEngine

// An error the firmware shows is kept for the test to read; anything else shown fails the test.
namespace {
[[noreturn]] void unexpectedDisplay(char const* what) {
	FAIL(what);
	std::abort();
}
class TestDisplay final : public deluge::hid::Display {
public:
	TestDisplay() : Display(deluge::hid::DisplayType::OLED) {}
	size_t getNumBrowserAndMenuLines() override { unexpectedDisplay("getNumBrowserAndMenuLines"); }
	void displayPopup(char const* /*newText*/, int8_t /*numFlashes*/, bool /*alignRight*/, uint8_t /*drawDot*/,
	                  int32_t /*blinkSpeed*/, PopupType /*type*/) override {
		unexpectedDisplay("displayPopup");
	}
	void popupText(char const* /*text*/, PopupType /*type*/) override { unexpectedDisplay("popupText"); }
	void popupTextTemporary(char const* /*text*/, PopupType /*type*/) override {
		unexpectedDisplay("popupTextTemporary");
	}
	void cancelPopup() override { unexpectedDisplay("cancelPopup"); }
	void freezeWithError(char const* /*text*/) override { unexpectedDisplay("freezeWithError"); }
	bool isLayerCurrentlyOnTop(NumericLayer* /*layer*/) override { unexpectedDisplay("isLayerCurrentlyOnTop"); }
	void displayError(Error error) override { shown = error; }
	void removeWorkingAnimation() override { unexpectedDisplay("removeWorkingAnimation"); }
	void displayLoadingAnimationText(char const* /*text*/, bool /*delayed*/, bool /*transparent*/) override {
		unexpectedDisplay("displayLoadingAnimationText");
	}
	void removeLoadingAnimation() override { unexpectedDisplay("removeLoadingAnimation"); }
	bool hasPopup() override { unexpectedDisplay("hasPopup"); }
	bool hasPopupOfType(PopupType /*type*/) override { unexpectedDisplay("hasPopupOfType"); }
	void consoleText(char const* /*text*/) override { unexpectedDisplay("consoleText"); }
	void timerRoutine() override { unexpectedDisplay("timerRoutine"); }
	Error shown = Error::NONE;
};
// NOLINTNEXTLINE(bugprone-throwing-static-initialization)
TestDisplay test_display;
} // namespace
deluge::hid::Display* display = &test_display;
