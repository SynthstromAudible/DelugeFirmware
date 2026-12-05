// What the instrument tests give the firmware of their own: the display it shows errors on, which keeps an error for
// the test to read and fails on anything else, the C entry to the parameter tests' allocator, and the failure a
// stand-in for unbuilt firmware reports (unbuilt.h).
#include "CppUTest/TestHarness.h"
#include "hid/display/display.h"
#include "memory/general_memory_allocator.h"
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
	void freezeWithError(char const* text) override { unexpectedDisplay(text); }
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
// The firmware points display at its OLED or seven-segment display as it starts (deluge.cpp, which isn't built);
// the tests point it at theirs.
[[maybe_unused]] bool const test_display_shown = (display = &test_display, true);
} // namespace
