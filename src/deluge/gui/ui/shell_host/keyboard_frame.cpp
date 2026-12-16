/// @file
/// @brief The keyboard's transition frame: the keyboard scene's pads, with no rows off its screen.

#include "board_layout.hpp"
#include "gui/ui/shell_host/clip_frames.h"

#include "definitions_cxx.hpp"
#include "gui/views/keyboard_root.h"
#include "hid/led/pad_leds.h"
#include "project/clip_address.h"

#include <cstring>

namespace deluge::gui::shell_host {

ClipFrame keyboard_frame(project::ClipAddress /*clip*/, FrameUse use) {
	constexpr size_t kRowBytes = kDisplayWidth + kSideBarWidth;
	switch (use) {
	case FrameUse::EXPLODE:
		keyboardTransitionPads(&PadLEDs::imageStore[1], &PadLEDs::occupancyMaskStore[1], false);
		// No rows off the keyboard's screen: the explode moves nothing in from above or below.
		std::memset(PadLEDs::occupancyMaskStore[0], 0, kRowBytes);
		std::memset(PadLEDs::occupancyMaskStore[kDisplayHeight + 1], 0, kRowBytes);
		break;
	case FrameUse::EXPAND:
		// The keyboard expands only its visible rows, from store row 0.
		keyboardTransitionPads(PadLEDs::imageStore, PadLEDs::occupancyMaskStore, true);
		break;
	case FrameUse::COLLAPSE:
		// The frame on the LEDs, from store row 0: drawing it again could change a sidebar colour.
		std::memcpy(PadLEDs::imageStore, PadLEDs::image, sizeof(PadLEDs::image));
		std::memcpy(PadLEDs::occupancyMaskStore, PadLEDs::occupancyMask, sizeof(PadLEDs::occupancyMask));
		break;
	case FrameUse::IMPLODE:
		copy_image_into_store();
		break;
	}
	return {.destination = ClipDestination::KEYBOARD, .window = clip_time_window()};
}

} // namespace deluge::gui::shell_host
