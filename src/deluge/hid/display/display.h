#pragma once
#include "base/error.h"
#include "base/notify/message.h"
#include "libdeluge/tier.h"
import std.compat;
import deluge.base.text.number_format;

extern "C" {}

enum class PopupType {
	NONE,
	/// Default popup type, if not specified.
	GENERAL,
	/// Used for popups generated during file loading.
	LOADING,
	/// Popup shown when editing note or row probability.
	PROBABILITY,
	/// Popup shown when editing note or row iterance.
	ITERANCE,
	/// Popup shown when editing note or row fill.
	FILL,
	/// Swing amount and interval
	SWING,
	/// Tempo
	TEMPO,
	/// Quantize and humanize
	QUANTIZE,
	/// Threshold Recording Mode
	THRESHOLD_RECORDING_MODE,
	/// Used for popups in the horizontal menu when changing value
	NOTIFICATION,
	// Note: Add here more popup types
};

namespace deluge::hid {

class Display {
public:
	Display() = default;

	virtual ~Display() = default;

	constexpr virtual size_t getNumBrowserAndMenuLines() = 0;

	virtual void displayPopup(char const* newText, int8_t numFlashes = 3, bool alignRight = false,
	                          uint8_t drawDot = 255, int32_t blinkSpeed = 1, PopupType type = PopupType::GENERAL) = 0;

	virtual void displayPopup(uint8_t val, int8_t numFlashes = 3, bool alignRight = false, uint8_t drawDot = 255,
	                          int32_t blinkSpeed = 1, PopupType type = PopupType::GENERAL) {
		char valStr[4] = {0};
		(void)deluge::base::text::format_int(valStr, val);
		displayPopup(valStr, numFlashes, alignRight, drawDot, blinkSpeed, type);
	}

	virtual void popupText(char const* text, PopupType type = PopupType::GENERAL) = 0;
	virtual void popupTextTemporary(char const* text, PopupType type = PopupType::GENERAL) = 0;

	virtual void cancelPopup() = 0;
	/// @brief Draws the halt screen (`halt_screen.h`) straight to the panel and returns: the halt hook's last step,
	///        from any context, after which the device stops.
	virtual void showHalt(std::uint32_t site, std::span<const std::uint8_t> build_id, DelugeTier context) = 0;
	virtual void displayError(Error error) = 0;

	virtual void removeWorkingAnimation() = 0;

	// Loading animations
	virtual void displayLoadingAnimation() {};
	virtual void displayLoadingAnimationText(char const* text, bool delayed = false, bool transparent = false) = 0;
	virtual void removeLoadingAnimation() = 0;

	virtual void displayNotification(std::string_view paramTitle, std::optional<std::string_view> paramValue) {}

	virtual bool hasPopup() = 0;
	virtual bool hasPopupOfType(PopupType type) = 0;

	virtual void consoleText(char const* text) = 0;

	virtual void timerRoutine() = 0;
};

} // namespace deluge::hid

extern deluge::hid::Display* display;

extern "C" void consoleTextIfAllBootedUp(char const* text);

/// @brief Show the engine message @p message on the console, once the USB hub's start-up period is over.
/// @param message The code the engine raised; the UI says it in the user's language.
void consoleMessageIfAllBootedUp(deluge::base::notify::Message message);
