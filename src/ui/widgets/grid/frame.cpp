#include "ui/widgets/grid/frame.h"

#include "ui/gfx/grid/pad_grid.h"
#include "ui/gfx/grid/palette.h"
#include "ui/gfx/grid/rect.h"
#include "ui/gfx/grid/rgb.h"
#include "ui/widgets/core/frame_context.h"
#include "ui/widgets/core/input.h"
#include "ui/widgets/core/repaint_gate.h"
#include "ui/widgets/core/response.h"
#include <cstdint>
#include <optional>
#include <span>

namespace deluge::ui::widgets::grid {

using gfx::grid::Rect;

GridFrame root_grid_frame(gfx::grid::PadGrid& grid, core::FrameContext& ctx, core::InputMask mask,
                          PadFlashList* flashes, core::RepaintGate* surface_gate, bool covered) {
	// The whole surface, sidebar included: GridDimensions::cols() is main_cols + sidebar_cols and
	// PadGrid addresses that as one range, so the root frame is one 18-wide coordinate space on a
	// Deluge rather than a main area with a sidebar bolted on beside it.
	const gfx::grid::GridDimensions d = grid.dims();
	const Rect all{0, 0, d.cols(), d.rows};
	// Requested == visible at the root: nothing clips the whole surface. `mask` is the caller's
	// lever; regions below it only ever narrow further.
	return GridFrame{{ctx, mask, {}, covered}, grid, all, all, flashes, surface_gate};
}

core::Response GridFrame::pad(int32_t x, int32_t y, RGB colour) {
	const int32_t abs_x = rect.x + x;
	const int32_t abs_y = rect.y + y;
	// Tested against `clip`, not `bounds()`: local coordinates are measured from the *requested*
	// corner, so a region that overhangs its parent paints the part the parent granted and drops
	// the rest. Outside it: paints nothing, reports nothing.
	if (!clip.contains(abs_x, abs_y)) {
		return {};
	}
	// clip is built from the grid's own dimensions and only ever shrinks (region() intersects), so
	// this is in range by construction; the guard is here because the coordinates below are
	// narrowed to uint8_t and a silently wrapped column would paint the wrong pad.
	if (abs_x < 0 || abs_y < 0 || abs_x > 0xFF || abs_y > 0xFF) {
		return {};
	}
	const auto px = static_cast<uint8_t>(abs_x);
	const auto py = static_cast<uint8_t>(abs_y);

	grid.set(px, py, colour); // marks row py dirty, and no-ops if the grid is smaller than clip

	core::Response r;
	for (const core::PadEvent& e : pad_events()) {
		if (e.x != px || e.y != py) {
			continue;
		}
		if (e.pressed) {
			r.pressed = true;
			r.velocity = e.velocity;
		}
		else {
			r.released = true;
		}
	}
	r.held = held_pads().test(px, py);
	return r;
}

void GridFrame::flash(int32_t x, int32_t y, FlashColour colour) {
	const int32_t abs_x = rect.x + x;
	const int32_t abs_y = rect.y + y;
	// The same crop and narrowing guard as pad().
	if (flashes == nullptr || !clip.contains(abs_x, abs_y)) {
		return;
	}
	if (abs_x < 0 || abs_y < 0 || abs_x > 0xFF || abs_y > 0xFF) {
		return;
	}
	(void)flashes->push(PadFlash{static_cast<uint8_t>(abs_x), static_cast<uint8_t>(abs_y), colour});
}

RGB GridFrame::peek(int32_t x, int32_t y) const {
	const int32_t abs_x = rect.x + x;
	const int32_t abs_y = rect.y + y;
	if (!clip.contains(abs_x, abs_y)) { // same crop as pad()
		return gui::colours::black;
	}
	// Same narrowing guard as pad(): clip only ever shrinks from the grid's own dimensions, so
	// this holds by construction, and a wrapped coordinate would read the wrong pad.
	if (abs_x < 0 || abs_y < 0 || abs_x > 0xFF || abs_y > 0xFF) {
		return gui::colours::black;
	}
	const auto px = static_cast<uint8_t>(abs_x);
	const auto py = static_cast<uint8_t>(abs_y);
	if (!grid.in_range(px, py)) {
		return gui::colours::black;
	}
	return grid.at(px, py);
}

std::span<const core::PadEvent> GridFrame::local_events() const {
	// No cache: re-filter ctx.input.pads from scratch every call. O(events), at most a handful per
	// tick, and dropping the cache is what makes a reused buffer (same pointer, same size, new
	// contents) always seen -- see the note on local_events() in frame.h.
	local_count_ = 0;
	for (const core::PadEvent& e : pad_events()) {
		// Filtered by what is visible, translated by the *requested* corner: an event can only
		// arrive on a pad this frame can see, and its local coordinates are the ones `pad()` uses.
		if (!clip.contains(e.x, e.y)) {
			continue;
		}
		if (local_count_ >= kMaxLocalEvents) {
			break; // keep the first kMaxLocalEvents; see the note on local_events()
		}
		local_[local_count_++] = core::PadEvent{
		    .x = static_cast<uint8_t>(e.x - rect.x),
		    .y = static_cast<uint8_t>(e.y - rect.y),
		    .velocity = e.velocity,
		    .pressed = e.pressed,
		};
	}
	return {local_, local_count_};
}

core::Response GridFrame::interact(gfx::grid::Rect local) const {
	core::Response resp;
	// Same clip as first_press_in(): bound the caller's rectangle to what this frame really spans
	// before scanning it. local_events() has already dropped anything outside `clip`, so this only
	// needs to guard direction/degenerate sizes, not re-derive visibility.
	const Rect r = bounds().intersect(local);
	if (r.w <= 0 || r.h <= 0) {
		return resp;
	}
	for (const core::PadEvent& e : local_events()) {
		if (!r.contains(e.x, e.y)) {
			continue;
		}
		// No break -- every matching event in the tick is walked, exactly like pad() walks every
		// match for its one pad (frame.cpp's pad(), above). pressed/released accumulate
		// independently, so both can end up true from two different qualifying events (a press
		// then a release of the same or different pads this tick); velocity is only touched by a
		// press, so it (like pad()'s) ends up holding the *last* press's velocity. index has no
		// SDK counterpart to anchor it, so it follows the same "last write wins" rule as
		// velocity/pressed/released -- it is recomputed on every match, so after the loop it holds
		// the last matching event's position, whichever kind that event was.
		if (e.pressed) {
			resp.pressed = true;
			resp.velocity = e.velocity;
		}
		else {
			resp.released = true;
		}
		resp.index = static_cast<int16_t>((int32_t(e.y) - local.y) * local.w + (int32_t(e.x) - local.x));
	}
	// held is a level, not an edge, and is independent of which (if any) event was first: any pad
	// inside `local` that is down right now makes this true. Scoped to visible(), the same gate
	// pad() applies before it will read held_pads() for a single pad -- a pad this frame cannot
	// actually paint was never interactive through it either.
	const Rect held_r = visible().intersect(local);
	for (int32_t y = held_r.y; y < held_r.y + held_r.h && !resp.held; ++y) {
		for (int32_t x = held_r.x; x < held_r.x + held_r.w; ++x) {
			const int32_t abs_x = rect.x + x;
			const int32_t abs_y = rect.y + y;
			if (abs_x < 0 || abs_y < 0 || abs_x > 0xFF || abs_y > 0xFF) {
				continue;
			}
			if (held_pads().test(static_cast<uint8_t>(abs_x), static_cast<uint8_t>(abs_y))) {
				resp.held = true;
				break;
			}
		}
	}
	return resp;
}

std::optional<core::PadEvent> GridFrame::first_press_in(gfx::grid::Rect local) const {
	// Clip to the frame first, so a rectangle hanging off the edge reports only its real part --
	// the same rule `pad()` and `region()` follow.
	const Rect r = bounds().intersect(local);
	if (r.w <= 0 || r.h <= 0) {
		return std::nullopt;
	}
	for (const core::PadEvent& e : local_events()) {
		if (e.pressed && r.contains(e.x, e.y)) {
			return e;
		}
	}
	return std::nullopt;
}

} // namespace deluge::ui::widgets::grid
