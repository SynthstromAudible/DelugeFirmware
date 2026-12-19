#pragma once

/// @file
/// @brief The gold knobs' indicators as the hardware shows them, read back as levels.
///
/// Legacy's `indicator_leds::setKnobIndicatorLevel`, which keeps its own level shadow, and the shell, which sends what
/// the scenes declare (`services::ModKnobs`, the automation editor's `indicators_shown`), draw the indicators. The
/// hardware sees only segment brightnesses, and a few patterns are sent by more than one level, so an indicator's
/// level is read back from its segments with the writers' own levels settling those.

#include "ui/scenes/automation/automation_scene.h"
#include "ui/scenes/bind/ports/automation_facts.h"
#include "ui/widgets/core/knob_indicator.h"
#include "ui/widgets/core/led_frame.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>

extern "C" const uint8_t* host_script_ring_shadow(uint8_t which);

namespace indicator_leds {
// The gold knobs' indicator levels as legacy's LEDs last set them (`indicator_leds.cpp`), which no header names.
extern uint8_t knobIndicatorLevels[];
extern bool knobIndicatorBipolar[];
} // namespace indicator_leds

namespace deluge::ui::test {

/// @brief A indicator's level and whether it is drawn centred.
struct IndicatorShown {
	int32_t level = 0;
	bool bipolar = false;
};

/// @return Whether knob @p knob's indicator shows @p level, drawn centred for @p bipolar. A indicator nothing has sent
/// yet shows
///         legacy's shadow.
inline bool indicator_sends(size_t knob, uint8_t level, bool bipolar) {
	const uint8_t* sent = host_script_ring_shadow(static_cast<uint8_t>(knob));
	if (sent == nullptr) {
		return level == indicator_leds::knobIndicatorLevels[knob]
		       && bipolar == indicator_leds::knobIndicatorBipolar[knob];
	}
	const widgets::core::KnobIndicator want = widgets::core::knob_indicator_levels(level, bipolar);
	return std::equal(std::begin(want.levels), std::end(want.levels), sent);
}

/// @return What knob @p knob's indicator shows: the level whose segments are the ones sent. Where several levels send
///         the same segments (a unipolar 64 and a bipolar 0 both light the lower two fully), the automation editor's
///         last declared level is taken if it is one of them, then legacy's, then the lowest unipolar one; -1 for
///         segments no level sends.
inline IndicatorShown indicator_shown(size_t knob) {
	if (const std::optional<scenes::bind::KnobIndicators>& declared =
	        scenes::automation::automation_scene().indicators_shown();
	    declared.has_value() && indicator_sends(knob, declared->levels.at(knob), declared->bipolar)) {
		return {.level = declared->levels.at(knob), .bipolar = declared->bipolar};
	}
	const uint8_t legacy = indicator_leds::knobIndicatorLevels[knob];
	const bool legacy_bipolar = indicator_leds::knobIndicatorBipolar[knob];
	if (indicator_sends(knob, legacy, legacy_bipolar)) {
		return {.level = legacy, .bipolar = legacy_bipolar};
	}
	for (const bool bipolar : {false, true}) {
		for (int32_t level = 0; level <= 128; ++level) {
			if (indicator_sends(knob, static_cast<uint8_t>(level), bipolar)) {
				return {.level = level, .bipolar = bipolar};
			}
		}
	}
	return {.level = -1, .bipolar = false};
}

/// @return Knob @p knob's indicator level, as `indicator_shown`.
inline int32_t indicator_level(size_t knob) {
	return indicator_shown(knob).level;
}

} // namespace deluge::ui::test
