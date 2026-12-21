/// @file
/// @brief `timeline::TimelineState` as properties: the square/position arithmetic inverts itself, scroll and zoom stay
///        inside their bounds under any gesture sequence, triplets toggle and re-level, and the linear-recording follow
///        remembers and restores the scroll.
///
/// The state is a plain aggregate, so every example drives it directly: no song, display or shell is involved. The
/// expected values come from the grid's own rules (a square is `x_zoom` ticks wide, a page is sixteen squares, a
/// triplet block is four squares for three beats' worth of ticks), not from what the routines return.

#include "ui/scenes/timeline/timeline.h"

#include "project/timeline_limits.h"

#include <cstdint>
#include <initializer_list>

#include "cppspec.hpp"
#include "support/matchers/value_matchers.h"
#include "support/spec_main.h"

using deluge::ui::scenes::timeline::BarsBeats;
using deluge::ui::scenes::timeline::TimelineState;
using deluge::ui::scenes::timeline::ZoomOutcome;

namespace {

constexpr int32_t kCols = 16;

/// @brief A non-triplet state at @p scroll and @p zoom.
TimelineState plain(int32_t scroll, uint32_t zoom) {
	TimelineState s;
	s.x_scroll = scroll;
	s.x_zoom = zoom;
	return s;
}

/// @brief A triplets-view state: the level is what `toggle_triplets` would have set at zoom @p level_zoom.
TimelineState triplets(int32_t scroll, uint32_t zoom, uint32_t level) {
	TimelineState s = plain(scroll, zoom);
	s.supports_triplets = true;
	s.triplets_on = true;
	s.triplets_level = level;
	return s;
}

/// @brief The clip's max zoom for a loop of @p length ticks: the largest zoom at which the loop fits one page.
uint32_t max_zoom_for(uint32_t length) {
	uint32_t z = 3;
	while (z * kCols < length) {
		z <<= 1;
	}
	return z;
}

/// @brief A fixed-seed generator for the gesture walks.
struct Lcg {
	uint32_t state;
	uint32_t next() {
		state = state * 1664525u + 1013904223u;
		return state >> 8;
	}
	uint32_t below(uint32_t n) { return next() % n; }
};

} // namespace

// NOLINTBEGIN(readability-function-cognitive-complexity)
// clang-format off
describe timeline_behaviour_spec_body(
    "scenes/timeline TimelineState behaviour", $ {
	    // ---- squares and positions ----------------------------------------------------------------

	    it(
	        "puts square x at scroll plus x squares of zoom ticks, and reads every column's start back as that column", _ {
		        for (const uint32_t zoom : {3u, 6u, 12u, 48u, 96u}) {
			        for (const int32_t scroll : {0, 16 * 3, 16 * 96 * 2}) {
				        const TimelineState s = plain(scroll, zoom);
				        for (int32_t x = -3; x < kCols + 3; ++x) {
					        const int32_t pos = s.pos_from_square(x);
					        expect(pos).to_equal(scroll + x * static_cast<int32_t>(zoom));
					        bool exact = false;
					        expect(s.square_from_pos(pos, &exact)).to_equal(x);
					        // A square's start is exact only from the scroll onwards: left of the screen the
					        // routine reports a square, not an exact hit.
					        expect(exact).to_equal(x >= 0);
				        }
			        }
		        }
	        });

	    it(
	        "rounds a position inside a square down to that square, including positions left of the scroll", _ {
		        const TimelineState s = plain(96, 12);
		        for (int32_t x = -4; x < kCols; ++x) {
			        const int32_t start = s.pos_from_square(x);
			        for (const int32_t into : {1, 5, 11}) {
				        bool exact = true;
				        expect(s.square_from_pos(start + into, &exact)).to_equal(x);
				        expect(exact).to_be_false();
			        }
		        }
	        });

	    it(
	        "puts a note's end on the square whose start is the first at or after it", _ {
		        const TimelineState s = plain(48, 6);
		        for (int32_t pos = 48; pos < 48 + 20 * 6; ++pos) {
			        const int32_t end_square = s.square_end_from_pos(pos);
			        to_be_at_least(expect(s.pos_from_square(end_square)), pos);
			        expect(s.pos_from_square(end_square - 1)).to_be_less_than(pos);
		        }
	        });

	    it(
	        "grays exactly the columns that start at or after the clip's length", _ {
		        for (const uint32_t length : {24u, 96u, 100u, 768u}) {
			        const TimelineState s = plain(0, 12);
			        const auto past = s.columns_past(length);
			        for (int32_t x = 0; x < kCols; ++x) {
				        expect(past.test(static_cast<size_t>(x))).to_equal(s.pos_from_square(x) >= static_cast<int32_t>(length));
			        }
		        }
	        });

	    it(
	        "holds the scroll of a clip shorter than the view at the start of its last screen", _ {
		        // A 100-tick clip at zoom 3 spans 48-tick screens: its last screen starts at 96.
		        TimelineState s = plain(480, 3);
		        expect(s.clip_local_scroll(100)).to_equal(96);
		        // A scroll already inside the clip is left alone.
		        s.x_scroll = 48;
		        expect(s.clip_local_scroll(100)).to_equal(48);
	        });

	    // ---- triplets view ------------------------------------------------------------------------

	    it(
	        "does not treat a clip as triplets view when the clip kind cannot show triplets", _ {
		        TimelineState s = triplets(0, 4, 8);
		        expect(s.in_triplets_view()).to_be_true();
		        s.supports_triplets = false;
		        expect(s.in_triplets_view()).to_be_false();
		        // Without triplets view the grid is the plain one.
		        expect(s.pos_from_square(5)).to_equal(5 * 4);
		        expect(s.square_defined(3)).to_be_true();
	        });

	    it(
	        "toggles triplets back off, and sets the level to four thirds of the zoom when it switches on", _ {
		        TimelineState s = plain(0, 12);
		        s.supports_triplets = true;
		        s.toggle_triplets();
		        expect(s.triplets_on).to_be_true();
		        expect(static_cast<int32_t>(s.triplets_level)).to_equal(16);
		        s.toggle_triplets();
		        expect(s.triplets_on).to_be_false();
		        s.x_zoom = 24;
		        s.toggle_triplets();
		        expect(static_cast<int32_t>(s.triplets_level)).to_equal(32);
	        });

	    it(
	        "reads every defined triplet column's start back as that column and gives an undefined one no width", _ {
		        // zoom 6 under level 8: each block is four columns, three of them real beats.
		        for (const int32_t scroll : {0, 96}) {
			        const TimelineState s = triplets(scroll, 6, 8);
			        int32_t undefined = 0;
			        for (int32_t x = 0; x < kCols; ++x) {
				        if (s.square_defined(x)) {
					        bool exact = false;
					        expect(s.square_from_pos(s.pos_from_square(x), &exact)).to_equal(x);
					        expect(exact).to_be_true();
				        }
				        else {
					        ++undefined;
					        expect(s.pos_from_square(x + 1)).to_equal(s.pos_from_square(x));
				        }
			        }
			        // One column in every block of four is the gap.
			        expect(undefined).to_equal(kCols / 4);
		        }
	        });

	    it(
	        "keeps triplet positions strictly increasing across the defined columns", _ {
		        for (const uint32_t zoom : {3u, 6u, 12u}) {
			        const TimelineState s = triplets(0, zoom, zoom * 4 / 3);
			        int32_t last = -1;
			        for (int32_t x = 0; x < kCols; ++x) {
				        if (s.square_defined(x)) {
					        expect(s.pos_from_square(x)).to_be_greater_than(last);
					        last = s.pos_from_square(x);
				        }
			        }
		        }
	        });

	    it(
	        "marks the undefined triplet columns as gray alongside the ones past the clip's end", _ {
		        const TimelineState s = triplets(0, 6, 8);
		        const auto gray = s.undefined_columns(100000);
		        for (int32_t x = 0; x < kCols; ++x) {
			        expect(gray.test(static_cast<size_t>(x))).to_equal(!s.square_defined(x));
		        }
		        const auto past = s.undefined_columns(8);
		        expect(past.test(static_cast<size_t>(kCols - 1))).to_be_true();
	        });

	    it(
	        "chops and extends a length by the width of the defined square beside the press", _ {
		        // In the plain grid every square is zoom wide.
		        const TimelineState p = plain(0, 12);
		        for (int32_t x = 1; x < kCols; ++x) {
			        expect(p.length_chop_amount(x)).to_equal(12);
			        expect(p.length_extend_amount(x)).to_equal(12);
		        }
		        // In triplets view the chop is the width of the defined square before, the extend that of the
		        // defined square from the press on.
		        for (const uint32_t zoom : {3u, 6u}) {
			        const TimelineState t = triplets(0, zoom, zoom * 4 / 3 * 2);
			        for (int32_t x = 1; x < kCols; ++x) {
				        int32_t before = x - 1;
				        while (!t.square_defined(before)) {
					        --before;
				        }
				        expect(t.length_chop_amount(x)).to_equal(t.pos_from_square(before + 1) - t.pos_from_square(before));
				        int32_t from = x;
				        while (!t.square_defined(from)) {
					        ++from;
				        }
				        expect(t.length_extend_amount(x)).to_equal(t.pos_from_square(from + 1) - t.pos_from_square(from));
			        }
		        }
	        });

	    // ---- scroll -------------------------------------------------------------------------------

	    it(
	        "scrolls one page of sixteen squares per detent and refuses to run past the clip's end", _ {
		        TimelineState s = plain(0, 6);
		        expect(s.scroll(1, 768)).to_be_true();
		        expect(s.x_scroll).to_equal(96);
		        expect(s.scroll(1, 768)).to_be_true();
		        expect(s.x_scroll).to_equal(192);
		        // A page whose start would be at or beyond the length is refused.
		        TimelineState edge = plain(96, 6);
		        expect(edge.scroll(1, 192)).to_be_false();
		        expect(edge.x_scroll).to_equal(96);
	        });

	    it(
	        "clamps a left scroll at zero and reports nothing moved when already there", _ {
		        TimelineState s = plain(96, 6);
		        expect(s.scroll(-3, 768)).to_be_true();
		        expect(s.x_scroll).to_equal(0);
		        expect(s.scroll(-1, 768)).to_be_false();
		        expect(s.x_scroll).to_equal(0);
	        });

	    it(
	        "scrolls left even when the clip has become shorter than the scroll", _ {
		        TimelineState s = plain(960, 6);
		        expect(s.scroll(-1, 100)).to_be_true();
		        expect(s.x_scroll).to_equal(864);
	        });

	    it(
	        "never leaves the scroll negative or past a page that starts at the clip's end under random scrolls", _ {
		        Lcg rng{0x5eed};
		        for (const uint32_t zoom : {3u, 12u, 96u}) {
			        TimelineState s = plain(0, zoom);
			        constexpr uint32_t kLength = 1536;
			        for (int step = 0; step < 300; ++step) {
				        const int32_t offset = static_cast<int32_t>(rng.below(7)) - 3;
				        (void)s.scroll(offset, kLength);
				        to_be_at_least(expect(s.x_scroll), 0);
				        expect(static_cast<uint32_t>(s.x_scroll)).to_be_less_than(kLength);
				        expect(s.x_scroll % (static_cast<int32_t>(zoom) * kCols)).to_equal(0);
			        }
		        }
	        });

	    it(
	        "scrolls right to the last page when the clip has grown past the view, and left when the view is past the clip", _ {
		        TimelineState s = plain(0, 6);
		        expect(s.scroll_right_to_end_of_length_if_necessary(300)).to_be_true();
		        // 300 ticks: the last page starts at 288 = 3 * 96.
		        expect(s.x_scroll).to_equal(288);
		        // Already on screen: nothing moves.
		        TimelineState on_screen = plain(0, 6);
		        expect(on_screen.scroll_right_to_end_of_length_if_necessary(96)).to_be_false();
		        expect(on_screen.x_scroll).to_equal(0);

		        TimelineState past = plain(480, 6);
		        expect(past.scroll_left_if_too_far_right(480)).to_be_true();
		        expect(past.x_scroll).to_equal(384);
		        TimelineState inside = plain(96, 6);
		        expect(inside.scroll_left_if_too_far_right(480)).to_be_false();
		        expect(inside.x_scroll).to_equal(96);
	        });

	    // ---- zoom ---------------------------------------------------------------------------------

	    it(
	        "zooms in by halving and out by doubling, snapping the scroll to the new page boundary", _ {
		        TimelineState s = plain(0, 12);
		        s.x_scroll = 12 * kCols * 3;
		        const uint32_t max = max_zoom_for(768);
		        expect(s.zoom(1, max, 0)).to_equal(ZoomOutcome::Zoomed);
		        expect(static_cast<int32_t>(s.x_zoom)).to_equal(6);
		        // 576 is a multiple of 6 * 16 = 96 already: it stays.
		        expect(s.x_scroll).to_equal(576);
		        expect(s.zoom(-1, max, 0)).to_equal(ZoomOutcome::Zoomed);
		        expect(static_cast<int32_t>(s.x_zoom)).to_equal(12);
		        expect(s.x_scroll).to_equal(576);
		        // Zooming out to 24: page 384 does not divide 576, so the scroll snaps down to 384.
		        expect(s.zoom(-1, max, 0)).to_equal(ZoomOutcome::Zoomed);
		        expect(static_cast<int32_t>(s.x_zoom)).to_equal(24);
		        expect(s.x_scroll).to_equal(384);
	        });

	    it(
	        "refuses to zoom in at the three-tick floor and out at the length's ceiling, changing nothing", _ {
		        TimelineState floor = plain(96, 3);
		        expect(floor.zoom(1, 48, 0)).to_equal(ZoomOutcome::Refused);
		        expect(static_cast<int32_t>(floor.x_zoom)).to_equal(3);
		        expect(floor.x_scroll).to_equal(96);

		        const uint32_t max = 48;
		        const uint32_t ceiling = static_cast<uint32_t>(max * 16);
		        TimelineState top = plain(0, ceiling);
		        expect(top.zoom(-1, max, 0)).to_equal(ZoomOutcome::Refused);
		        expect(top.x_zoom).to_equal(ceiling);
	        });

	    it(
	        "holds back a second detent in the same direction for half a second after landing on the clip's max zoom", _ {
		        TimelineState s = plain(0, 96);
		        expect(s.zoom(1, 48, 1000)).to_equal(ZoomOutcome::Zoomed);
		        expect(static_cast<int32_t>(s.x_zoom)).to_equal(48);
		        expect(s.zoom(1, 48, 1100)).to_equal(ZoomOutcome::Delayed);
		        expect(static_cast<int32_t>(s.x_zoom)).to_equal(48);
		        // The delay is a window, not a latch: it lets the detent through when it has run out.
		        expect(s.zoom(1, 48, 1000 + 500)).to_equal(ZoomOutcome::Zoomed);
		        expect(static_cast<int32_t>(s.x_zoom)).to_equal(24);
	        });

	    it(
	        "lets a detent the other way through while the delay is running", _ {
		        TimelineState s = plain(0, 96);
		        expect(s.zoom(1, 48, 1000)).to_equal(ZoomOutcome::Zoomed);
		        expect(s.zoom(-1, 48, 1010)).to_equal(ZoomOutcome::Zoomed);
		        expect(static_cast<int32_t>(s.x_zoom)).to_equal(96);
	        });

	    it(
	        "keeps zoom a power-of-two multiple of three inside its limits and the scroll on a page under random detents", _ {
		        Lcg rng{0xc0ffee};
		        const uint32_t max = max_zoom_for(768);
		        const uint32_t ceiling = std::min<uint32_t>(max * 16, static_cast<uint32_t>(deluge::project::kMaxZoom));
		        TimelineState s = plain(0, 12);
		        uint32_t now = 0;
		        for (int step = 0; step < 500; ++step) {
			        now += rng.below(700);
			        switch (rng.below(3)) {
			        case 0:
				        (void)s.zoom(1, max, now);
				        break;
			        case 1:
				        (void)s.zoom(-1, max, now);
				        break;
			        default:
				        (void)s.scroll(static_cast<int32_t>(rng.below(5)) - 2, 768);
				        break;
			        }
			        to_be_at_least(expect(s.x_zoom), 3);
			        to_be_at_most(expect(s.x_zoom), ceiling);
			        expect(s.x_zoom % 3).to_equal(0u);
			        to_be_at_least(expect(s.x_scroll), 0);
			        expect(s.x_scroll % (static_cast<int32_t>(s.x_zoom) * kCols)).to_equal(0);
		        }
	        });

	    it(
	        "zooms to the max zoom, and in-only mode never zooms out", _ {
		        TimelineState s = plain(96, 6);
		        expect(s.zoom_to_max(24, false)).to_be_true();
		        expect(static_cast<int32_t>(s.x_zoom)).to_equal(24);
		        // 96 floored to a page of 24 * 16 = 384 is 0.
		        expect(s.x_scroll).to_equal(0);
		        expect(s.zoom_to_max(24, false)).to_be_false();

		        TimelineState in_only = plain(0, 6);
		        expect(in_only.zoom_to_max(24, true)).to_be_false();
		        expect(static_cast<int32_t>(in_only.x_zoom)).to_equal(6);
		        TimelineState wide = plain(0, 48);
		        expect(wide.zoom_to_max(24, true)).to_be_true();
		        expect(static_cast<int32_t>(wide.x_zoom)).to_equal(24);
	        });

	    // ---- the linear-recording follow ----------------------------------------------------------

	    it(
	        "forgets the remembered scroll on every horizontal turn, a refused zoom included", _ {
		        TimelineState scrolled = plain(0, 6);
		        scrolled.scroll_before_following = 96;
		        (void)scrolled.scroll(1, 768);
		        expect(scrolled.scroll_before_following).to_equal(-1);

		        TimelineState zoomed = plain(0, 6);
		        zoomed.scroll_before_following = 96;
		        (void)zoomed.zoom(1, 48, 0);
		        expect(zoomed.scroll_before_following).to_equal(-1);

		        TimelineState refused = plain(0, 3);
		        refused.scroll_before_following = 96;
		        expect(refused.zoom(1, 48, 0)).to_equal(ZoomOutcome::Refused);
		        expect(refused.scroll_before_following).to_equal(-1);

		        TimelineState regained = plain(0, 6);
		        regained.scroll_before_following = 96;
		        regained.focus_regained();
		        expect(regained.scroll_before_following).to_equal(-1);
	        });

	    it(
	        "follows a linear recording one page on when the play position reaches the right edge, and remembers where it began", _ {
		        TimelineState s = plain(96, 6);
		        const TimelineState::TickSquareGates gates{
		            .recording_linearly = true, .ui_idle = true, .clip_unarmed = true, .max_length = 768};
		        // Column 16 starts at 96 + 16 * 6 = 192.
		        const auto first = s.tick_square(192, gates);
		        expect(first.square).to_equal(kCols);
		        expect(first.scrolled).to_be_true();
		        expect(s.x_scroll).to_equal(192);
		        expect(s.scroll_before_following).to_equal(96);
		        // The next page is followed too, and the first memory is kept.
		        const auto second = s.tick_square(192 + 96, gates);
		        expect(second.scrolled).to_be_true();
		        expect(s.x_scroll).to_equal(288);
		        expect(s.scroll_before_following).to_equal(96);
	        });

	    it(
	        "does not follow while the UI is busy or the position is on screen", _ {
		        TimelineState busy = plain(96, 6);
		        const auto a = busy.tick_square(192, {.recording_linearly = true, .ui_idle = false, .clip_unarmed = true,
		                                              .max_length = 768});
		        expect(a.scrolled).to_be_false();
		        expect(busy.x_scroll).to_equal(96);
		        expect(busy.scroll_before_following).to_equal(-1);

		        TimelineState on_screen = plain(96, 6);
		        const auto b = on_screen.tick_square(96 + 5 * 6, {.recording_linearly = true, .ui_idle = true,
		                                                          .clip_unarmed = true, .max_length = 768});
		        expect(b.square).to_equal(5);
		        expect(b.scrolled).to_be_false();
		        expect(on_screen.x_scroll).to_equal(96);
	        });

	    it(
	        "does not start following a clip that is armed, but keeps following one it already follows", _ {
		        TimelineState s = plain(96, 6);
		        const TimelineState::TickSquareGates armed{
		            .recording_linearly = true, .ui_idle = true, .clip_unarmed = false, .max_length = 768};
		        expect(s.tick_square(192, armed).scrolled).to_be_false();
		        s.scroll_before_following = 0;
		        expect(s.tick_square(192, armed).scrolled).to_be_true();
		        expect(s.x_scroll).to_equal(192);
	        });

	    it(
	        "never follows past the clip's length", _ {
		        TimelineState s = plain(96, 6);
		        const auto out = s.tick_square(192, {.recording_linearly = true, .ui_idle = true, .clip_unarmed = true,
		                                             .max_length = 192});
		        expect(out.scrolled).to_be_false();
		        expect(s.x_scroll).to_equal(96);
	        });

	    it(
	        "goes back to the remembered scroll when the recording stops, and forgets it", _ {
		        TimelineState s = plain(480, 12);
		        s.scroll_before_following = 6;
		        const auto out = s.tick_square(0, {.recording_linearly = false, .ui_idle = true, .clip_unarmed = true,
		                                           .max_length = 768});
		        expect(out.scrolled).to_be_true();
		        expect(s.x_scroll).to_equal(6);
		        expect(s.scroll_before_following).to_equal(-1);
		        // With nothing remembered a stopped recording leaves the scroll alone.
		        const auto again = s.tick_square(0, {.recording_linearly = false, .ui_idle = true, .clip_unarmed = true,
		                                             .max_length = 768});
		        expect(again.scrolled).to_be_false();
		        expect(s.x_scroll).to_equal(6);
	        });

	    it(
	        "does not restore a remembered scroll that is no longer inside the clip", _ {
		        TimelineState s = plain(480, 12);
		        s.scroll_before_following = 900;
		        const auto out = s.tick_square(0, {.recording_linearly = false, .ui_idle = true, .clip_unarmed = true,
		                                           .max_length = 768});
		        expect(out.scrolled).to_be_false();
		        expect(s.x_scroll).to_equal(480);
		        expect(s.scroll_before_following).to_equal(-1);
	        });

	    // ---- bars and beats -----------------------------------------------------------------------

	    it(
	        "splits a tick count into bars, beats and sub-beats that add back to the count", _ {
		        const uint32_t bar = 96;
		        for (uint32_t ticks = 0; ticks < 4 * bar; ++ticks) {
			        const BarsBeats b = TimelineState::bars_and_beats(ticks, bar, false);
			        expect(b.beat).to_be_less_than(4);
			        expect(b.sub_beat).to_be_less_than(4);
			        to_be_at_most(expect(b.bar * bar + b.beat * (bar / 4) + b.sub_beat * (bar / 16)), ticks);
			        expect(ticks - (b.bar * bar + b.beat * (bar / 4) + b.sub_beat * (bar / 16))).to_be_less_than(bar / 16);
		        }
	        });

	    it(
	        "counts from one for a position and from zero for a length", _ {
		        const BarsBeats zero = TimelineState::bars_and_beats(100, 96, false);
		        const BarsBeats one = TimelineState::bars_and_beats(100, 96, true);
		        expect(one.bar).to_equal(zero.bar + 1);
		        expect(one.beat).to_equal(zero.beat + 1);
		        expect(one.sub_beat).to_equal(zero.sub_beat + 1);
		        expect(TimelineState::bars_and_beats(0, 96, true).bar).to_equal(1u);
		        expect(TimelineState::bars_and_beats(0, 96, false).bar).to_equal(0u);
	        });
    });
// clang-format on
// NOLINTEND(readability-function-cognitive-complexity)

DELUGE_SPEC(timeline_behaviour_spec, timeline_behaviour_spec_body)
