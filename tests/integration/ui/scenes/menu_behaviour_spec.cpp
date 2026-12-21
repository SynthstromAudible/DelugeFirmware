/// @file
/// @brief What holds for the menu whatever it lists: through any sequence of turns, selects and BACKs the cursor rests
///        on a row the page lists, a page is always open at a depth the walk has, and enough BACKs always close the
///        menu. Run over fixed seeds on the sound root; nothing here names a page, an item or an order.

#include "support/fake_menu_shell.h"

#include "ui/scenes/menu/bindings.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/menu/node.h"
#include "ui/scenes/menu/nodes/sound_root.h"
#include "ui/scenes/registry.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <random>

#include "cppspec.hpp"
#include "support/matchers/value_matchers.h"
#include "support/spec_main.h"

using namespace deluge::ui::scenes;
using deluge::ui::scenes::spec::FakeMenuShell;

// clang-format off
describe menu_behaviour("the menu, whatever it lists", $ {
	it("keeps its cursor on a listed row and its page open under any turns, selects and BACKs", _ {
		for (const uint32_t seed : {3u, 11u, 99u, 1234u}) {
			FakeMenuShell r;
			const menu::MenuContext ctx = r.open_synth(menu::nodes::sound_root);
			std::mt19937 rng{seed};
			uint32_t t = 100;
			for (int step = 0; step < 80 && r.shell.stack().depth() > 0; step++, t += 100) {
				switch (rng() % 4) {
				case 0:
					r.turn(static_cast<int32_t>(rng() % 5) - 2, t);
					break;
				case 1:
					r.turn(1, t);
					break;
				case 2:
					r.select(t);
					break;
				default:
					r.back(t);
					break;
				}
				if (r.shell.stack().depth() == 0) {
					break;
				}
				expect(menu_scene().focused()).not_().to_be_null();
				to_be_at_least(expect(spec::walk_depth()), 0);
				to_be_at_least(expect(spec::cursor_row()), 0);
				std::array<const menu::Node*, menu::kMaxDynamicChildren> rows{};
				const menu::Node* page = menu_scene().focused();
				const std::size_t listed =
				    page != nullptr ? menu::bindings::listed_children(*page, menu_scene().menu_context(), rows,
				                                                      menu::bindings::ListFor::Rows)
				                    : 0;
				if (listed > 0) {
					expect(static_cast<std::size_t>(spec::cursor_row())).to_be_less_than(listed);
				}
			}
			(void)ctx;
		}
	});

	it("stops the cursor on the last listed row and on the first, however far it is turned", _ {
		FakeMenuShell r;
		(void)r.open_synth(menu::nodes::sound_root);
		std::array<const menu::Node*, menu::kMaxDynamicChildren> rows{};
		const std::size_t listed = menu::bindings::listed_children(*menu_scene().focused(), menu_scene().menu_context(),
		                                                           rows, menu::bindings::ListFor::Rows);
		to_be_at_least(expect(listed), std::size_t{2});
		uint32_t t = 100;
		for (std::size_t i = 0; i < listed + 4; i++, t += 50) {
			r.turn(1, t);
		}
		expect(static_cast<std::size_t>(spec::cursor_row())).to_be_less_than(listed);
		const int32_t last = spec::cursor_row();
		r.turn(1, t);
		expect(spec::cursor_row()).to_equal(last);
		for (std::size_t i = 0; i < listed + 4; i++, t += 50) {
			r.turn(-1, t);
		}
		expect(spec::cursor_row()).to_be_less_than(last);
		const int32_t first = spec::cursor_row();
		r.turn(-1, t);
		expect(spec::cursor_row()).to_equal(first);
	});

	it("closes after no more BACKs than the walk is deep, wherever the gestures took it", _ {
		for (const uint32_t seed : {5u, 21u, 777u}) {
			FakeMenuShell r;
			(void)r.open_synth(menu::nodes::sound_root);
			std::mt19937 rng{seed};
			uint32_t t = 100;
			for (int step = 0; step < 30; step++, t += 100) {
				if ((rng() & 1) != 0) {
					r.turn(static_cast<int32_t>(rng() % 4), t);
				}
				else {
					r.select(t);
				}
			}
			int32_t backs = 0;
			// The walk's depth counts from 0 at the menu it opened on, which takes one BACK more to close.
			const int32_t bound = spec::walk_depth() + 1;
			while (r.shell.stack().depth() > 0 && backs < bound) {
				r.back(t);
				t += 100;
				backs++;
			}
			expect(r.shell.stack().depth()).to_equal(std::size_t{0});
		}
	});

	it("climbs exactly one level for each BACK that has a level to climb", _ {
		FakeMenuShell r;
		(void)r.open_synth(menu::nodes::sound_root);
		uint32_t t = 100;
		for (int i = 0; i < 3; i++, t += 100) {
			const int32_t before = spec::walk_depth();
			r.select(t);
			if (spec::walk_depth() == before) {
				break; // a leaf: nothing deeper to enter
			}
		}
		for (int i = 0; i < 8 && spec::walk_depth() > 0; i++, t += 100) {
			const int32_t before = spec::walk_depth();
			r.back(t);
			expect(spec::walk_depth()).to_equal(before - 1);
		}
		expect(spec::walk_depth()).to_equal(0);
	});
});
// clang-format on

DELUGE_SPEC(menu_behaviour_spec, menu_behaviour)
