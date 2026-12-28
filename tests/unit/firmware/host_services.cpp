// What the instrument tests give the firmware of their own: the display it shows errors on, which keeps an error for
// the test to read and fails on anything else, the C entry to the parameter tests' allocator, and the failure a
// stand-in for unbuilt firmware reports (unbuilt.h).
#include "CppUTest/TestHarness.h"
#include "firmware_host.h"
#include "gui/l10n/l10n.h"
#include "gui/l10n/language.h"
#include "hid/display/display.h"
#include "leak_checks.h"
#include "memory/general_memory_allocator.h"
#include "model/settings/runtime_feature_settings.h"
#include "storage/flash_storage.h"
#include "unbuilt.h"
#include "util/functions.h"
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>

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

// An error, popup or console text the firmware shows, and how many notifications, are kept for the test to read;
// anything else shown fails the test.
namespace {
[[noreturn]] void unexpectedDisplay(char const* what) {
	FAIL(what);
	std::abort();
}
class TestDisplay final : public deluge::hid::Display {
public:
	// The firmware's OLED chooses English as it's made, so its strings, e.g. a knob's parameter name or a menu item's
	// name, can be read (hid/display/oled.h). The firmware points display at its OLED or seven-segment display as it
	// starts (deluge.cpp, which isn't built); the tests point it at theirs.
	TestDisplay() : Display(deluge::hid::DisplayType::OLED) {
		deluge::l10n::chosenLanguage = &deluge::l10n::built_in::english;
		display = this;
	}
	size_t getNumBrowserAndMenuLines() override { unexpectedDisplay("getNumBrowserAndMenuLines"); }
	void displayPopup(char const* newText, int8_t /*numFlashes*/, bool /*alignRight*/, uint8_t /*drawDot*/,
	                  int32_t /*blinkSpeed*/, PopupType type) override {
		show(newText, type);
	}
	void popupText(char const* text, PopupType type) override { show(text, type); }
	void popupTextTemporary(char const* text, PopupType type) override { show(text, type); }
	void cancelPopup() override { popup.reset(); }
	void freezeWithError(char const* text) override { unexpectedDisplay(text); }
	bool isLayerCurrentlyOnTop(NumericLayer* /*layer*/) override { unexpectedDisplay("isLayerCurrentlyOnTop"); }
	void displayError(Error error) override { shown = error; }
	// Changing a clip's output type removes the working animation it may have shown
	// (InstrumentClip::changeOutputType()).
	void removeWorkingAnimation() override {}
	// Loading a preset from the card shows a loading animation while it loads (InstrumentClip::changeOutputType()).
	void displayLoadingAnimationText(char const* /*text*/, bool /*delayed*/, bool /*transparent*/) override {}
	void removeLoadingAnimation() override {}
	bool hasPopup() override { return popup.has_value(); }
	bool hasPopupOfType(PopupType type) override { return popup == type; }
	void consoleText(char const* text) override { console = text; }
	void timerRoutine() override { unexpectedDisplay("timerRoutine"); }
	void displayNotification(std::string_view /*paramTitle*/, std::optional<std::string_view> /*paramValue*/) override {
		++notifications;
	}
	Error shown = Error::NONE;
	int32_t notifications = 0;
	std::string console;
	// The type of the popup showing, if any, and the last popup's text.
	std::optional<PopupType> popup;
	std::string popup_text;

private:
	void show(char const* text, PopupType type) {
		popup = type;
		popup_text = text != nullptr ? text : "";
	}
};
// NOLINTNEXTLINE(bugprone-throwing-static-initialization)
TestDisplay test_display;
} // namespace

void firmware_host::startAsTheFirmwareDoes() {
	functionsInit();
	FlashStorage::resetSettings();
	runtimeFeatureSettings.init();
}

Error& firmware_host::shownError() {
	return test_display.shown;
}
int32_t& firmware_host::notificationsShown() {
	return test_display.notifications;
}
std::string& firmware_host::consoleTextShown() {
	return test_display.console;
}
std::string& firmware_host::popupTextShown() {
	return test_display.popup_text;
}
bool& firmware_host::usbMultitrackSession() {
	static bool multitrack = false;
	return multitrack;
}
bool& firmware_host::voicesStart() {
	static bool start = false;
	return start;
}
