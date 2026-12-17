/// @file
/// @brief `TimelineState` -- see `timeline.h` for what moved here out of legacy's `TimelineView` ->
///        `ClipNavigationTimelineView` -> `ClipView` chain, and what did not.
///
/// @par Transcription rule
///
/// Every body below keeps legacy's **declared types** rather than tidying them, because the
/// conversions those types cause are part of the answer. `int32_t / uint32_t` is an *unsigned*
/// division in C++, and three of the expressions here rely on it -- `newScroll`'s page snap
/// (`TimelineView::horizontalEncoderAction`), `prevBlockStart` and the max-length comparisons
/// (`TimelineView::horizontalEncoderAction`, `ClipNavigationTimelineView::horizontalScrollForLinearRecording`).
/// Rewriting them "cleanly" in one signed type would change results for negative scrolls, which is exactly the eleventh
/// value a spec that agreed on ten would miss. The project builds without `-Wconversion`
/// (`cmake/deluge_common_options.cmake`), so the mixed-type spellings compile as written.
///
/// @par Two things legacy does here that are dead, and are transcribed anyway
///
///   * `horizontalEncoderAction`'s `&& delayHorizontalZoomUntil == 0`
///   (`origin/main:src/deluge/gui/views/timeline_view.cpp`) can never be false:
///     the block above it either returns early or leaves the field
///     zero, and if that block was skipped the field was already zero. Kept as-is so the two sides
///     read the same.
///   * `displayNumberOfBarsAndBeats` (`origin/main:src/deluge/gui/views/timeline_view.cpp`) declares `quantization` and
///   `tooLongText` and
///     **reads neither** -- the body uses `Song::getBarLength()` for the quantum and never mentions
///     the "too long" text. Every one of its five call sites passes both
///     (in `origin/main:src/deluge/gui/views/timeline_view.cpp`, `origin/main:src/deluge/gui/views/clip_view.cpp`,
///     `origin/main:src/deluge/gui/views/audio_clip_view.cpp` (two) and
///     `origin/main:src/deluge/gui/views/arranger_view.cpp`). `bars_and_beats` takes neither; the caller keeps
///     `Song::getBarLength()`, which is the one input that mattered.
///
/// @par A legacy bug, ported rather than fixed
///
/// `ClipView::getTickSquare`'s "stop following and go back" arm compares the *scroll* it is about
/// to restore against the *zoom*: `if (newXScroll != currentSong->xZoom[NAVIGATION_CLIP])`
/// (`origin/main:src/deluge/gui/views/clip_view.cpp`). Every neighbouring line reads `xScroll[NAVIGATION_CLIP]`; this
/// one reads `xZoom`. The effect is that the restore is skipped exactly when the remembered scroll happens to equal the
/// current zoom, and performed when it equals the current scroll (where legacy plainly meant to skip it). `tick_square`
/// reproduces it, because a port whose job is to agree with legacy cannot quietly disagree with it. It is the sixth
/// entry in `src/ui/scenes/README.md`'s "Defects this port found in shipping firmware", and carries a `@warning` on
/// `TimelineState::tick_square` in `timeline.h`. Fixing it means one change against both sides and
/// both spec expectations at once.

#include "ui/scenes/timeline/timeline.h"

#include "base/divide.h"
#include "base/notify/notice_queue.h"
#include "music/note_length.h"
#include "project/timeline_limits.h"
#include "ui/gfx/grid/exp_table.h"
#include "ui/gfx/grid/pad_grid.h"
#include "ui/gfx/grid/tween.h"
#include "ui/scenes/bind/ports/clip_facts.h"
#include "ui/widgets/grid/slides.h"
#include "ui/widgets/oled/detail/int_to_string.h"

#include <algorithm>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace deluge::ui::scenes::timeline {

/// @brief The pad grid's main columns and rows.
constexpr int32_t kMainCols = deluge::ui::gfx::grid::kDelugeGrid.main_cols;

void TimelineState::adopt(const bind::ClipNavigation& navigation) {
	x_scroll = navigation.x_scroll;
	x_zoom = navigation.x_zoom;
	triplets_on = navigation.triplets_on;
	triplets_level = navigation.triplets_level;
}

// --- pure arithmetic --------------------------------------------------------------------------

bool TimelineState::in_triplets_view() const {
	// `TimelineView::inTripletsView` (`origin/main:src/deluge/gui/views/timeline_view.cpp`).
	return supports_triplets && triplets_on;
}

int32_t TimelineState::pos_from_square(int32_t square, int32_t scroll, uint32_t zoom) const {
	// `TimelineView::getPosFromSquare(square, xScroll, xZoom)` (`origin/main:src/deluge/gui/views/timeline_view.cpp`).
	if (in_triplets_view()) {
		// If zoomed in just a normal amount...
		if (zoom < triplets_level) {
			int32_t prevBlockStart = scroll / (triplets_level * 3) * (triplets_level * 3);
			int32_t blockStartRelativeToScroll = (prevBlockStart - scroll) / 3 * 4; // Negative or 0

			int32_t posRelativeToBlock =
			    static_cast<int32_t>(square) * (zoom * 4 / 3) - blockStartRelativeToScroll; // Rel. to block start pos
			uint32_t numBlocksIn = posRelativeToBlock / (triplets_level * 4);

			// These two lines affect the resulting "pos" of cols which are "undefined" so they can
			// be detected as such
			uint32_t numTripletsIn = posRelativeToBlock / triplets_level;
			if (numTripletsIn % 4 == 3) {
				posRelativeToBlock = (numBlocksIn + 1) * triplets_level * 3;
			}
			else {
				posRelativeToBlock -= numBlocksIn * triplets_level;
			}

			return posRelativeToBlock + prevBlockStart;
		}
		if (zoom < triplets_level * 2) {
			return scroll + square * zoom + (square % 2) * triplets_level / 2;
		}
	}

	return scroll + square * zoom;
}

int32_t TimelineState::pos_from_square(int32_t square) const {
	// `TimelineView::getPosFromSquare(square, localScroll)` (`origin/main:src/deluge/gui/views/timeline_view.cpp`),
	// whose `localScroll == -1` default and `getNavSysId()` lookup both resolve to this state's own pair.
	return pos_from_square(square, x_scroll, x_zoom);
}

std::bitset<gfx::grid::kDelugeGrid.main_cols> TimelineState::columns_past(uint32_t length) const {
	constexpr int32_t kColumns = gfx::grid::kDelugeGrid.main_cols;
	std::bitset<kColumns> out;
	// A negative column is a corrupt length's; the grey then covers every column
	for (int32_t x = std::max(square_from_pos(static_cast<int32_t>(length) - 1) + 1, 0); x < kColumns; ++x) {
		out.set(static_cast<size_t>(x));
	}
	return out;
}

int32_t TimelineState::clip_local_scroll(uint32_t length) const {
	const int64_t screen = static_cast<int64_t>(x_zoom) * gfx::grid::kDelugeGrid.main_cols;
	if (screen == 0 || length == 0) {
		return x_scroll;
	}
	const int64_t last_screen = base::trunc_div(static_cast<int64_t>(length) - 1, screen) * screen;
	return static_cast<int32_t>(
	    std::min<uint32_t>(static_cast<uint32_t>(last_screen), static_cast<uint32_t>(x_scroll)));
}

std::bitset<gfx::grid::kDelugeGrid.main_cols> TimelineState::undefined_columns(uint32_t length) const {
	std::bitset<gfx::grid::kDelugeGrid.main_cols> out = columns_past(length);
	if (in_triplets_view()) {
		for (int32_t x = 0; x < gfx::grid::kDelugeGrid.main_cols; ++x) {
			if (!square_defined(x)) {
				out.set(static_cast<size_t>(x));
			}
		}
	}
	return out;
}

SquareEdges TimelineState::square_edges() const {
	SquareEdges edges{};
	for (int32_t x = 0; x < std::ssize(edges); ++x) {
		edges[x] = pos_from_square(x);
	}
	return edges;
}

int32_t TimelineState::square_from_pos(int32_t pos, bool* right_on_square, int32_t scroll, uint32_t zoom) const {
	// `TimelineView::getSquareFromPos(pos, rightOnSquare, xScroll, xZoom)`
	// (`origin/main:src/deluge/gui/views/timeline_view.cpp`).
	int32_t posRelativeToScroll = pos - scroll;

	if (in_triplets_view()) {
		if (zoom < triplets_level) {
			int32_t blockStartPos = scroll / (triplets_level * 3) * (triplets_level * 3);
			int32_t blockStartRelativeToScroll = blockStartPos - scroll; // Will be negative or 0
			int32_t posRelativeToBlockStart = pos - blockStartPos;

			if (right_on_square != nullptr) {
				*right_on_square = (posRelativeToBlockStart % (zoom * 4 / 3) == 0);
			}

			// Keep as separate step, for rounding purposes
			int32_t numBlocksIn = divide_round_negative(posRelativeToBlockStart, triplets_level * 3);

			int32_t semiFinal =
			    posRelativeToBlockStart + blockStartRelativeToScroll * 4 / 3 + numBlocksIn * triplets_level;
			return divide_round_negative(semiFinal, zoom * 4 / 3);
		}
		if (zoom < triplets_level * 2) {
			int32_t posRelativeToTripletsStart = posRelativeToScroll % (triplets_level * 3);
			if (right_on_square != nullptr) {
				*right_on_square = (posRelativeToTripletsStart == 0
				                    || static_cast<uint32_t>(posRelativeToTripletsStart) == triplets_level * 2);
			}

			if (static_cast<uint32_t>(posRelativeToTripletsStart) >= triplets_level * 2) {
				posRelativeToTripletsStart -= triplets_level * 2;
			}
			return divide_round_negative(posRelativeToScroll - posRelativeToTripletsStart, zoom);
		}
	}

	if (right_on_square != nullptr) {
		*right_on_square = (posRelativeToScroll >= 0 && (posRelativeToScroll % zoom) == 0);
	}

	// Have to divide the two things separately before subtracting, otherwise negative results get
	// rounded the wrong way!
	return divide_round_negative(pos - scroll, zoom);
}

int32_t TimelineState::square_from_pos(int32_t pos, bool* right_on_square) const {
	// `TimelineView::getSquareFromPos(pos, rightOnSquare, localScroll)`
	// (`origin/main:src/deluge/gui/views/timeline_view.cpp`).
	return square_from_pos(pos, right_on_square, x_scroll, x_zoom);
}

int32_t TimelineState::square_end_from_pos(int32_t pos) const {
	// `TimelineView::getSquareEndFromPos` (`origin/main:src/deluge/gui/views/timeline_view.cpp`).
	bool rightOnSquare = false;
	int32_t square = square_from_pos(pos, &rightOnSquare);
	if (!rightOnSquare) {
		square++;
	}
	return square;
}

bool TimelineState::square_defined(int32_t square, int32_t scroll, uint32_t zoom) const {
	// `TimelineView::isSquareDefined(square, xScroll, xZoom)` (`origin/main:src/deluge/gui/views/timeline_view.cpp`).
	if (!in_triplets_view()) {
		return true;
	}
	if (zoom > triplets_level) {
		return true;
	}
	return pos_from_square(square + 1, scroll, zoom) > pos_from_square(square, scroll, zoom);
}

bool TimelineState::square_defined(int32_t square) const {
	// `TimelineView::isSquareDefined(square, xScroll)` (`origin/main:src/deluge/gui/views/timeline_view.cpp`), the one
	// legacy's own comment marks "Deprecate this". It differs from the overload above only in
	// where it gets the zoom, which here is the same field either way.
	return square_defined(square, x_scroll, x_zoom);
}

int32_t TimelineState::length_chop_amount(int32_t square) const {
	// `ClipView::getLengthChopAmount` (`origin/main:src/deluge/gui/views/clip_view.cpp`).
	square--; // We want the width of the square before
	while (!square_defined(square)) {
		square--;
	}

	if (in_triplets_view()) {
		if (x_zoom < triplets_level) {
			return x_zoom * 4 / 3;
		}
		if (x_zoom < triplets_level * 2) {
			return x_zoom * 2 / 3 * (((square + 1) % 2) + 1);
		}
	}
	return x_zoom;
}

int32_t TimelineState::length_extend_amount(int32_t square) const {
	// `ClipView::getLengthExtendAmount` (`origin/main:src/deluge/gui/views/clip_view.cpp`). Same body as the chop,
	// minus the initial decrement and searching forwards rather than back.
	while (!square_defined(square)) {
		square++;
	}

	if (in_triplets_view()) {
		if (x_zoom < triplets_level) {
			return x_zoom * 4 / 3;
		}
		if (x_zoom < triplets_level * 2) {
			return x_zoom * 2 / 3 * (((square + 1) % 2) + 1);
		}
	}
	return x_zoom;
}

BarsBeats TimelineState::bars_and_beats(uint32_t number, uint32_t one_bar, bool count_from_one) {
	// `TimelineView::displayNumberOfBarsAndBeats` (`origin/main:src/deluge/gui/views/timeline_view.cpp`), minus its
	// `sprintf` and its popup.
	uint32_t whichBar = number / one_bar;
	uint32_t posWithinBar = number - whichBar * one_bar;
	uint32_t whichBeat = posWithinBar / (one_bar >> 2);
	uint32_t posWithinBeat = posWithinBar - whichBeat * (one_bar >> 2);
	uint32_t whichSubBeat = posWithinBeat / (one_bar >> 4);

	if (count_from_one) {
		whichBar++;
		whichBeat++;
		whichSubBeat++;
	}

	return BarsBeats{whichBar, whichBeat, whichSubBeat};
}

// --- gestures ---------------------------------------------------------------------------------

void TimelineState::stop_following() {
	// `ClipNavigationTimelineView::horizontalEncoderAction`'s first statement
	// (`origin/main:src/deluge/gui/views/clip_navigation_timeline_view.cpp`), which runs on every horizontal turn
	// before the delegate to `TimelineView::horizontalEncoderAction`.
	scroll_before_following = kNotFollowing;
}

void TimelineState::focus_regained() {
	// `ClipNavigationTimelineView::focusRegained`
	// (`origin/main:src/deluge/gui/views/clip_navigation_timeline_view.cpp`), whose whole body is this one line.
	// `ClipView::focusRegained` (`origin/main:src/deluge/gui/views/clip_view.cpp`) calls it first, then clears its
	// shortcut-overview latch and asks for a redraw, which this state does not hold.
	scroll_before_following = kNotFollowing;
}

ZoomOutcome TimelineState::zoom(int32_t offset, uint32_t max_zoom, uint32_t now_ms) {
	// `TimelineView::horizontalEncoderAction`'s zoom arm (`origin/main:src/deluge/gui/views/timeline_view.cpp`). The
	// two enclosing gates -- `isUIModeActive(UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON)` and
	// `isUIModeActiveExclusively(...) || inNoteRowEditor` -- are the scene's, as is the
	// `currentlyScrollableAndZoomable()` refusal one level up (`origin/main:src/deluge/gui/views/clip_view.cpp`).
	//
	// `ClipNavigationTimelineView::horizontalEncoderAction` resets the follow state as its first statement,
	// before all of that, on every horizontal turn, and unconditionally.
	stop_following();

	int32_t oldXZoom = x_zoom;
	int32_t zoomMagnitude = -offset;
	uint32_t newZoom = zoomMagnitude == -1 ? oldXZoom >> 1 : oldXZoom << 1;
	uint32_t clipLengthMaxZoom = max_zoom;

	// When this timer is set, we may need to wait a bit before allowing zooming
	if (delay_zoom_until_ms != 0) {
		// `util::infinite_a_lt_b` (`util/misc.h`), transcribed for the same reason
		// `divide_round_negative` is: this layer may not include `util/`. Wrap-safe on the shell's
		// millisecond clock exactly as legacy's is on `AudioEngine::audioSampleTimer`.
		bool isWithinZoomDelay = static_cast<int32_t>(now_ms - delay_zoom_until_ms) < 0;

		// Prevent further zooming in the delayed direction (see below)
		if (isWithinZoomDelay && (delay_zoom_magnitude == zoomMagnitude)) {
			return ZoomOutcome::Delayed;
		}

		delay_zoom_until_ms = 0;
	}

	// Prevent quickly scrolling past the clip's max zoom level
	if (newZoom == clipLengthMaxZoom && delay_zoom_until_ms == 0) {
		delay_zoom_until_ms = now_ms + kShortPressMs;
		delay_zoom_magnitude = static_cast<int8_t>(zoomMagnitude);
	}

	// Constrain to zoom limits. Note that the delay above was armed BEFORE this refusal, and the zoom arm of
	// legacy's `TimelineView::horizontalEncoderAction` arms it the same way round.
	if ((zoomMagnitude == -1 && oldXZoom <= 3)
	    || (zoomMagnitude == 1
	        && static_cast<uint32_t>(oldXZoom) >= std::min<uint32_t>(clipLengthMaxZoom * 16, project::kMaxZoom))) {
		return ZoomOutcome::Refused;
	}

	x_zoom = newZoom;
	// `newScroll`'s initializer in `TimelineView::horizontalEncoderAction` computes the new scroll and `initiateXZoom`
	// is what actually stores it. The division is unsigned -- see the transcription note at the top of this file.
	int32_t newScroll = x_scroll / (newZoom * kMainCols) * (newZoom * deluge::ui::gfx::grid::kDelugeGrid.main_cols);
	x_scroll = newScroll;
	return ZoomOutcome::Zoomed;
}

bool TimelineState::scroll(int32_t offset, uint32_t max_length) {
	// `TimelineView::horizontalEncoderAction`'s scroll arm (`origin/main:src/deluge/gui/views/timeline_view.cpp`). The
	// gates (the UI-mode `else if` and the shift `if`) are the scene's, and so is `displayScrollPos()` -- which sits
	// outside the `if (newXScroll < getMaxLength() || offset < 0)`, so legacy shows the position even when nothing
	// moved.
	//
	// `ClipNavigationTimelineView::horizontalEncoderAction`'s first statement runs before all of that, on every
	// horizontal turn, and is unconditional.
	stop_following();

	int32_t newXScroll = x_scroll + offset * x_zoom * kMainCols;

	// Make sure we don't scroll too far left
	if (newXScroll < 0) {
		newXScroll = 0;
	}

	// Make sure we don't scroll too far right
	if ((static_cast<uint32_t>(newXScroll) < max_length || offset < 0) && newXScroll != x_scroll) {
		// The state half of `TimelineView::initiateXScroll`.
		x_scroll = newXScroll;
		return true;
	}
	return false;
}

bool TimelineState::zoom_to_max(uint32_t max_zoom, bool in_only) {
	// `TimelineView::zoomToMax` (`origin/main:src/deluge/gui/views/timeline_view.cpp`), with `initiateXZoom`'s scroll
	// store folded in and its animation dropped. `howMuchMoreMagnitude` is not transcribed: its only consumer is
	// `PadLEDs::zoomMagnitude`, which is the animation.
	uint32_t maxZoom = max_zoom;
	uint32_t oldZoom = x_zoom;
	if (maxZoom != oldZoom && (!in_only || maxZoom < oldZoom)) {
		x_zoom = maxZoom;
		int32_t newScroll = x_scroll / (maxZoom * kMainCols) * (maxZoom * deluge::ui::gfx::grid::kDelugeGrid.main_cols);
		x_scroll = newScroll;
		return true;
	}
	return false;
}

bool TimelineState::scroll_right_to_end_of_length_if_necessary(int32_t max_length) {
	// `TimelineView::scrollRightToEndOfLengthIfNecessary` (`origin/main:src/deluge/gui/views/timeline_view.cpp`).
	if (pos_from_square(kMainCols) < max_length) {
		uint32_t displayLength = x_zoom * kMainCols;
		x_scroll = (max_length - 1) / displayLength * displayLength;
		return true;
	}
	return false;
}

bool TimelineState::scroll_left_if_too_far_right(int32_t max_length) {
	// `TimelineView::scrollLeftIfTooFarRight` (`origin/main:src/deluge/gui/views/timeline_view.cpp`).
	if (pos_from_square(0) >= max_length) {
		x_scroll = x_scroll - x_zoom * kMainCols;
		return true;
	}
	return false;
}

bool TimelineState::scroll_for_linear_recording(int32_t new_scroll, uint32_t max_length) {
	// `ClipNavigationTimelineView::horizontalScrollForLinearRecording`
	// (`origin/main:src/deluge/gui/views/clip_navigation_timeline_view.cpp`). Both of legacy's arms (the
	// `initiateXScroll` one and the `else`) store the same scroll; only the animation and the redraw request differ,
	// and neither is this layer's. The `displayScrollPos()` is inside the length guard and outside the arm choice --
	// but it is ALSO inside `if (!display->hasPopup())`, so a true return means "legacy would have CONSIDERED showing
	// the scroll position", not "legacy showed it". A caller that shows one unconditionally will show a popup legacy
	// suppresses.
	if (static_cast<uint32_t>(new_scroll) < max_length) {
		x_scroll = new_scroll;
		return true;
	}
	return false;
}

void TimelineState::toggle_triplets() {
	// `TimelineView::tripletsButtonPressed` (`origin/main:src/deluge/gui/views/timeline_view.cpp`), minus
	// `uiNeedsRendering` and `setTripletsLEDState()`.
	triplets_on = !triplets_on;
	if (triplets_on) {
		triplets_level = x_zoom * 4 / 3;
	}
}

// --- tick square ------------------------------------------------------------------------------

TimelineState::TickSquare TimelineState::tick_square(int32_t live_pos, const TickSquareGates& gates) {
	// `ClipView::getTickSquare` (`origin/main:src/deluge/gui/views/clip_view.cpp`).
	TickSquare out;
	out.square = square_from_pos(live_pos);

	// See if we maybe want to do an auto-scroll
	if (gates.recording_linearly) {
		if (out.square == kMainCols && gates.ui_idle
		    && (gates.clip_unarmed || scroll_before_following != kNotFollowing)) {

			if (scroll_before_following == kNotFollowing) {
				scroll_before_following = x_scroll;
			}

			int32_t newXScroll = x_scroll + x_zoom * kMainCols;
			out.scrolled = scroll_for_linear_recording(newXScroll, gates.max_length);
		}
	}

	// Or if not, cancel following scrolling along, and go back to where we started
	else {
		if (scroll_before_following != kNotFollowing) {
			int32_t newXScroll = scroll_before_following;
			scroll_before_following = kNotFollowing;

			// `ClipView::getTickSquare` compares the restored SCROLL against the ZOOM. That is legacy's
			// comparison, not a transcription slip -- see the note at the top of this file.
			if (newXScroll != static_cast<int32_t>(x_zoom)) {
				out.scrolled = scroll_for_linear_recording(newXScroll, gates.max_length);
			}
		}
	}

	return out;
}

void ask_zoom_slide(widgets::grid::Slides& slides, int32_t before_scroll, uint32_t before_zoom, int32_t after_scroll,
                    uint32_t after_zoom) {
	const auto pin = static_cast<int32_t>(base::trunc_div((int64_t{before_scroll} - int64_t{after_scroll}) << 16,
	                                                      int64_t{after_zoom} - int64_t{before_zoom}));
	slides.ask_zoom(gfx::grid::ZoomParams{
	    .old_zoom = static_cast<int32_t>(before_zoom),
	    .new_zoom = static_cast<int32_t>(after_zoom),
	    .pin_square_from = pin,
	    .pin_square_to = pin,
	    .t = 0,
	});
}

SlideAsked slide_to(widgets::grid::Slides& slides, int32_t before_scroll, uint32_t before_zoom, int32_t after_scroll,
                    uint32_t after_zoom, bool scroll_slides) {
	if (after_zoom != before_zoom) {
		ask_zoom_slide(slides, before_scroll, before_zoom, after_scroll, after_zoom);
		return SlideAsked::Zoom;
	}
	if (after_scroll != before_scroll && scroll_slides) {
		slides.ask_scroll(static_cast<int8_t>(after_scroll > before_scroll ? 1 : -1));
		return SlideAsked::Scroll;
	}
	return SlideAsked::None;
}

void show_zoom_level(uint32_t x_zoom, int32_t input_tick_magnitude) {
	const music::NoteLengthName name =
	    music::note_length_name(music::note_magnitude(x_zoom, input_tick_magnitude), "-notes", true);
	base::notify::Notice n{.kind = base::notify::Notice::Kind::Text, .persistent = true};
	const std::string_view text = name.view();
	const size_t len = std::min(text.size(), sizeof(n.text) - 1);
	n.text[text.copy(n.text, len)] = 0;
	(void)base::notify::notices().push(n);
}

void show_bars_and_beats(uint32_t ticks, bool count_from_one, int32_t input_tick_magnitude) {
	const auto one_bar = static_cast<uint32_t>(gfx::grid::increase_magnitude(96, input_tick_magnitude));
	if (one_bar == 0) {
		return;
	}
	const BarsBeats b = TimelineState::bars_and_beats(ticks, one_bar, count_from_one);
	using widgets::oled::detail::int_text;
	base::notify::notice_text(int_text(static_cast<int32_t>(b.bar)) + " : " + int_text(static_cast<int32_t>(b.beat))
	                          + " : " + int_text(static_cast<int32_t>(b.sub_beat)));
}

} // namespace deluge::ui::scenes::timeline
