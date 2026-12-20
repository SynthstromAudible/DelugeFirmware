/// @file
/// @brief Which view a clip opens in, its transition frame drawn by that destination's body, and the clip
///        navigation's time window every body answers.

#include "gui/ui/shell_host/clip_frames.h"
#include "board_layout.hpp"
#include "gui/ui/shell_host/song_clip_timeline.h"

#include "definitions_cxx.hpp"
#include "hid/led/pad_leds.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/song/song.h"
#include "project/clip_address.h"
#include "ui/scenes/services/clip_transition.h"
#include "ui/scenes/timeline/timeline.h"

import std.compat;

namespace deluge::gui::shell_host {

ClipDestination clip_destination(project::ClipAddress clip) {
	const ::Clip* const found = currentSong != nullptr ? currentSong->clipForId(clip.clip_id) : nullptr;
	if (found == nullptr) {
		return ClipDestination::INSTRUMENT_CLIP;
	}
	if (found->type == ClipType::INSTRUMENT && static_cast<const ::InstrumentClip*>(found)->onKeyboardScreen) {
		return ClipDestination::KEYBOARD;
	}
	if (found->onAutomationClipView) {
		return ClipDestination::AUTOMATION;
	}
	return found->type == ClipType::AUDIO ? ClipDestination::AUDIO_CLIP : ClipDestination::INSTRUMENT_CLIP;
}

std::optional<ClipFrame> clip_transition_frame(project::ClipAddress clip, FrameUse use) {
	if (currentSong == nullptr) {
		return std::nullopt;
	}
	const ::Clip* const found = currentSong->clipForId(clip.clip_id);
	if (found == nullptr || found != currentSong->getCurrentClip()) {
		return std::nullopt;
	}
	switch (clip_destination(clip)) {
	case ClipDestination::KEYBOARD:
		return keyboard_frame(clip, use);
	case ClipDestination::AUTOMATION:
		return automation_frame(clip, use);
	case ClipDestination::AUDIO_CLIP:
		return audio_clip_frame(clip, use);
	case ClipDestination::INSTRUMENT_CLIP:
		break;
	}
	return instrument_clip_frame(clip, use);
}

void copy_image_into_store() {
	std::memcpy(PadLEDs::imageStore[1], PadLEDs::image, sizeof(PadLEDs::image));
	std::memcpy(PadLEDs::occupancyMaskStore[1], PadLEDs::occupancyMask, sizeof(PadLEDs::occupancyMask));
}

ClipTimeWindow clip_time_window() {
	// The instrument clip view's columns are the clip navigation's: its scroll and zoom, triplets included.
	const deluge::ui::scenes::timeline::TimelineState timeline = song_clip_timeline();
	return {.start = timeline.pos_from_square(0), .end = timeline.pos_from_square(kDisplayWidth)};
}

bool shell_transition_running() {
	return deluge::ui::scenes::services::clip_transition().running();
}

void shell_transition_before_tick(deluge::ui::shell::Shell& shell, uint32_t now_ms) {
	deluge::ui::scenes::services::clip_transition().before_tick(shell, now_ms);
}

void shell_transition_after_tick() {
	deluge::ui::scenes::services::clip_transition().deliver();
}

} // namespace deluge::gui::shell_host
