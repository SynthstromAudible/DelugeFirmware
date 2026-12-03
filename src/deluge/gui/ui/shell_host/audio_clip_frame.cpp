/// @file
/// @brief The audio clip view's transition frame: none of its own, as the waveform's animation draws itself; an
///        implode starts from the image on the LEDs.

#include "gui/ui/shell_host/clip_frames.h"

#include "definitions_cxx.hpp"
#include "hid/led/pad_leds.h"

#include <cstring>

namespace deluge::gui::shell_host {

ClipFrame audio_clip_frame(project::ClipAddress /*clip*/, FrameUse use) {
	if (use == FrameUse::IMPLODE) {
		std::memcpy(PadLEDs::imageStore[1], PadLEDs::image, sizeof(PadLEDs::image));
		std::memcpy(PadLEDs::occupancyMaskStore[1], PadLEDs::occupancyMask, sizeof(PadLEDs::occupancyMask));
	}
	return {.destination = ClipDestination::AUDIO_CLIP, .window = clip_time_window(), .pads_drawn = false};
}

} // namespace deluge::gui::shell_host
