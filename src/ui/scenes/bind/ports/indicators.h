#pragma once

/// @file
/// @brief The pads' and buttons' indicators a scene asks the host to change outside its own frames.

#include "project/track_kind.h"

import std;

namespace deluge::ui::scenes::bind {

/// @brief The type and view LEDs a track's type change leaves.
struct OutputTypeLeds {
	std::optional<project::TrackKind> blink; ///< the type whose LED blinks; the other type LEDs go out
	bool keyboard = false;                   ///< KEYBOARD lit
	bool scale = false;                      ///< SCALE lit
	bool cross_screen = false;               ///< CROSS-SCREEN lit
	bool operator==(const OutputTypeLeds&) const = default;
};

/// @brief The host's indicators.
class Indicators {
public:
	virtual ~Indicators() = default;
	/// @brief Clear the tick squares the views' playheads drew, at once.
	virtual void clear_tick_squares() = 0;
	/// @brief Show @p leds at once: the blink as legacy's endless type blink.
	virtual void show_output_type(const OutputTypeLeds& leds) = 0;
};

} // namespace deluge::ui::scenes::bind
