#include "ui/widgets/oled/scroll_text.h"

#include "ui/gfx/oled/font.h"
#include "ui/gfx/oled/geometry.h"
#include "ui/widgets/core/metrics.h"
#include "ui/widgets/core/response.h"
#include "ui/widgets/core/state.h"
#include "ui/widgets/oled/frame.h"
#include "ui/widgets/oled/text.h"

#include <algorithm>
#include <cstdint>
#include <string_view>

namespace deluge::ui::widgets::oled {

using gfx::oled::FontId;
using gfx::oled::Rect;
using gfx::oled::scroll_width_px;

core::Response scroll_text(OledFrame& f, Rect rect, std::string_view s, FontId font, core::ScrollText& state,
                           bool allow_motion, bool highlight, int32_t clear_pad_x) {
	const int32_t height = text_height_for(font);
	const int32_t spacing = spacing_x_for(font);
	const int32_t width = scroll_width_px(s, height);

	// The label or its box changed since the last call (or this is the very first call a
	// fresh ScrollText ever sees, since both *_last fields default to 0): treat it as a
	// newly-appeared label.
	const bool changed = state.text_w_last != width || state.rect_w_last != rect.w;
	state.text_w_last = static_cast<uint16_t>(width);
	state.rect_w_last = static_cast<uint16_t>(rect.w);

	if (width <= rect.w) {
		// Fits: not actively scrolling. Reset whenever there's no scrolling to do at all, so a
		// label that shrinks to fit starts clean instead of carrying a stale mid-scroll offset
		// into a render that never scrolls it back.
		state.offset = 0;
		state.dir = 1;
	}
	else if (!allow_motion) {
		// Motion disabled: freeze the label at its start and force the direction forward.
		state.offset = 0;
		state.dir = 1;
	}
	else {
		const uint32_t now = f.now_ms();
		const int32_t max_offset = width - rect.w;
		if (changed) {
			// A freshly-appeared or resized label arms the *first* tick to the same kScrollTime
			// pause used at the ping-pong ends, not an immediate 15/5ms step.
			state.offset = 0;
			state.dir = 1;
			state.next_step_ms = now + core::kScrollTime;
		}
		// Every step due by `now`, each timed from when the one before it was due, not from when a render came to
		// run it: a scene drawn a little late, or more often, moves no step, as legacy's scroller on its own timer
		// did not move. A render more than a pause behind is the label shown again after a while undrawn: it takes
		// one step and carries on from `now`, replaying nothing.
		//
		// Wrap-safe compare, matching RepaintGate (ui/widgets/core/repaint_gate.cpp) and the grid's
		// gesture timing: `now` is a free-running millisecond counter that wraps every ~49.7 days,
		// and a plain `now >= next_step_ms` stalls the scroller for the rest of the epoch when it
		// does. The signed difference is correct across the wrap for any interval < 2^31 ms.
		else {
			if (static_cast<int32_t>(now - state.next_step_ms) >= static_cast<int32_t>(core::kScrollTime)) {
				state.next_step_ms = now;
			}
			while (static_cast<int32_t>(now - state.next_step_ms) >= 0) {
				state.offset = static_cast<int16_t>(state.offset + state.dir);
				if (state.offset <= 0 || state.offset >= max_offset) {
					state.offset = static_cast<int16_t>(std::clamp<int32_t>(state.offset, 0, max_offset));
					state.dir = static_cast<int8_t>(-state.dir);
					state.next_step_ms += core::kScrollTime;
				}
				else {
					state.next_step_ms += state.dir > 0 ? core::kScrollStepForwardMs : core::kScrollStepBackMs;
				}
			}
		}
		// Same reasoning: an unsigned `next_step_ms - now` across a wrap is a ~49-day deadline.
		// The delay is always small and positive here (the loop above ran every step due), so the signed
		// difference is the honest one; clamp at 0 all the same.
		const int32_t delay = static_cast<int32_t>(state.next_step_ms - now);
		f.gate().request_repaint_after(static_cast<uint32_t>(std::max<int32_t>(delay, 0)), now);
	}

	// clear_pad_x widens only the cleared rect; it never touches drawString's own end_x,
	// invertArea's span, or the scroll bounds (see scroll_text.h's doc comment).
	Rect clear_rect = rect;
	clear_rect.w += clear_pad_x;
	f.clear(clear_rect);
	f.glyphs(s, rect.x, rect.y, spacing, height, state.offset, rect.right(), false);
	if (highlight) {
		f.invert(rect);
	}
	return {};
}

bool restart_scroll(core::ScrollText& state, uint32_t now_ms) {
	if (state.text_w_last == 0) {
		return false;
	}
	const bool moved = state.offset != 0 || state.dir != 1;
	state.offset = 0;
	state.dir = 1;
	state.next_step_ms = now_ms + core::kScrollTime;
	return moved;
}

} // namespace deluge::ui::widgets::oled
