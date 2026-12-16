#pragma once
/// @file
/// @brief Input to the instrument clip root as the device delivers it: the root queues each pad, button and turn, and
///        the scene takes it on the root's next tick, so a gesture is followed by a tick before its effect is read.

#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/shell_host.h"
#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_root.h"
#include "hid/button.h"

#include <cstdint>

namespace deluge::ui::test::root_input {

/// @brief The root's tick, as the shell's timer runs it after input: the scene takes what was queued, draws, and a
///        press's view or UI change opens over it.
inline void tick() {
	for (int32_t i = 0; i < 3; ++i) {
		(void)instrumentClipRootView().timerCallback();
	}
}

/// @brief Open the instrument clip root on the current clip and tick it once, so the scene holds the clip.
inline void open() {
	changeRootUI(&instrumentClipRootView());
	tick();
}

/// @brief A pad press or release on the root, then the tick that takes it.
inline ActionResult pad(int32_t x, int32_t y, int32_t velocity) {
	const ActionResult result = instrumentClipRootView().padAction(x, y, velocity);
	tick();
	return result;
}

/// @brief A button press or release on the root, then the tick that takes it.
inline ActionResult button(deluge::hid::Button b, bool on) {
	const ActionResult result = instrumentClipRootView().buttonAction(b, on);
	tick();
	return result;
}

/// @brief A vertical turn on the root, then the tick that takes it.
inline ActionResult vertical(int32_t offset) {
	const ActionResult result = instrumentClipRootView().verticalEncoderAction(offset);
	tick();
	return result;
}

/// @brief A horizontal turn on the root, then the tick that takes it.
inline ActionResult horizontal(int32_t offset) {
	const ActionResult result = instrumentClipRootView().horizontalEncoderAction(offset);
	tick();
	return result;
}

} // namespace deluge::ui::test::root_input
