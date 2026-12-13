#include "gui/ui/row_colours.h"

#include "gui/views/instrument_clip_view.h"
#include "io/midi/device_specific/specific_midi_device.h"

namespace deluge::gui::ui {

namespace {
uint32_t hook_count = 0;
} // namespace

void row_colours_changed() {
	++hook_count;
	iterateAndCallSpecificDeviceHook(SpecificDeviceHook::HOOK_ON_RECALCULATE_COLOUR);
}

void refresh_legacy_row_colours() {
	instrumentClipView.recalculateColours();
}

uint32_t row_colour_hook_count() {
	return hook_count;
}

} // namespace deluge::gui::ui
