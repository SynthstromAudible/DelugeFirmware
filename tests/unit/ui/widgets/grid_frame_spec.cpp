#include "support/frames.h"
#include "support/printers/grid_rect_printer.h"
#include "ui/gfx/grid/rect.h"
#include "ui/widgets/core/input.h"
#include "ui/widgets/core/response.h"
#include "ui/widgets/grid/frame.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

#include "support/printers/color_printer.h"
#include "support/printers/pad_flash_printer.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.ui.gfx.color;

using deluge::ui::gfx::Color;

using namespace deluge::ui;
using namespace deluge::ui::widgets::grid;
using deluge::ui::gfx::grid::Rect;
namespace uitest = deluge::ui::test;

// clang-format off
describe grid_frame("ui::widgets::grid::GridFrame", $ {
	it("paints and hit-tests in one call", _ {
		uitest::GridRig r;
		widgets::core::PadEvent ev[] = {{3, 5, 100, true}};
		r.input.pads = ev;
		widgets::core::Response a = r.frame.pad(3, 5, Color{255, 0, 0});
		widgets::core::Response b = r.frame.pad(4, 5, Color{0, 255, 0});
		expect(a.pressed).to_be_true(); expect(a.velocity).to_equal(uint8_t(100));
		expect(b.pressed).to_be_false();
		expect(r.grid.at(3, 5)).to_equal(Color{255, 0, 0});
		// cppspec's to_be_true() static_asserts on `bool`, and the masked uint32_t is not one,
		// hence the `!= 0`.
		expect(r.grid.dirty_rows() & (1u << 5)).not_().to_equal(0);
	});
	it("routes events to exactly one region and translates them", _ {
		uitest::GridRig r;
		widgets::core::PadEvent ev[] = {{10, 2, 255, true}};
		r.input.pads = ev;
		int hits = 0;
		r.frame.region(Rect{0, 0, 8, 8}, [&](GridFrame& left) { if (left.pad(2, 2, Color{1,1,1}).pressed) hits++; expect(left.local_events().size()).to_equal(size_t(0)); });
		r.frame.region(Rect{8, 0, 8, 8}, [&](GridFrame& right) {
			expect(right.local_events().size()).to_equal(size_t(1));
			expect(int(right.local_events()[0].x)).to_equal(2);
			if (right.pad(2, 2, Color{2,2,2}).pressed) hits++;
			right.pad(9, 0, Color{9,9,9});    // outside the region: not painted
		});
		expect(hits).to_equal(1);
		expect(r.grid.at(10, 2)).to_equal(Color{2, 2, 2});
		expect(r.grid.at(17, 0)).to_equal(Color{0, 0, 0});
	});
	it("spans the sidebar in the same coordinate space as the main pads", _ {
		uitest::GridRig r;
		// GridDimensions::cols() is main_cols + sidebar_cols and PadGrid::at addresses that one
		// range, so the root frame is 18 wide: x = 16, 17 are the sidebar columns.
		expect(r.frame.bounds()).to_equal(Rect{0, 0, 18, 8});
		r.frame.pad(17, 7, Color{4, 5, 6});
		expect(r.grid.at(17, 7)).to_equal(Color{4, 5, 6});
		expect(r.state()).to_equal(std::string("pad 17 7 4 5 6\n"));
		r.frame.pad(18, 0, Color{7, 7, 7});   // past the last sidebar column: nothing to paint
		expect(r.state()).to_equal(std::string("pad 17 7 4 5 6\n"));
	});
	it("reports held from the level, not this tick's edges", _ {
		uitest::GridRig r;
		r.input.held_pads.set(2, 3, true);
		widgets::core::Response held = r.frame.pad(2, 3, Color{1, 0, 0});
		expect(held.held).to_be_true();
		expect(held.pressed).to_be_false();       // the press was some earlier tick
		expect(held.released).to_be_false();
		expect(held.velocity).to_equal(uint8_t(0));
		widgets::core::Response idle = r.frame.pad(2, 4, Color{1, 0, 0});
		expect(idle.held).to_be_false();
		// held_pads is absolute, so a region reads the same pad through its own local coordinates.
		r.frame.region(Rect{2, 2, 4, 4}, [&](GridFrame& f) {
			expect(f.pad(0, 1, Color{1, 0, 0}).held).to_be_true();
			expect(f.pad(0, 0, Color{1, 0, 0}).held).to_be_false();
		});
	});
	it("reports a release, and both flags when a pad is pressed and released in one tick", _ {
		uitest::GridRig r;
		widgets::core::PadEvent ev[] = {{1, 1, 0, false}, {6, 6, 90, true}, {6, 6, 0, false}};
		r.input.pads = ev;
		widgets::core::Response rel = r.frame.pad(1, 1, Color{3, 3, 3});
		expect(rel.released).to_be_true();
		expect(rel.pressed).to_be_false();
		widgets::core::Response both = r.frame.pad(6, 6, Color{3, 3, 3});
		expect(both.pressed).to_be_true();
		expect(both.released).to_be_true();
		expect(both.velocity).to_equal(uint8_t(90));   // the velocity is the press's
	});
	it("nests regions, translating and clipping at each level", _ {
		uitest::GridRig r;
		widgets::core::PadEvent ev[] = {{12, 5, 77, true}};
		r.input.pads = ev;
		int deep_hits = 0;
		r.frame.region(Rect{8, 0, 8, 8}, [&](GridFrame& outer) {
			expect(outer.bounds()).to_equal(Rect{0, 0, 8, 8});
			expect(outer.local_events().size()).to_equal(size_t(1));
			expect(int(outer.local_events()[0].x)).to_equal(4);
			outer.region(Rect{4, 4, 4, 4}, [&](GridFrame& inner) {
				expect(inner.bounds()).to_equal(Rect{0, 0, 4, 4});
				expect(inner.local_events().size()).to_equal(size_t(1));
				expect(int(inner.local_events()[0].x)).to_equal(0);
				expect(int(inner.local_events()[0].y)).to_equal(1);
				if (inner.pad(0, 1, Color{8, 8, 8}).pressed) deep_hits++;
				inner.pad(4, 0, Color{5, 5, 5});   // outside the INNER region, inside the outer
			});
			// A child that overhangs its parent is clipped to it, not to the grid. `bounds()` is
			// what it *asked* for -- local coordinates keep measuring from the region's own
			// corner -- and `visible()` is what it got.
			outer.region(Rect{6, 0, 8, 2}, [&](GridFrame& clipped) {
				expect(clipped.bounds()).to_equal(Rect{0, 0, 8, 2});
				expect(clipped.visible()).to_equal(Rect{0, 0, 2, 2});
				clipped.pad(3, 0, Color{6, 6, 6});  // would be absolute (17,0) but for the clip
			});
		});
		expect(deep_hits).to_equal(1);
		expect(r.grid.at(12, 5)).to_equal(Color{8, 8, 8});
		expect(r.grid.at(16, 4)).to_equal(Color{0, 0, 0});   // the inner region's overhang
		expect(r.grid.at(17, 0)).to_equal(Color{0, 0, 0});   // the clipped child's overhang
	});
	it("drops an event that lands in no region, and never double-routes one", _ {
		uitest::GridRig r;
		widgets::core::PadEvent ev[] = {{13, 7, 64, true}};      // below and right of every region opened below
		r.input.pads = ev;
		int seen = 0;
		r.frame.region(Rect{0, 0, 8, 4}, [&](GridFrame& f) { seen += int(f.local_events().size()); });
		r.frame.region(Rect{8, 0, 4, 4}, [&](GridFrame& f) { seen += int(f.local_events().size()); });
		r.frame.region(Rect{0, 4, 8, 4}, [&](GridFrame& f) { seen += int(f.local_events().size()); });
		expect(seen).to_equal(0);
		// The root still sees it: the event is unrouted, not lost.
		expect(r.frame.local_events().size()).to_equal(size_t(1));
		expect(int(r.frame.local_events()[0].x)).to_equal(13);
	});
	it("keeps the first kMaxLocalEvents when a tick overflows the buffer", _ {
		uitest::GridRig r;
		widgets::core::PadEvent ev[40];
		for (int i = 0; i < 40; i++) {
			ev[i] = widgets::core::PadEvent{uint8_t(i % 18), uint8_t(i / 18), uint8_t(i + 1), true};
		}
		r.input.pads = ev;
		expect(size_t(kMaxLocalEvents)).to_equal(size_t(32));
		expect(r.frame.local_events().size()).to_equal(size_t(32));
		expect(int(r.frame.local_events()[0].velocity)).to_equal(1);
		expect(int(r.frame.local_events()[31].velocity)).to_equal(32);   // the 32nd, not the 40th
		// pad() does not go through the buffer, so a dropped event is still hit-tested.
		expect(r.frame.pad(3, 2, Color{1, 1, 1}).pressed).to_be_true();    // event 39
		expect(int(r.frame.pad(3, 2, Color{1, 1, 1}).velocity)).to_equal(40);
	});
	it("re-filters when the snapshot's events are swapped under a reused frame", _ {
		// The frame is per-tick by contract (ui/widgets/grid/frame.h), but the cache must not *depend* on
		// that: it is keyed on the snapshot's `pads` span, not on "have I run before", so the one
		// long-lived frame a rig (or a shell that reuses frames) holds still sees each new tick.
		uitest::GridRig r;
		widgets::core::PadEvent tick1[] = {{4, 1, 64, true}};
		r.input.pads = tick1;
		expect(r.frame.local_events().size()).to_equal(size_t(1));
		expect(int(r.frame.local_events()[0].x)).to_equal(4);

		widgets::core::PadEvent tick2[] = {{9, 6, 100, true}, {2, 0, 0, false}};
		r.input.pads = tick2;                                            // same frame, new events
		expect(r.frame.local_events().size()).to_equal(size_t(2));
		expect(int(r.frame.local_events()[0].x)).to_equal(9);
		expect(int(r.frame.local_events()[1].x)).to_equal(2);

		r.input.pads = {};                                               // and a tick with none
		expect(r.frame.local_events().size()).to_equal(size_t(0));
	});
	it("never caches: the same span's contents changing under one frame is seen immediately", _ {
		// A shell that refills one fixed buffer each tick with the *same* event count gives
		// local_events() the same pointer and the same size on both ticks -- a cache keyed on
		// those (frame.cpp's old cached_pads_/cached_pads_size_) would wrongly answer with the
		// first tick's events. There must be no cache at all: every call re-filters.
		uitest::GridRig r;
		widgets::core::PadEvent buf[2] = {{3, 5, 100, true}, {9, 9, 1, true}};
		r.input.pads = buf;
		r.frame.region(Rect{0, 0, 8, 8}, [&](GridFrame& f) {
			expect(f.local_events().size()).to_equal(size_t(1));   // (9,9) is outside the region
			expect(int(f.local_events()[0].x)).to_equal(3);
			expect(int(f.local_events()[0].y)).to_equal(5);

			buf[0] = widgets::core::PadEvent{4, 4, 50, true};   // same pointer, same size -- only the content changed
			expect(f.local_events().size()).to_equal(size_t(1));
			expect(int(f.local_events()[0].x)).to_equal(4);
			expect(int(f.local_events()[0].y)).to_equal(4);
		});
	});
	it("finds the first press inside a rectangle, in frame coordinates", _ {
		uitest::GridRig r;
		widgets::core::PadEvent ev[] = {{2, 1, 30, false}, {5, 6, 77, true}, {5, 2, 90, true}, {12, 0, 40, true}};
		r.input.pads = ev;
		// Column 5, all eight rows: the release at (2,1) and the press at (12,0) are outside it,
		// and of the two presses inside, the first *in event order* wins -- not the topmost.
		const std::optional<widgets::core::PadEvent> hit = r.frame.first_press_in(Rect{5, 0, 1, 8});
		expect(hit.has_value()).to_be_true();
		expect(int(hit->x)).to_equal(5);
		expect(int(hit->y)).to_equal(6);
		expect(int(hit->velocity)).to_equal(77);
		// Coordinates are this frame's, not the rectangle's: inside a region they are the
		// region's, which is what a column component's caller wants.
		r.frame.region(Rect{4, 0, 4, 8}, [&](GridFrame& f) {
			const std::optional<widgets::core::PadEvent> inner = f.first_press_in(Rect{1, 0, 1, 8});
			expect(inner.has_value()).to_be_true();
			expect(int(inner->x)).to_equal(1);   // 5 absolute, 1 in the region
			expect(int(inner->y)).to_equal(6);
		});
		// A rectangle with no press in it, and one entirely off the frame, both report nothing.
		expect(r.frame.first_press_in(Rect{0, 0, 2, 8}).has_value()).to_be_false();
		expect(r.frame.first_press_in(Rect{40, 0, 4, 8}).has_value()).to_be_false();
	});
	// interact(): a port of the SDK's Frame::interact. Walks every matching event like pad() does
	// (no break) -- pressed/released accumulate independently, and velocity/index follow "last
	// matching event wins", not first-wins.
	it("reports a miss as a default Response", _ {
		uitest::GridRig r;
		widgets::core::Response miss = r.frame.interact(Rect{4, 0, 4, 2});
		expect(miss.pressed).to_be_false();
		expect(miss.released).to_be_false();
		expect(miss.held).to_be_false();
		expect(int(miss.index)).to_equal(-1);
	});
	it("reports a hit with velocity and a row-major index within the rect", _ {
		uitest::GridRig r;
		widgets::core::PadEvent ev[] = {{6, 3, 111, true}}; // inside {x=4,y=2,w=4,h=4}: local (2, 1)
		r.input.pads = ev;
		widgets::core::Response hit = r.frame.interact(Rect{4, 2, 4, 4});
		expect(hit.pressed).to_be_true();
		expect(hit.velocity).to_equal(uint8_t(111));
		expect(hit.released).to_be_false();
		expect(int(hit.index)).to_equal(1 * 4 + 2); // y=1, w=4, x=2 -> 6
	});
	it("reports the last matching press's velocity and index when two presses fall inside it", _ {
		uitest::GridRig r;
		// Both land inside {0,0,8,8}; local_events() preserves ctx.input.pads order and the loop
		// does not break, so the *second* (1,1) wins for velocity/index: two presses -> index of
		// the second.
		widgets::core::PadEvent ev[] = {{5, 5, 20, true}, {1, 1, 90, true}};
		r.input.pads = ev;
		widgets::core::Response last = r.frame.interact(Rect{0, 0, 8, 8});
		expect(last.pressed).to_be_true();
		expect(last.velocity).to_equal(uint8_t(90));
		expect(int(last.index)).to_equal(1 * 8 + 1);
	});
	it("reports a release separately from a press", _ {
		uitest::GridRig r;
		widgets::core::PadEvent ev[] = {{2, 1, 0, false}};
		r.input.pads = ev;
		widgets::core::Response rel = r.frame.interact(Rect{0, 0, 4, 4});
		expect(rel.released).to_be_true();
		expect(rel.pressed).to_be_false();
		expect(rel.velocity).to_equal(uint8_t(0));
		expect(int(rel.index)).to_equal(1 * 4 + 2);
	});
	it("sets both pressed and released when a pad is pressed and released in one tick, index from the release", _ {
		uitest::GridRig r;
		// Two different pads, both inside the rect: press at (2,1), then release at (5,6). Neither
		// break nor per-category tracking, so both flags end up set and index -- last write wins --
		// is the release's position, not the press's, since the release comes later in event order.
		widgets::core::PadEvent ev[] = {{2, 1, 60, true}, {5, 6, 0, false}};
		r.input.pads = ev;
		widgets::core::Response both = r.frame.interact(Rect{0, 0, 8, 8});
		expect(both.pressed).to_be_true();
		expect(both.velocity).to_equal(uint8_t(60)); // only a press touches velocity
		expect(both.released).to_be_true();
		expect(int(both.index)).to_equal(6 * 8 + 5); // the release's (x=5,y=6), not the press's
	});
	it("sets both flags for a single pad pressed and released in the same tick", _ {
		uitest::GridRig r;
		widgets::core::PadEvent ev[] = {{3, 2, 45, true}, {3, 2, 0, false}};
		r.input.pads = ev;
		widgets::core::Response both = r.frame.interact(Rect{0, 0, 8, 8});
		expect(both.pressed).to_be_true();
		expect(both.released).to_be_true();
		expect(both.velocity).to_equal(uint8_t(45));
		expect(int(both.index)).to_equal(2 * 8 + 3);
	});
	it("reports held from the level, independent of any event", _ {
		uitest::GridRig r;
		r.input.held_pads.set(9, 4, true); // inside the rect below, absolute
		widgets::core::Response held = r.frame.interact(Rect{8, 0, 4, 8});
		expect(held.held).to_be_true();
		expect(held.pressed).to_be_false();
		expect(int(held.index)).to_equal(-1); // no event -> no index, even though held is true
		widgets::core::Response outside = r.frame.interact(Rect{0, 0, 4, 8});
		expect(outside.held).to_be_false();
	});
	it("clips the rect to bounds(), like first_press_in", _ {
		uitest::GridRig r;
		widgets::core::PadEvent ev[] = {{12, 5, 77, true}};
		r.input.pads = ev;
		int hits = 0;
		r.frame.region(Rect{8, 0, 8, 8}, [&](GridFrame& outer) {
			// Local (4,5) inside the outer region; a rect hanging off past its width is clipped.
			widgets::core::Response hit = outer.interact(Rect{0, 0, 40, 8});
			expect(hit.pressed).to_be_true();
			expect(int(hit.index)).to_equal(5 * 40 + 4); // stride is the requested w, not the clipped one
			if (hit.pressed) hits++;
		});
		expect(hits).to_equal(1);
	});

	// ---- pad flashes -------------------------------------------------------------------------

	it("flash records an absolute-coordinate flash in the frame's list", _ {
		uitest::GridRig r;
		r.frame.flash(3, 2, FlashColour::Default);
		r.frame.flash(15, 6, FlashColour::Palette6);
		expect(int(r.flashes.count)).to_equal(2);
		expect(r.flashes.flashes()[0]).to_equal(PadFlash{3, 2, FlashColour::Default});
		expect(r.flashes.flashes()[1]).to_equal(PadFlash{15, 6, FlashColour::Palette6});
		// A flash paints nothing.
		expect(r.grid.at(3, 2)).to_equal(Color{0, 0, 0});
	});
	it("a region's flash is translated, and one outside the region's visible part is dropped", _ {
		uitest::GridRig r;
		r.frame.region(Rect{4, 2, 4, 4}, [&](GridFrame& inner) {
			inner.flash(1, 1, FlashColour::Yellow);
			inner.flash(9, 1, FlashColour::Yellow);
		});
		expect(int(r.flashes.count)).to_equal(1);
		expect(r.flashes.flashes()[0]).to_equal(PadFlash{5, 3, FlashColour::Yellow});
	});
	it("flash without a list does nothing", _ {
		uitest::GridRig r;
		GridFrame bare = root_grid_frame(r.grid, r.ctx);
		expect(bare.flashes).to_be_null();
		bare.flash(3, 2, FlashColour::Default);
		expect(int(r.flashes.count)).to_equal(0);
	});
	it("a full list drops further flashes", _ {
		uitest::GridRig r;
		for (int32_t i = 0; i < kMaxPadFlashes + 1; i++) {
			r.frame.flash(i % 16, i / 16, FlashColour::Default);
		}
		expect(int(r.flashes.count)).to_equal(int(kMaxPadFlashes));
		expect(r.flashes.push(PadFlash{0, 0, FlashColour::Default})).to_be_false();
		r.flashes.clear();
		expect(r.flashes.flashes().empty()).to_be_true();
	});
});
DELUGE_SPEC(grid_frame_spec, grid_frame)
