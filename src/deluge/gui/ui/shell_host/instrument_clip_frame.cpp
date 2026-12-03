/// @file
/// @brief The instrument clip view's transition frame: its pads, its sidebar where the use takes it, and the rows just
///        off its screen, drawn by the legacy view.

#include "gui/ui/shell_host/clip_frames.h"

#include "definitions_cxx.hpp"
#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_view.h"
#include "hid/led/pad_leds.h"

#include <cstring>

namespace deluge::gui::shell_host {

ClipFrame instrument_clip_frame(project::ClipAddress /*clip*/, FrameUse use) {
	RGB(*const image)[kDisplayWidth + kSideBarWidth] = &PadLEDs::imageStore[1];
	uint8_t(*const occupancy)[kDisplayWidth + kSideBarWidth] = &PadLEDs::occupancyMaskStore[1];
	switch (use) {
	case FrameUse::EXPLODE:
		instrumentClipView.recalculateColours();
		instrumentClipView.renderMainPads(0xFFFFFFFF, image, occupancy, false);
		instrumentClipView.fillOffScreenImageStores();
		break;
	case FrameUse::EXPAND:
		instrumentClipView.recalculateColours();
		instrumentClipView.renderMainPads(0xFFFFFFFF, image, occupancy, false);
		instrumentClipView.renderSidebar(0xFFFFFFFF, image, occupancy);
		instrumentClipView.fillOffScreenImageStores();
		break;
	case FrameUse::COLLAPSE:
		instrumentClipView.renderMainPads(0xFFFFFFFF, image, occupancy, false);
		instrumentClipView.renderSidebar(0xFFFFFFFF, image, occupancy);
		// The off-screen rows come from the view only while it is the UI the user sees.
		if (getCurrentUI() == &instrumentClipView) {
			instrumentClipView.fillOffScreenImageStores();
		}
		break;
	case FrameUse::IMPLODE:
		std::memcpy(image, PadLEDs::image, sizeof(PadLEDs::image));
		std::memcpy(occupancy, PadLEDs::occupancyMask, sizeof(PadLEDs::occupancyMask));
		if (getCurrentUI() == &instrumentClipView) {
			instrumentClipView.fillOffScreenImageStores();
		}
		break;
	}
	return {.destination = ClipDestination::INSTRUMENT_CLIP, .window = clip_time_window()};
}

} // namespace deluge::gui::shell_host
