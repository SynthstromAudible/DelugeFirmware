#include "model/clip/row_colours.h"

#include "io/midi/device_specific/specific_midi_device.h"
import std.compat;

namespace deluge::model {

namespace {
uint32_t hook_count = 0;
} // namespace

void row_colours_changed(bool colours_follow_clip) {
	++hook_count;
	iterateAndCallSpecificDeviceHook(SpecificDeviceHook::HOOK_ON_RECALCULATE_COLOUR, colours_follow_clip);
}

uint32_t row_colour_hook_count() {
	return hook_count;
}

} // namespace deluge::model
