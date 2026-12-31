#pragma once

/// @file
/// @brief Which popup a notice raises: a popup of one type replaces another of the same type, and an owner can cancel
///        its own (`Notice::popup_type`).

import std.compat;

namespace deluge::base::notify {

/// @brief A popup's type, carried as its bare value in `Notice::popup_type`.
enum class PopupType : uint8_t {
	None,
	General,                ///< the default
	Loading,                ///< raised while a file loads
	Probability,            ///< a note's or row's probability being edited
	Iterance,               ///< a note's or row's iterance being edited
	Fill,                   ///< a note's or row's fill being edited
	Swing,                  ///< the swing amount and interval
	Tempo,                  ///< the tempo
	Quantize,               ///< quantize and humanize
	ThresholdRecordingMode, ///< the threshold recording mode
	Notification,           ///< a horizontal menu's value change
};

} // namespace deluge::base::notify
