#include "unit/ui/widgets/support/frames.h"

#include "support/printers/color_printer.h"
#include <cstdint>

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.ui.gfx.color;
import deluge.ui.views.grid.note_keyboard;

using deluge::ui::gfx::Color;

using namespace deluge::ui::views::grid;
namespace uitest = deluge::ui::test;

namespace {

/// Something distinct on every pad, the sidebar's two columns included, so a pad painted from the wrong place shows.
NoteKeyboardPads pattern() {
	NoteKeyboardPads d{};
	for (uint8_t x = 0; x < 18; x++) {
		for (uint8_t y = 0; y < 8; y++) {
			d.colour[x][y] = Color{static_cast<uint8_t>(14 * x), static_cast<uint8_t>(32 * y), 9};
		}
	}
	return d;
}

} // namespace

// clang-format off
describe note_keyboard_v("ui::views::grid::note_keyboard_pads", $ {
	it("paints the main pads and the sidebar's two columns as the data holds them", _ {
		uitest::GridRig r;
		const NoteKeyboardPads d = pattern();
		note_keyboard_pads(r.frame, d);
		for (uint8_t x = 0; x < 18; x++) {
			for (uint8_t y = 0; y < 8; y++) {
				expect(r.grid.at(x, y)).to_equal(d.colour[x][y]);
			}
		}
	});

	it("paints a dark pad dark over what was lit", _ {
		uitest::GridRig r;
		r.grid.set(17, 7, Color{255, 0, 0});
		note_keyboard_pads(r.frame, NoteKeyboardPads{});
		expect(r.grid.at(17, 7)).to_equal(Color{});
	});
});
// clang-format on

DELUGE_SPEC(views_grid_note_keyboard_spec, note_keyboard_v)
