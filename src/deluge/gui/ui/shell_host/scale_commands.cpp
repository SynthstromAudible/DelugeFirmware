/// @file
/// @brief SCALE's commands on an instrument clip: the model's Edits with the device hooks they tell.

#include "gui/ui/shell_host/scale_commands.h"

#include "gui/ui/root_ui.h"
#include "io/midi/device_specific/specific_midi_device.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/instrument_clip_minder.h"
#include "model/clip/scale_mode.h"
#include "model/edits/change_scale.h"
#include "model/edits/scale_change_request.h"
#include "model/edits/set_clip_scale_mode.h"
#include "model/song/song.h"
import std.compat;

namespace deluge::gui::shell_host::scale_commands {

int32_t default_root() {
	InstrumentClipMinder::defaultRootNote = static_cast<int16_t>(currentSong->project.scale.key.root);
	return InstrumentClipMinder::defaultRootNote;
}

bool refused(const InstrumentClip& clip) {
	return model::scale_mode_refused(clip);
}

int32_t enter(InstrumentClip& clip, Song& song, std::optional<uint8_t> pad_row) {
	if (pad_row) {
		return model::enter_scale_mode(clip, song, clip.getYNoteFromYDisplay(*pad_row, &song), int32_t{*pad_row});
	}
	return model::enter_scale_mode(clip, song, default_root(), std::nullopt);
}

void entered() {
	iterateAndCallSpecificDeviceHook(SpecificDeviceHook::HOOK_ON_ENTER_SCALE_MODE, kColoursUnasked);
}

int32_t exit(InstrumentClip& clip, Song& song) {
	const int32_t adjust = edits::leave_scale_mode(song, clip);
	iterateAndCallSpecificDeviceHook(SpecificDeviceHook::HOOK_ON_EXIT_SCALE_MODE, kColoursUnasked);
	return adjust;
}

void root_from_row(InstrumentClip& clip, Song& song, uint8_t y) {
	const int32_t root = clip.getYNoteFromYVisual(y + clip.yScroll, &song);
	(void)model::change_root_note(clip, song, root, y);
	iterateAndCallSpecificDeviceHook(SpecificDeviceHook::HOOK_ON_CHANGE_ROOT_NOTE, kColoursUnasked);
}

void learn(Song& song) {
	(void)deluge::edits::change_scale(song, deluge::edits::scale::LearnUserScale{});
	iterateAndCallSpecificDeviceHook(SpecificDeviceHook::HOOK_ON_CHANGE_SCALE, kColoursUnasked);
}

void hold_root() {
	(void)default_root();
	iterateAndCallSpecificDeviceHook(SpecificDeviceHook::HOOK_ON_CHANGE_SCALE, kColoursUnasked);
}

} // namespace deluge::gui::shell_host::scale_commands
