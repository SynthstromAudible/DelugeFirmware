/// @file
/// @brief The audio clip view's transition frame: none of its own, as the waveform's animation draws itself; an
///        implode starts from the image on the LEDs.

#include "gui/ui/shell_host/clip_frames.h"
#include "project/clip_address.h"

namespace deluge::gui::shell_host {

ClipFrame audio_clip_frame(project::ClipAddress /*clip*/, FrameUse use) {
	if (use == FrameUse::IMPLODE) {
		copy_image_into_store();
	}
	return {.destination = ClipDestination::AUDIO_CLIP, .window = clip_time_window(), .pads_drawn = false};
}

} // namespace deluge::gui::shell_host
