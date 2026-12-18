#include "model/clip/row_colours.h"

#include "io/midi/device_specific/specific_midi_device.h"
import std.compat;

namespace deluge::gui::ui {

namespace {
uint32_t hook_count = 0;
} // namespace

void row_colours_changed() {
	++hook_count;
	iterateAndCallSpecificDeviceHook(SpecificDeviceHook::HOOK_ON_RECALCULATE_COLOUR);
}

uint32_t row_colour_hook_count() {
	return hook_count;
}

} // namespace deluge::gui::ui
