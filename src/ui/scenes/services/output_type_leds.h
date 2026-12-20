#pragma once

/// @file
/// @brief Which type and view LEDs a track's type change leaves (`View::displayOutputName`'s LED half, as
///        `origin/main:src/deluge/gui/views/view.cpp` sets them when it blinks the type).

#include "project/track_kind.h"
#include "ui/scenes/bind/ports/indicators.h"

import std;

namespace deluge::ui::scenes::services {

/// @brief The clip whose view LEDs follow the type: what an instrument clip shows.
struct OutputTypeClip {
	bool instrument = false;    ///< an instrument clip; otherwise the view LEDs are out
	bool on_keyboard = false;   ///< on the keyboard screen
	bool in_scale_mode = false; ///< in scale mode
	bool kit = false;           ///< its track is a kit
	bool wrap_editing = false;  ///< wraps its edits
};

/// @brief The LEDs for @p type: its LED blinks (none for audio or no type), the others out; KEYBOARD, SCALE and
///        CROSS-SCREEN as @p clip shows them, SCALE never for a kit, all three out with no instrument clip.
[[nodiscard]] bind::OutputTypeLeds output_type_leds(std::optional<project::TrackKind> type,
                                                    std::optional<OutputTypeClip> clip);

} // namespace deluge::ui::scenes::services
