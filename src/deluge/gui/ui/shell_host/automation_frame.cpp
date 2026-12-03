/// @file
/// @brief The automation view's transition frame: its pads in the clip's context, the clip's sidebar where the use
///        takes it, and the instrument clip's rows just off the screen (none for an audio clip).

#include "gui/ui/shell_host/clip_frames.h"

#include "definitions_cxx.hpp"
#include "gui/ui/ui.h"
#include "gui/views/automation_view.h"
#include "gui/views/instrument_clip_view.h"
#include "hid/led/pad_leds.h"
#include "model/clip/clip.h"
#include "model/song/song.h"

#include <cstring>

namespace deluge::gui::shell_host {
namespace {

/// @brief The automation view in the clip's context: an open draws the store before `AutomationView::opened`, which
///        would otherwise draw the arranger's automation left from its last visit.
void clip_context() {
	automationView.onArrangerView = false;
	automationView.navSysId = automationView.getNavSysId();
	automationView.setAutomationParamType();
}

/// @brief Store rows 0 and 9: an instrument clip's rows just off the screen, which the automation view's animations
///        share with the instrument clip view's; cleared for an audio clip.
void off_screen_rows(const ::Clip& clip) {
	if (clip.type == ClipType::INSTRUMENT) {
		instrumentClipView.fillOffScreenImageStores();
	}
	else {
		PadLEDs::clearTransitionStoreOffScreenRows();
	}
}

} // namespace

ClipFrame automation_frame(project::ClipAddress /*clip*/, FrameUse use) {
	::Clip& clip = *getCurrentClip();
	RGB(*const image)[kDisplayWidth + kSideBarWidth] = &PadLEDs::imageStore[1];
	uint8_t(*const occupancy)[kDisplayWidth + kSideBarWidth] = &PadLEDs::occupancyMaskStore[1];
	switch (use) {
	case FrameUse::EXPLODE:
		clip_context();
		if (clip.type == ClipType::INSTRUMENT) {
			instrumentClipView.recalculateColours();
		}
		off_screen_rows(clip);
		automationView.renderMainPads(0xFFFFFFFF, image, occupancy, false);
		break;
	case FrameUse::EXPAND:
		clip_context();
		automationView.renderMainPads(0xFFFFFFFF, image, occupancy, false);
		clip.renderSidebar(0xFFFFFFFF, image, occupancy);
		off_screen_rows(clip);
		break;
	case FrameUse::COLLAPSE:
		automationView.renderMainPads(0xFFFFFFFF, image, occupancy, false);
		clip.renderSidebar(0xFFFFFFFF, image, occupancy);
		off_screen_rows(clip);
		break;
	case FrameUse::IMPLODE:
		std::memcpy(image, PadLEDs::image, sizeof(PadLEDs::image));
		std::memcpy(occupancy, PadLEDs::occupancyMask, sizeof(PadLEDs::occupancyMask));
		// The off-screen rows come from the view only while it is the UI the user sees.
		if (clip.type == ClipType::INSTRUMENT && getCurrentUI() == &automationView) {
			instrumentClipView.fillOffScreenImageStores();
		}
		break;
	}
	return {.destination = ClipDestination::AUTOMATION, .window = clip_time_window()};
}

} // namespace deluge::gui::shell_host
