/// @file
/// @brief The menu's shortcut blinks under a scene that covers it, and the exclusive blink a pushed scene plays.

#include "gui/l10n/language.h"
#include "gui/ui/menu_view_of.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/menu_core.h"
#include "ui/scenes/menu/menu_state.h"
#include "ui/scenes/menu/nodes/nodes.h"
#include "ui/scenes/menu/nodes/sound_filters.h"
#include "ui/scenes/menu/nodes/sound_root.h"
#include "ui/scenes/menu/pads.h"
#include "ui/scenes/menu/shortcut_blink.h"

#include "gui/l10n/l10n.h"

#include "support/song_fixture.h"

#include "support/printers/pad_flash_printer.h"
#include "ui/widgets/grid/frame.h"
#include "unit/ui/widgets/support/frames.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "support/menu_context.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

using namespace deluge::ui::scenes;
using deluge::ui::scenes::menu::MenuContext;
using deluge::ui::widgets::grid::FlashColour;
using deluge::ui::widgets::grid::PadFlash;

namespace {

namespace nodes = deluge::ui::scenes::menu::nodes;

/// Every flash `MenuPads::render_grid` makes at @p now, its frame covered or not.
std::vector<PadFlash> frame_at(menu::MenuPads& pads, menu::MenuCore core, uint32_t now, bool covered) {
	deluge::ui::test::GridRig rig;
	rig.input.now_ms = now;
	rig.frame.covered = covered;
	pads.render_grid(core, rig.frame);
	return {rig.flashes.flashes().begin(), rig.flashes.flashes().end()};
}

} // namespace

// clang-format off
describe menu_pads("scenes::menu::MenuPads -- blinks under a covering scene", $ {
	it("plans no blink while a pushed scene covers the menu, and resumes when it leaves", _ {
		deluge::l10n::chosenLanguage = &deluge::l10n::built_in::english;
		spec::SongFixture song = spec::make_synth_song();
		MenuContext ctx = spec::ctx_of(*song.song, deluge::gui::menuViewOf(song.clip), 0, false, false, false,
		                               /*kit_global_fx=*/false);
		menu::MenuState st{};
		st.path[0] = &nodes::lpf_freq;
		menu::MenuPads pads;
		const menu::MenuCore core{ctx, st};
		// The cutoff's own pad flashes on the param step of every cycle.
		const PadFlash cutoff{8, 7, FlashColour::Default};
		expect(std::ranges::count(frame_at(pads, core, 1000, false), cutoff)).to_equal(0); // step 0: the sources
		expect(std::ranges::count(frame_at(pads, core, 1000 + menu::kSourceBlinkMs, false), cutoff)).to_equal(1);
		// Covered: nothing at all, on either step.
		for (uint32_t t = 1200; t < 2000; t += 10) {
			expect(frame_at(pads, core, t, true).empty()).to_be_true();
		}
		// Uncovered again: the cycle starts over, sources first, then the param step 20 ms on.
		expect(std::ranges::count(frame_at(pads, core, 2005, false), cutoff)).to_equal(0);
		expect(std::ranges::count(frame_at(pads, core, 2005 + menu::kSourceBlinkMs, false), cutoff)).to_equal(1);
	});

	it("asks for no blink wake while covered, and asks again once uncovered", _ {
		deluge::l10n::chosenLanguage = &deluge::l10n::built_in::english;
		spec::SongFixture song = spec::make_synth_song();
		MenuContext ctx = spec::ctx_of(*song.song, deluge::gui::menuViewOf(song.clip), 0, false, false, false,
		                               /*kit_global_fx=*/false);
		menu::MenuState st{};
		st.path[0] = &nodes::lpf_freq;
		menu::MenuPads pads;
		const menu::MenuCore core{ctx, st};
		(void)frame_at(pads, core, 1000, false);
		expect(menu::pad_next_timer(ctx, st).has_value()).to_be_true();
		(void)frame_at(pads, core, 1100, true);
		expect(menu::pad_next_timer(ctx, st).has_value()).to_be_false();
		(void)frame_at(pads, core, 1200, false);
		expect(menu::pad_next_timer(ctx, st).has_value()).to_be_true();
	});

	it("waits 500 ms after the patch cables page opens or its cursor moves before it blinks", _ {
		// `PatchCables::blinkShortcutsSoon` (`origin/main:src/deluge/gui/menu_item/patch_cables.cpp`): scrolling the
		// list shows no flashes until the cursor rests.
		deluge::l10n::chosenLanguage = &deluge::l10n::built_in::english;
		spec::SongFixture song = spec::make_synth_song(); // its synth patches NOTE and VELOCITY to the cutoff
		MenuContext ctx = spec::ctx_of(*song.song, deluge::gui::menuViewOf(song.clip), 0, false, false, false,
		                               /*kit_global_fx=*/false);
		menu::MenuState st{};
		st.path[0] = &nodes::patch_cables;
		menu::MenuPads pads;
		const menu::MenuCore core{ctx, st};
		const auto flashes_between = [&](uint32_t from, uint32_t to) {
			size_t n = 0;
			for (uint32_t t = from; t < to; t += 10) {
				n += frame_at(pads, core, t, false).size();
			}
			return n;
		};
		expect(flashes_between(1000, 1500)).to_equal(size_t(0));
		expect(flashes_between(1500, 2000)).to_be_greater_than(0);
		st.list[0].cursor = 1;
		expect(flashes_between(2000, 2500)).to_equal(size_t(0));
		expect(flashes_between(2500, 3000)).to_be_greater_than(0);
	});

	it("an exclusive blink flashes only its pad, on every other cycle", _ {
		const menu::BlinkPlan plan = menu::exclusive_blink(5, 5);
		expect(plan.any_source()).to_be_false();
		std::vector<uint32_t> steps;
		for (uint32_t step = 0; step < 12; step++) {
			deluge::ui::test::GridRig rig;
			menu::fire_blink_step(rig.frame, plan, step);
			for (const PadFlash& f : rig.flashes.flashes()) {
				expect(f).to_equal(PadFlash{5, 5, FlashColour::Default});
				steps.push_back(step);
			}
		}
		expect(steps).to_equal(std::vector<uint32_t>{1, 5, 9}); // the param step of cycles 0, 2 and 4
	});
});
// clang-format on

DELUGE_SPEC(menu_pads_spec, menu_pads)
