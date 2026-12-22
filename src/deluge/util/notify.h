#pragma once
// Typed raisers over deluge_base_notify. The library stores plain integers so it stays a leaf;
// this header, in the app layer, knows Error and the engine's `Message` codes. The engine raises codes, never words:
// the UI maps a code to its text when the notice is shown. PopupType (hid/display/display.h) is deliberately NOT
// included here -- that header pulls in l10n.h and more, and this library must stay light. Callers pass
// static_cast<uint8_t>(PopupType::X) instead of a typed overload. A UI caller that raises an l10n string takes
// the overloads of gui/ui/string_notice.h.
#include "base/notify/message.h"
#include "base/notify/notice_queue.h"
#include "definitions_cxx.hpp" // Error
import std.compat;

namespace deluge::base::notify {

/// @brief Raise an error notice.
/// @param e The error to report.
inline void notice(::Error e) {
	notice_error_code(static_cast<int16_t>(e));
}
/// @brief Raise a notice carrying an engine message, which the UI says when it shows the notice.
/// @param m The message.
/// @param k Notice kind (defaults to a popup).
/// @param popup_type Popup type to route it to; 0 = GENERAL.
inline void notice(Message m, Notice::Kind k = Notice::Kind::Text, uint8_t popup_type = 0) {
	notice_string(id_of(m), k, popup_type);
}
/// @brief Raise a notice carrying literal text.
/// @param text The text to show (copied and truncated to Notice::text's capacity).
/// @param k Notice kind (defaults to a popup).
/// @param popup_type Popup type to route it to; 0 = GENERAL.
inline void notice(std::string_view text, Notice::Kind k = Notice::Kind::Text, uint8_t popup_type = 0) {
	notice_text(text, k, popup_type);
}
/// @brief Raise a popup of an engine message; see the base `notice_popup`.
/// @param m          The message.
/// @param popup_type Popup type to route it to; 0 = GENERAL.
/// @param persistent Whether it stays until something takes it down.
/// @return Its token, for an owner that asks whether it is still up.
inline PopupToken notice_popup(Message m, uint8_t popup_type = 0, bool persistent = false) {
	return notice_popup(id_of(m), popup_type, persistent);
}
/// @brief Raise a request to cancel the current popup.
/// @param popup_type Popup type to cancel; 0 = GENERAL.
inline void notice_cancel_popup(uint8_t popup_type = 0) {
	notice_kind(Notice::Kind::CancelPopup, popup_type);
}
/// @brief Raise a request to show the loading/"working" animation with @p word.
/// @param word The word to display alongside the animation.
inline void notice_working(std::string_view word) {
	notice_text(word, Notice::Kind::Working);
}
/// @brief Raise a request to clear the loading/"working" animation.
inline void notice_clear_working() {
	notice_kind(Notice::Kind::ClearWorking);
}

/// @brief The error carried by a Kind::Error notice.
/// @param n The notice; must have kind() == Kind::Error.
/// @return The decoded error.
inline ::Error error_of(const Notice& n) {
	return static_cast<::Error>(n.error_code);
}

} // namespace deluge::base::notify
