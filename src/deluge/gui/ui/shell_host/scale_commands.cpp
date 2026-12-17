/// @file
/// @brief SCALE's commands on an instrument clip: the model's Edits with the device hooks they tell.

#include "gui/ui/shell_host/scale_commands.h"

#include "definitions_cxx.hpp"
#include "gui/ui/root_ui.h"
#include "gui/ui/ui.h"
#include "gui/ui_timer_manager.h"
#include "io/midi/device_specific/specific_midi_device.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/instrument_clip_minder.h"
#include "model/clip/scale_mode.h"
#include "model/edits/change_scale.h"
#include "model/edits/scale_change_request.h"
#include "model/song/song.h"
#include <cstdint>
#include <optional>

namespace deluge::gui::shell_host::scale_commands {

int32_t default_root() {
	InstrumentClipMinder::defaultRootNote = static_cast<int16_t>(currentSong->project.scale.key.root);
	return InstrumentClipMinder::defaultRootNote;
}

bool refused(const InstrumentClip& clip) {
	return model::scale_mode_refused(clip);
}

int32_t enter(InstrumentClip& clip, Song& song, std::optional<uint8_t> pad_row) {
	uiTimerManager.unsetTimer(TimerName::DEFAULT_ROOT_NOTE);
	if (pad_row) {
		return model::enter_scale_mode(clip, song, clip.getYNoteFromYDisplay(*pad_row, &song), int32_t{*pad_row});
	}
	return model::enter_scale_mode(clip, song, default_root(), std::nullopt);
}

void entered() {
	iterateAndCallSpecificDeviceHook(SpecificDeviceHook::HOOK_ON_ENTER_SCALE_MODE);
}

int32_t exit(InstrumentClip& clip, Song& song) {
	const int32_t adjust = model::exit_scale_mode(clip, song);
	iterateAndCallSpecificDeviceHook(SpecificDeviceHook::HOOK_ON_EXIT_SCALE_MODE);
	return adjust;
}

void root_from_row(InstrumentClip& clip, Song& song, uint8_t y) {
	const int32_t root = clip.getYNoteFromYVisual(y + clip.yScroll, &song);
	(void)model::change_root_note(clip, song, root, y);
	iterateAndCallSpecificDeviceHook(SpecificDeviceHook::HOOK_ON_CHANGE_ROOT_NOTE);
}

void learn(Song& song) {
	(void)deluge::edits::change_scale(song, deluge::edits::scale::LearnUserScale{});
	iterateAndCallSpecificDeviceHook(SpecificDeviceHook::HOOK_ON_CHANGE_SCALE);
}

void flash_root() {
	(void)default_root();
	// The flash's timer toggles it from here on; it starts lit.
	InstrumentClipMinder::flashDefaultRootNoteOn = true;
	uiNeedsRendering(getRootUI(), 0, 0xFFFFFFFF);
	uiTimerManager.setTimer(TimerName::DEFAULT_ROOT_NOTE, kFlashTime);
	iterateAndCallSpecificDeviceHook(SpecificDeviceHook::HOOK_ON_CHANGE_SCALE);
}

void toggle_root_flash() {
	InstrumentClipMinder::flashDefaultRootNoteOn = !InstrumentClipMinder::flashDefaultRootNoteOn;
	// The automation view can be the root while the flash runs
	uiNeedsRendering(getRootUI(), 0, 0xFFFFFFFF);
	uiTimerManager.setTimer(TimerName::DEFAULT_ROOT_NOTE, kFlashTime);
}

} // namespace deluge::gui::shell_host::scale_commands
