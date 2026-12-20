/// @file
/// @brief The menu entry's pure tables: the SHIFT overview's colours per clip case, against the table the host drew,
///        and a shortcut press's decision.

#include "ui/scenes/services/menu_entry.h"

#include "board_layout.hpp"
#include "gui/ui/menu_view_of.h"
#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/ui.h"
#include "gui/views/automation_root.h"
#include "gui/views/keyboard_root.h"
#include "model/song/song.h"
#include "ui/scenes/menu/context.h"
#include "util/menu_entry.h"

#include "support/clip_overview_cases.h"

#include <cstdint>
#include <format>
#include <string>

#include "cppspec.hpp"
#include "support/spec_main.h"
#include "unit/ui/gfx/support/golden.h"

import deluge.ui.gfx.color;

namespace svc = deluge::ui::scenes::services;
namespace co = deluge::ui::scenes::spec::clip_overview;

namespace {

/// @brief The overview as text: one line per pad, `x y r g b`, row by row from the top.
std::string overview_text(const svc::ShortcutOverview& o) {
	std::string out;
	for (int32_t y = 0; y < kDisplayHeight; ++y) {
		for (int32_t x = 0; x < kDisplayWidth; ++x) {
			const deluge::ui::gfx::Color c = o[y][x];
			out += std::format("{} {} {} {} {}\n", x, y, c.r, c.g, c.b);
		}
	}
	return out;
}

/// @brief The overview's context, as the host resolves it for the current clip: the clip's affect-entire, and the
///        root UI's greyout, keyboard and automation facts.
deluge::ui::scenes::menu::MenuContext overview_context() {
	deluge::ui::scenes::menu::MenuContext ctx = deluge::ui::scenes::menu::context_for(
	    currentSong->project, &deluge::gui::shell_host::host_ports(), deluge::gui::menuViewOf(getCurrentClip()), 0,
	    false, false, false, deluge::gui::ui::editKitAffectEntire());
	ctx.root_greyout = deluge::gui::menuRootGreyout();
	ctx.root_is_keyboard = getRootUI() == &keyboardScreen;
	ctx.root_is_automation = automation_is(getRootUI());
	return ctx;
}

/// @brief A SHIFT press on a main pad of the current clip's table, taken by the gate: the press the menu opens for.
svc::ShortcutPressFacts base_facts() {
	return svc::ShortcutPressFacts{.on = true, .x = 3, .y = 2, .gate = svc::ShortcutGate::Shift, .has_clip = true};
}

} // namespace

// clang-format off
describe menu_entry_service("services::shortcut_overview and services::shortcut_press", $ {
	it("paints each clip case's overview as the host's table did", _ {
		for (const co::CaseInfo& info : co::kCases) {
			co::RootGuard guard;
			(void)co::set_up(info.id);
			expect_golden(self, std::format("ui/scenes/shortcut_overview/{}.state", co::name_of(info.id)),
			              overview_text(svc::shortcut_overview(overview_context(), deluge::gui::ui::menuKitGlobalFx())));
		}
	});

	it("leaves a release, a sidebar pad and a root-kept SHIFT pad to the view", _ {
		auto f = base_facts();
		f.on = false;
		expect(svc::shortcut_press(f)).to_equal(svc::ShortcutPress::NotTaken);
		f = base_facts();
		f.x = 16;
		expect(svc::shortcut_press(f)).to_equal(svc::ShortcutPress::NotTaken);
		f = base_facts();
		f.shift = true;
		f.root_keeps_pad = true;
		expect(svc::shortcut_press(f)).to_equal(svc::ShortcutPress::NotTaken);
		f = base_facts();
		f.gate = svc::ShortcutGate::Forward;
		expect(svc::shortcut_press(f)).to_equal(svc::ShortcutPress::NotTaken);
	});

	it("swallows outside the shortcut modes, with no clip, and for an editor with nothing to edit", _ {
		auto f = base_facts();
		f.gate = svc::ShortcutGate::Swallow;
		expect(svc::shortcut_press(f)).to_equal(svc::ShortcutPress::Swallowed);
		f = base_facts();
		f.has_clip = false;
		expect(svc::shortcut_press(f)).to_equal(svc::ShortcutPress::Swallowed);
		f = base_facts();
		f.editing_nothing = true;
		expect(svc::shortcut_press(f)).to_equal(svc::ShortcutPress::Swallowed);
	});

	it("says coming soon, takes play direction to the note-row editor and opens the rest", _ {
		auto f = base_facts();
		f.coming_soon = true;
		expect(svc::shortcut_press(f)).to_equal(svc::ShortcutPress::ComingSoon);
		f = base_facts();
		f.pad_is_sequence_direction = true;
		f.instrument_clip = true;
		f.horizontal_menus = true;
		f.instrument_clip_root = true;
		f.auditioned_rows = 1;
		f.gate = svc::ShortcutGate::Audition;
		expect(svc::shortcut_press(f)).to_equal(svc::ShortcutPress::NoteRowEditorOnPlayDirection);
		// Two rows auditioned: main's count is not one, so the shortcut opens as any other.
		f.auditioned_rows = 2;
		expect(svc::shortcut_press(f)).to_equal(svc::ShortcutPress::OpenAtShortcut);
		f = base_facts();
		f.menu_over_automation = true;
		f.pad_is_automation_item = false;
		f.has_pad_node = true;
		expect(svc::shortcut_press(f)).to_equal(svc::ShortcutPress::Swallowed);
		f.pad_is_automation_item = true;
		expect(svc::shortcut_press(f)).to_equal(svc::ShortcutPress::OpenAtShortcut);
		expect(svc::shortcut_press(base_facts())).to_equal(svc::ShortcutPress::OpenAtShortcut);
	});
});
// clang-format on

DELUGE_SPEC(menu_entry_service_spec, menu_entry_service)
