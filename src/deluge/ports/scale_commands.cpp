/// @file
/// @brief SCALE's commands on an instrument clip: the model's Edits with the device hooks they tell.

#include "ports/scale_commands.h"

#include "base/error.h"
#include "io/midi/device_specific/specific_midi_device.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/scale_mode.h"
#include "model/edits/change_scale.h"
#include "model/edits/scale_change_request.h"
#include "model/edits/set_clip_scale_mode.h"
#include "model/song/song.h"
#include "ui/scenes/services/clip_notices.h"
import std.compat;
import deluge.music.core;

namespace deluge::ports::scale_commands {

namespace {
int16_t g_kept_root;
} // namespace

int32_t default_root() {
	g_kept_root = static_cast<int16_t>(currentSong->project.scale.key.root);
	return g_kept_root;
}

int32_t kept_root() {
	return g_kept_root;
}

bool select(music::ScaleChoice scale) {
	if (edits::change_scale(*currentSong, edits::scale::SetPresetScale{scale}) != Error::NONE) {
		ui::scenes::services::show_cant_change_scale();
		return false;
	}
	ui::scenes::services::show_scale_name(scale);
	return true;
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

} // namespace deluge::ports::scale_commands
