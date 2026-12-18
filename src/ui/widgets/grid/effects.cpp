#include "ui/widgets/grid/effects.h"
#include "ui/gfx/grid/rgb.h"
#include "ui/widgets/core/input.h"
#include "ui/widgets/core/state.h"
#include "ui/widgets/grid/frame.h"
import std.compat;

namespace deluge::ui::widgets::grid {

void greyout(GridFrame& f, GreyoutMask mask, int32_t amount) {
	if (mask.cols == 0 && mask.rows == 0) {
		return; // pad_leds.cpp, the `(greyoutRows || greyoutCols)` guard
	}

	const int32_t w = f.bounds().w;
	const int32_t h = f.bounds().h;

	for (int32_t y = 0; y < h; y++) {
		const bool row_hit = y < 32 && (mask.rows & (1u << y)) != 0; // pad_leds.cpp, `greyoutRows & (1 << y)`

		for (int32_t x = 0; x < w; x++) {
			// pad_leds.cpp, `greyoutCols & (1 << (kDisplayWidth + kSideBarWidth - 1 - x))`: the column bits
			// run right to left, so bit 0 is the last column of the frame.
			const int32_t col_bit = w - 1 - x;
			const bool col_hit = col_bit >= 0 && col_bit < 32 && (mask.cols & (1u << col_bit)) != 0;

			if (!row_hit && !col_hit) { // the two masks are ORed, not ANDed
				continue;
			}
			// Read back what has already been painted and re-tint it, as prepareColour does on the
			// way to the hardware. greyOut is non-const, hence the copy.
			RGB current = f.peek(x, y);
			f.pad(x, y, current.greyOut(amount));
		}
	}
}

GestureEvent gesture(GridFrame& f, core::Hold& hold, HoldPolicy policy, int32_t& second_x, int32_t& second_y) {
	const uint32_t now = f.now_ms();
	GestureEvent result = GestureEvent::None;

	// Every event, in order: legacy runs SessionView::padAction once per event
	// (`origin/main:src/deluge/gui/views/session_view.cpp`) and so cannot drop one. Returning early here would lose the
	// rest of the tick outright -- `local_events()` is rebuilt per frame, never replayed. When more than one event
	// produces a result, the last one wins; see the header for why.
	for (const core::PadEvent& e : f.local_events()) {
		if (!hold.held) {
			if (!e.pressed) {
				continue; // a release with nothing tracked: not ours
			}
			// `origin/main:src/deluge/gui/views/session_view.cpp` -- record the pad and the moment.
			hold.held = true;
			hold.hold_reported = false;
			hold.down_ms = now;
			hold.x = e.x;
			hold.y = e.y;
			// qwerty_ui.cpp's one-shot timer, as a repaint deadline.
			f.gate().request_repaint_after(policy.short_press_ms, now);
			continue;
		}

		const bool same_pad = e.x == hold.x && e.y == hold.y;

		if (e.pressed) {
			if (same_pad) {
				continue; // a re-press of the pad already held: legacy has no transition for it
			}
			// `origin/main:src/deluge/gui/views/session_view.cpp` -- "If Clip previously already pressed, clone it to
			// newly-pressed row", which then ends the press (`goto justEndClipPress`).
			second_x = e.x;
			second_y = e.y;
			hold = core::Hold{};
			result = GestureEvent::SecondPad;
			continue;
		}

		if (!same_pad) {
			continue; // a release of some other pad: legacy matches on the pressed coordinates
		}

		// `origin/main:src/deluge/gui/views/session_view.cpp` (short -> act) against
		// `origin/main:src/deluge/gui/views/arranger_view.cpp` (>= -> exit with no action). Unsigned subtraction, so a
		// wrapped `now_ms` still measures the elapsed time.
		const uint32_t elapsed = now - hold.down_ms;
		hold = core::Hold{};
		result = elapsed < policy.short_press_ms ? GestureEvent::Tap : GestureEvent::Release;
	}

	if (result != GestureEvent::None) {
		return result;
	}

	// The deadline armed at press has passed and the pad is still down. Fires once per press --
	// the `hold_reported` latch stands in for the one-shot timer legacy arms in qwerty_ui.cpp.
	if (hold.held && !hold.hold_reported && (now - hold.down_ms) >= policy.short_press_ms) {
		hold.hold_reported = true;
		return GestureEvent::Hold;
	}
	return GestureEvent::None;
}

} // namespace deluge::ui::widgets::grid
