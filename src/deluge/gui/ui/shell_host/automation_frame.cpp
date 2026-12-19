/// @file
/// @brief The automation view's transition frame: its pads in the clip's context, the clip's sidebar where the use
///        takes it, and the instrument clip's rows just off the screen (none for an audio clip).

#include "board_layout.hpp"
#include "gui/ui/shell_host/clip_frames.h"

#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "gui/ui/ui.h"
#include "gui/views/audio_clip_sidebar.h"
#include "gui/views/automation_root.h"
#include "gui/views/instrument_clip_root.h"
#include "hid/led/pad_leds.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/song/song.h"
#include "project/clip_address.h"
#include "ui/scenes/bind/ports/root_views.h"
import std.compat;

import deluge.ui.gfx.color;

using deluge::ui::gfx::Color;

namespace deluge::gui::shell_host {
namespace {

/// @brief The automation view in the clip's context: an open draws the store before the view opens, which would
///        otherwise draw the arranger's automation left from its last visit.
void clip_context() {
	automation_context_from(deluge::ui::scenes::bind::AutomationEntry::From::CLIP);
}

/// @brief Store rows 0 and 9: an instrument clip's rows just off the screen, which the automation view's animations
///        share with the instrument clip view's; cleared for an audio clip.
void off_screen_rows(const ::Clip& clip) {
	if (clip.type == ClipType::INSTRUMENT) {
		instrumentClipTransitionImage(static_cast<const ::InstrumentClip&>(clip), {.off_screen = true});
	}
	else {
		PadLEDs::clearTransitionStoreOffScreenRows();
	}
}

/// @brief The clip's sidebar for its kind in the screen's store rows: an instrument clip's mute and audition columns
///        from the instrument clip scene's image, or the audio clip's into @p image (occupancy @p occupancy).
void clip_sidebar(::Clip& clip, Color (*image)[kDisplayWidth + kSideBarWidth],
                  uint8_t (*occupancy)[kDisplayWidth + kSideBarWidth]) {
	if (clip.type == ClipType::INSTRUMENT) {
		instrumentClipTransitionImage(static_cast<const ::InstrumentClip&>(clip), {.sidebar = true});
	}
	else {
		(void)renderAudioClipSidebar(0xFFFFFFFF, image, occupancy);
	}
}

} // namespace

ClipFrame automation_frame(project::ClipAddress /*clip*/, FrameUse use) {
	::Clip& clip = *getCurrentClip();
	Color(*const image)[kDisplayWidth + kSideBarWidth] = &PadLEDs::imageStore[1];
	uint8_t (*const occupancy)[kDisplayWidth + kSideBarWidth] = &PadLEDs::occupancyMaskStore[1];
	switch (use) {
	case FrameUse::EXPLODE:
		clip_context();
		automation_transition_pads(image, occupancy);
		off_screen_rows(clip);
		break;
	case FrameUse::EXPAND:
		clip_context();
		automation_transition_pads(image, occupancy);
		clip_sidebar(clip, image, occupancy);
		off_screen_rows(clip);
		break;
	case FrameUse::COLLAPSE:
		automation_transition_pads(image, occupancy);
		clip_sidebar(clip, image, occupancy);
		off_screen_rows(clip);
		break;
	case FrameUse::IMPLODE:
		copy_image_into_store();
		// The off-screen rows come from the view only while it is the UI the user sees.
		if (clip.type == ClipType::INSTRUMENT && automation_is(getCurrentUI())) {
			off_screen_rows(clip);
		}
		break;
	}
	return {.destination = ClipDestination::AUTOMATION, .window = clip_time_window()};
}

} // namespace deluge::gui::shell_host
