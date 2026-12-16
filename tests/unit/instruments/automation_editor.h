// What the automation view shows, checked against what it should show: the automation tests change a parameter's value
// and check every place the view renders it (README.md).
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

// The gold knobs' indicator levels, the left knob's first, which indicator_leds.cpp defines without declaring.
namespace indicator_leds {
// NOLINTBEGIN(readability-identifier-naming,cppcoreguidelines-avoid-c-arrays)
extern uint8_t knobIndicatorLevels[];
// NOLINTEND(readability-identifier-naming,cppcoreguidelines-avoid-c-arrays)
} // namespace indicator_leds

// What the automation editor shows wrongly of the parameter it edits, each place it shows it; empty if nothing.
// shown are the pads whose value the display and the gold knobs' indicators show: none, for the parameter's current
// value; one, selected or held, shown at its step's middle; or two, shown from the left one's start to the right one's
// last node in the clip. cursors are the pads pad selection mode's cursor is on. Each of the grid's columns in the
// clip, or the arrangement, shows the value at its middle, dimly if the parameter isn't automated, and each past its
// end is greyed.
std::string misrendered(const std::vector<int32_t>& shown, const std::vector<int32_t>& cursors);

// What the automation editor's display shows wrongly of the name of the parameter it edits, on its top line, shrunk to
// fit (AutomationEditorLayoutModControllable::renderAutomationEditorDisplayOLED()); empty if nothing.
std::string nameMisrendered(const char* name);

// What the automation overview shows wrongly of which parameters are automated: the pads of those automated, and only
// those, are white. automated are the pads, as {x, y}.
std::string overviewMisrendered(const std::vector<std::array<int32_t, 2>>& automated);
