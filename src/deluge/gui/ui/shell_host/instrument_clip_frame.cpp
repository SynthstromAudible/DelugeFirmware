/// @file
/// @brief The instrument clip view's transition frame: its pads, its sidebar where the use takes it, and the rows just
///        off its screen, drawn from the instrument clip scene's image.

#include "gui/ui/shell_host/clip_frames.h"

#include "definitions_cxx.hpp"
#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_root.h"
#include "hid/led/pad_leds.h"
#include "model/clip/instrument_clip.h"
#include "model/song/song.h"
#include "project/clip_address.h"

namespace deluge::gui::shell_host {

ClipFrame instrument_clip_frame(project::ClipAddress /*clip*/, FrameUse use) {
	if (const ::InstrumentClip* const clip = getCurrentInstrumentClip(); clip != nullptr) {
		// The off-screen rows of a going back come from the view only while it is the UI the user sees
		const bool seen = instrumentClipIs(getCurrentUI());
		switch (use) {
		case FrameUse::EXPLODE:
			instrumentClipTransitionImage(*clip, {.pads = true, .off_screen = true});
			break;
		case FrameUse::EXPAND:
			instrumentClipTransitionImage(*clip, {.pads = true, .sidebar = true, .off_screen = true});
			break;
		case FrameUse::COLLAPSE:
			instrumentClipTransitionImage(*clip, {.pads = true, .sidebar = true, .off_screen = seen});
			break;
		case FrameUse::IMPLODE:
			copy_image_into_store();
			instrumentClipTransitionImage(*clip, {.off_screen = seen});
			break;
		}
	}
	return {.destination = ClipDestination::INSTRUMENT_CLIP, .window = clip_time_window()};
}

} // namespace deluge::gui::shell_host
